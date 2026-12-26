"""The «JeetBot» module's microphone tap, its choice of the source and the live gate (R73-R76, R78, R85-R87, R89).

The microphone is the monitor of a PulseAudio null sink that plays a sine, captured by OBS's own input capture, so zeroes in what the tap put into its
ring can only be the module's doing. Streams go to RTMP servers in this container: the main output of OBS, and a second
service output made through libobs, as a multistream plugin does. The module's bench interface (vendor
jeetbot_link_bench) stands in for the account, the switch and the server: it says what to listen for, reads what the tap
put into the ring in place of the socket, and reports what the tap and the live gate did. The module looks at the world
every second and on every event."""
import configparser
import os
import signal
import subprocess
import time

import pytest
from obsws_python.error import OBSSDKRequestError

from lib.obsbench import CONFIG, PROFILE, leak_count, log, log_count, obs_running, wait_until
from saved import read_collection

SERIES = os.environ.get("BENCH_OBS_SERIES", "")
MAIN = ("rtmp://127.0.0.1:1935/live", "main")
SECOND = ("rtmp://127.0.0.1:1936/live", "second")
SERVICE_JSON = f"{CONFIG}/basic/profiles/bench/service.json"


# ---- the module's bench interface -------------------------------------------------------------------------------
def req(bench, request, data=None):
    r = bench.ws.send("CallVendorRequest", {"vendorName": "jeetbot_link_bench", "requestType": request,
                                            "requestData": data or {}}, raw=True)
    return r.get("responseData", r)


def state(bench):
    return req(bench, "link_state")


def ring(bench):
    """Takes everything out of the ring -> what was in it since the last call."""
    return req(bench, "link_ring")


def mode(bench, listen=True, check=False):
    req(bench, "link_mode", {"listen": listen, "check": check})


def wait_link(bench, what, **want):
    """Polls link_state until every given field has the given value -> the state."""
    seen = {}

    def check():
        seen.update(state(bench))
        return all(seen[k] == v for k, v in want.items()) and dict(seen)
    try:
        return wait_until(check, ceiling=40, interval=0.1, what=what)
    except AssertionError as e:
        raise AssertionError(f"{e}; last state {seen}") from None


def gather(bench, samples=48000):
    """Reads the ring until `samples` have arrived -> their sum. A new capture needs a moment before it delivers."""
    total = {"samples": 0, "silent_samples": 0, "sound_samples": 0, "peak": 0.0}

    def enough():
        got = ring(bench)
        total["peak"] = max(total["peak"], got["peak"])
        for k in ("samples", "silent_samples", "sound_samples"):
            total[k] += got[k]
        return total["samples"] >= samples
    wait_until(enough, ceiling=40, interval=0.1, what=f"{samples} samples in the ring")
    return total


def window(bench):
    """A second of what the tap puts into the ring from now on."""
    ring(bench)
    return gather(bench)


def quiet_window(bench):
    """What arrives within a second, when nothing is expected to."""
    ring(bench)
    time.sleep(1)
    return ring(bench)


def assert_heard(bench):
    wait_link(bench, "the microphone heard", attached=True, silent=False)
    got = window(bench)
    assert got["samples"] > 0 and got["silent_samples"] == 0 and got["peak"] > 0.05, got


def assert_zeroes(bench):
    """R78: audio goes on arriving and every sample of it is zero."""
    wait_link(bench, "the microphone silenced", attached=True, silent=True)
    got = window(bench)
    assert got["samples"] > 0 and got["silent_samples"] == got["samples"] and got["sound_samples"] == 0, got


def assert_nothing(bench):
    """No callback on any source: not a sample arrives, and nothing may leave."""
    s = wait_link(bench, "no tap", attached=False, send_open=False)
    got = quiet_window(bench)
    assert got["samples"] == 0, (got, s)


# ---- microphones and streams ------------------------------------------------------------------------------------
@pytest.fixture
def sine():
    """Loads microphones on demand: sine(name) -> the device id of a null sink's monitor with a sine playing into it.
    (module-sine-source would deliver its sound in bursts of two seconds.)"""
    modules = []

    def load_module(*args):
        out = subprocess.run(["pactl", "load-module", *args], capture_output=True, text=True, check=True, timeout=10)
        modules.append(out.stdout.strip())

    def load(name="jbbmic"):
        load_module("module-null-sink", f"sink_name={name}", "rate=48000")
        load_module("module-sine", f"sink={name}", "frequency=440")
        return f"{name}.monitor"
    yield load
    for m in reversed(modules):
        subprocess.run(["pactl", "unload-module", m], capture_output=True, timeout=10)


def add_mic(bench, device, name="mic", scene="bench"):
    r = bench.ws.create_input(scene, name, "pulse_input_capture", {"device_id": device}, True)
    bench.ws.set_input_audio_monitor_type(name, "OBS_MONITORING_TYPE_NONE")
    return r


def add_picture(bench):
    """A video source: without one OBS asks before it records, streams or keeps a replay."""
    bench.ws.create_input("bench", "picture", "color_source_v3", {"width": 320, "height": 180}, True)


@pytest.fixture
def mic(bench, sine):
    """One microphone "mic" in the scene, listened for."""
    add_picture(bench)
    add_mic(bench, sine())
    mode(bench)
    wait_link(bench, "the microphone chosen", name="mic", found=True)


@pytest.fixture
def rtmp(bench):
    """RTMP servers for the main and the second output, each started again after a stream ends."""
    servers = []
    for url, key in (MAIN, SECOND):
        cmd = f"while true; do ffmpeg -nostdin -loglevel quiet -f flv -listen 1 -i {url}/{key} -c copy -f null -; " \
              "sleep 0.2; done"
        servers.append(subprocess.Popen(["bash", "-c", cmd], start_new_session=True))
    yield
    # no output may be left running: OBS asks before it quits with a stream on
    if obs_running() and bench.ws is not None:
        req(bench, "link_freeze", {"on": False})
        second(bench, "remove")
        profile(bench, "Output", "DelayEnable", "false")
        if active(bench):
            bench.ws.stop_stream()
            wait_until(lambda: not active(bench), ceiling=60, what="the stream over")
    for p in servers:
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()
    if os.path.exists(SERVICE_JSON):
        os.remove(SERVICE_JSON)


def wait_listening(server):
    """Until the RTMP server is there again: it takes one stream and starts anew. A connection made to find out would
    be that one stream, so the kernel's table is read."""
    port = f":{int(server[0].split(':')[2].split('/')[0]):04X}"

    def listening():
        with open("/proc/net/tcp") as f:
            rows = [line.split() for line in f.readlines()[1:]]
        return any(r[1].endswith(port) and r[3] == "0A" for r in rows)
    wait_until(listening, ceiling=20, interval=0.05, what=f"the RTMP server on {port}")


def stream_service(bench):
    bench.ws.set_stream_service_settings("rtmp_custom", {"server": MAIN[0], "key": MAIN[1]})


def active(bench):
    return bench.ws.get_stream_status().output_active


def start_stream(bench):
    stream_service(bench)
    wait_until(lambda: not active(bench), ceiling=40, what="the last stream over")
    wait_listening(MAIN)
    bench.ws.start_stream()
    wait_until(lambda: active(bench), ceiling=40, what="the stream")
    wait_link(bench, "live", live=True)


def stop_stream(bench):
    bench.ws.stop_stream()
    wait_until(lambda: not active(bench), ceiling=60, what="the stream over")


def second(bench, action, **kw):
    return req(bench, "link_output",
               {"name": "second", "action": action, "server": SECOND[0], "key": SECOND[1], "track": 1, **kw})


def second_active(bench):
    return any(o["name"] == "second" and o["active"] for o in state(bench)["outputs"])


def start_second(bench, **kw):
    wait_listening(SECOND)
    assert second(bench, "start", **kw)["started"]
    wait_until(lambda: second_active(bench), ceiling=40, what="the second output")


def profile(bench, category, name, value):
    bench.ws.set_profile_parameter(category, name, value)


def only_tracks(bench, source, *tracks):
    bench.ws.set_input_audio_tracks(source, {str(n): n in tracks for n in range(1, 7)})


def edit_ini(path, section, values):
    ini = configparser.ConfigParser(interpolation=None)
    ini.optionxform = str
    ini.read(path, encoding="utf-8-sig")
    if section not in ini:
        ini[section] = {}
    ini[section].update(values)
    with open(path, "w") as f:
        ini.write(f, space_around_delimiters=False)


# ---- the live gate ----------------------------------------------------------------------------------------------
def test_stream_start_stop(bench, mic, rtmp):
    """R73, R74: without a stream there is no callback; a stream brings the microphone, the end of it takes it away."""
    assert_nothing(bench)
    assert state(bench)["live"] is False
    start_stream(bench)
    assert state(bench)["tracks"] == 1
    assert_heard(bench)
    stop_stream(bench)
    wait_link(bench, "not live", live=False)
    assert_nothing(bench)


def test_recording_and_replay_are_no_stream(bench, sine, rtmp):
    """R75: a recording and a replay buffer running are not a stream; a stream beside them is."""
    bench.stop_obs()
    edit_ini(PROFILE, "AdvOut", {"RecRB": "true", "RecRBTime": "10"})
    bench.restart_obs()
    add_picture(bench)
    add_mic(bench, sine())
    mode(bench)
    bench.ws.start_record()
    bench.ws.start_replay_buffer()
    wait_until(lambda: bench.ws.get_record_status().output_active, what="the recording")
    wait_until(lambda: bench.ws.get_replay_buffer_status().output_active, what="the replay buffer")
    wait_link(bench, "the microphone chosen", found=True)
    assert_nothing(bench)
    assert state(bench)["live"] is False
    start_stream(bench)
    assert_heard(bench)
    stop_stream(bench)
    wait_link(bench, "not live", live=False)
    assert_nothing(bench)
    bench.ws.stop_replay_buffer()
    bench.stop_record()


def test_multistream(bench, mic, rtmp):
    """R76: a second service output counts like the main one; live while either runs, and either alone."""
    start_stream(bench)
    start_second(bench)
    assert_heard(bench)
    second(bench, "stop")
    wait_until(lambda: not second_active(bench), what="the second output over")
    wait_link(bench, "live on the main output alone", live=True, send_open=True)
    assert_heard(bench)
    start_second(bench)
    stop_stream(bench)
    wait_link(bench, "live on the second output alone", live=True, send_open=True)
    assert_heard(bench)
    second(bench, "stop")
    wait_link(bench, "not live", live=False)
    assert_nothing(bench)


def test_stop_signal_closes_without_a_look(bench, mic, rtmp):
    """R74, R76: the stop signal of the last output closes the send flag by itself; that of one of two does not."""
    start_stream(bench)
    start_second(bench)
    assert_heard(bench)
    req(bench, "link_freeze", {"on": True})
    second(bench, "stop")
    wait_until(lambda: not second_active(bench), what="the second output over")
    assert state(bench)["send_open"] is True
    stop_stream(bench)
    s = state(bench)
    assert s["send_open"] is False and s["live"] is True, s  # nothing has looked since
    req(bench, "link_freeze", {"on": False})
    wait_link(bench, "not live", live=False)


def test_stop_with_stream_delay(bench, mic, rtmp):
    """R74: with a stream delay nothing is sent from the press of «Stop», although OBS goes on sending the delayed
    part and calls the output active."""
    profile(bench, "Output", "DelayEnable", "true")
    profile(bench, "Output", "DelaySec", "20")
    started = log_count("==== Streaming Start")
    start_stream(bench)
    assert_heard(bench)  # live from the press of «Start»: what is said now goes out, late
    # OBS takes a «Stop» only once the delay has run out and the stream has really started
    wait_until(lambda: log_count("==== Streaming Start") > started, ceiling=90, what="the delayed start")
    bench.ws.stop_stream()
    wait_link(bench, "not live at the press of Stop", live=False, send_open=False)
    assert active(bench), "the delayed part is over before it could be looked at"
    assert_nothing(bench)
    wait_until(lambda: not active(bench), ceiling=90, what="the delayed part over")
    assert_nothing(bench)


def test_start_during_delayed_stop(bench, mic, rtmp):
    """R73, R74: an output started again while its delayed part is still going out is live again, although it never
    stopped being active."""
    start_second(bench, delay=20)
    wait_link(bench, "live", live=True, send_open=True)
    second(bench, "stop")
    wait_link(bench, "not live at the stop", live=False, send_open=False)
    assert second_active(bench)
    assert second(bench, "start")["started"]
    wait_link(bench, "live again", live=True, send_open=True)
    assert_heard(bench)
    second(bench, "remove")
    wait_link(bench, "not live", live=False)


def test_stop_sooner_than_the_delay(bench, mic, rtmp):
    """R74: «Stop» pressed before the delay has run out. The output still connects when it has, although it was told to
    stop, and nothing is sent then either."""
    connected = f"Connection to {SECOND[0]}"
    before = log_count(connected)
    start_second(bench, delay=20)
    wait_link(bench, "live", live=True, send_open=True)
    assert_heard(bench)
    second(bench, "stop")
    assert log_count(connected) == before, "the delay ran out before «Stop»"
    wait_link(bench, "not live at the stop", live=False, send_open=False, attached=False)
    ring(bench)
    wait_until(lambda: not second_active(bench), ceiling=90, what="the delayed part over")
    assert log_count(connected) > before, "the delayed start never came"
    got = ring(bench)
    assert got["samples"] == 0, got


# ---- R78: what viewers do not hear is zeroes --------------------------------------------------------------------
def fader(bench, mul):
    bench.ws.set_input_volume("mic", vol_mul=mul)


SILENCERS = {
    "mute": (lambda b: b.ws.set_input_mute("mic", True), lambda b: b.ws.set_input_mute("mic", False)),
    "fader": (lambda b: fader(b, 0.0), lambda b: fader(b, 1.0)),
    "push_to_talk": (lambda b: req(b, "link_push_to_talk", {"source": "mic", "on": True}),
                     lambda b: req(b, "link_push_to_talk", {"source": "mic", "on": False})),
}


@pytest.mark.parametrize("how", list(SILENCERS))
def test_mute_is_zero(bench, mic, rtmp, how):
    """R78: muted, the fader all the way down, push-to-talk not pressed: zeroes, and the microphone again after."""
    silence, restore = SILENCERS[how]
    start_stream(bench)
    assert_heard(bench)
    silence(bench)
    assert_zeroes(bench)
    restore(bench)
    assert_heard(bench)
    stop_stream(bench)


def test_not_in_program_is_zero(bench, mic, rtmp):
    """R78: a microphone of another scene is not in the program."""
    bench.ws.create_scene("away")
    start_stream(bench)
    assert_heard(bench)
    bench.ws.set_current_program_scene("away")
    assert_zeroes(bench)
    bench.ws.set_current_program_scene("bench")
    assert_heard(bench)
    stop_stream(bench)


def test_recording_only_track_is_zero(bench, mic, rtmp):
    """R78: a microphone on track 2 only is not heard by a stream on track 1, recorded though it is."""
    only_tracks(bench, "mic", 2)
    bench.ws.start_record()
    start_stream(bench)
    assert state(bench)["tracks"] == 1
    assert_zeroes(bench)
    only_tracks(bench, "mic", 1)
    assert_heard(bench)
    only_tracks(bench, "mic", 2)
    assert_zeroes(bench)
    stop_stream(bench)
    wait_link(bench, "not live", live=False)
    bench.stop_record()


def test_stream_on_track_2(bench, sine, rtmp):
    """R78: the tracks that count are the ones the outputs carry: a stream set to track 2 hears a microphone that is
    on track 2 only."""
    bench.stop_obs()
    edit_ini(PROFILE, "AdvOut", {"TrackIndex": "2"})
    bench.restart_obs()
    add_picture(bench)
    add_mic(bench, sine())
    only_tracks(bench, "mic", 2)
    mode(bench)
    start_stream(bench)
    assert state(bench)["tracks"] == 2
    assert_heard(bench)
    only_tracks(bench, "mic", 1)
    assert_zeroes(bench)
    stop_stream(bench)


def test_vod_track_is_not_heard_live(bench, sine, rtmp):
    """R78: the second audio track of the stream output, the one of the recording of past broadcasts, does not reach
    the viewers of the stream."""
    bench.stop_obs()
    inis = [f"{CONFIG}/user.ini", f"{CONFIG}/global.ini"]
    before = {}
    for path in inis:
        with open(path, "rb") as f:
            before[path] = f.read()
        edit_ini(path, "General", {"EnableCustomServerVodTrack": "true"})
    edit_ini(PROFILE, "AdvOut", {"VodTrackEnabled": "true", "VodTrackIndex": "2"})
    try:
        bench.restart_obs()
        add_picture(bench)
        add_mic(bench, sine())
        only_tracks(bench, "mic", 2)
        mode(bench)
        start_stream(bench)
        s = state(bench)
        main = [o for o in s["outputs"] if o["active"]]
        assert [(o["track"], o.get("second_track")) for o in main] == [(1, 2)], s
        assert s["tracks"] == 1
        assert_zeroes(bench)
        stop_stream(bench)
    finally:
        if active(bench):
            stop_stream(bench)
        bench.stop_obs()
        for path, content in before.items():
            with open(path, "wb") as f:
                f.write(content)
        bench.restart_obs()


@pytest.mark.skipif(SERIES == "33", reason="OBS 33 has no «Monitor Only»")
def test_monitor_only_is_zero(bench, mic, rtmp):
    """R78: «Monitor Only» reaches the callback as not muted and the viewers as nothing; set before the stream it is
    silent from the first sample."""
    bench.ws.set_input_audio_monitor_type("mic", "OBS_MONITORING_TYPE_MONITOR_ONLY")
    start_stream(bench)
    assert_zeroes(bench)
    stop_stream(bench)
    wait_link(bench, "not live", live=False)
    ring(bench)
    start_stream(bench)
    got = gather(bench)
    assert got["sound_samples"] == 0, got
    bench.ws.set_input_audio_monitor_type("mic", "OBS_MONITORING_TYPE_NONE")
    assert_heard(bench)
    bench.ws.set_input_audio_monitor_type("mic", "OBS_MONITORING_TYPE_MONITOR_ONLY")
    assert_zeroes(bench)
    stop_stream(bench)


@pytest.mark.skipif(SERIES == "33", reason="OBS 33 has no «Monitor Only»")
def test_monitor_only_is_noticed_at_once(bench, mic, rtmp):
    """R78: «Monitor Only» switched during a stream is taken from the source's signal, without a look at the world: no
    more than the 100 ms frame that was being filled still carries sound."""
    start_stream(bench)
    assert_heard(bench)
    req(bench, "link_freeze", {"on": True})
    bench.ws.set_input_audio_monitor_type("mic", "OBS_MONITORING_TYPE_MONITOR_ONLY")
    got = window(bench)
    assert got["sound_samples"] <= 4800, got  # one frame at 48 kHz
    bench.ws.set_input_audio_monitor_type("mic", "OBS_MONITORING_TYPE_NONE")
    assert_heard(bench)
    req(bench, "link_freeze", {"on": False})
    stop_stream(bench)


# ---- the source -------------------------------------------------------------------------------------------------
def listen_without_stream(bench):
    mode(bench, listen=True, check=True)


def three_mics(bench, sine):
    """Three microphones, "mic" chosen among them."""
    for i, name in enumerate(("mic", "mic2", "mic3")):
        add_mic(bench, sine(f"jbbmic{i}"), name)
    req(bench, "link_choose", {"source": "mic"})
    listen_without_stream(bench)
    assert_heard(bench)
    return state(bench)["uuid"]


def test_source_removed(bench, sine):
    """R85: the microphone deleted while listening: its callback goes; the only other microphone is taken."""
    add_mic(bench, sine())
    listen_without_stream(bench)
    assert_heard(bench)
    bench.ws.remove_input("mic")
    wait_link(bench, "the microphone lost", found=False, lost=True, attached=False)
    assert quiet_window(bench)["samples"] == 0
    add_mic(bench, sine("jbbother"), "another")
    wait_link(bench, "the only microphone taken", name="another", found=True, lost=False)
    assert_heard(bench)


def add_mic_again(bench, device, name="mic"):
    """Under a name a deleted source had: OBS frees it when the old one is destroyed, a moment after the removal."""
    def attempt():
        try:
            return add_mic(bench, device, name)
        except OBSSDKRequestError as e:
            assert e.code == 601, e  # the name is still taken
            return None
    return wait_until(attempt, ceiling=20, interval=0.1, what=f"{name} free again")


def test_source_recreated(bench, sine):
    """R86: deleted and made again under the same name, it is found by the name among others, and listening moves."""
    old = three_mics(bench, sine)
    bench.ws.remove_input("mic")
    wait_link(bench, "no choice between the two left", found=False, ambiguous=True, lost=True, attached=False)
    add_mic_again(bench, "jbbmic0.monitor")
    s = wait_link(bench, "found again", name="mic", found=True, lost=False)
    assert s["uuid"] != old
    assert [(m["name"], m["uuid"]) for m in s["saved"]] == [("mic", s["uuid"])]
    assert_heard(bench)


def test_several_microphones(bench, sine):
    """R89: with several and none chosen there is no callback anywhere; the choice brings it."""
    req(bench, "link_freeze", {"on": True})
    add_mic(bench, sine("jbbmic0"))
    add_mic(bench, sine("jbbmic1"), "mic2")
    req(bench, "link_freeze", {"on": False})
    listen_without_stream(bench)
    wait_link(bench, "ambiguous", found=False, ambiguous=True)
    assert_nothing(bench)
    assert req(bench, "link_choose", {"source": "mic2"})["chosen"]
    wait_link(bench, "the chosen one", name="mic2", found=True)
    assert_heard(bench)


def test_global_microphone_channel(bench, sine):
    """R89: the source of a global Mic/Aux channel is a microphone whatever its kind, and is listed first."""
    req(bench, "link_freeze", {"on": True})
    bench.add_media("aux")
    add_mic(bench, sine())
    bench.ws.remove_input("mic")
    req(bench, "link_channel", {"channel": 3, "source": "aux"})
    req(bench, "link_freeze", {"on": False})
    s = wait_link(bench, "the channel's source", name="aux", found=True)
    assert (s["sources"][0]["name"], s["sources"][0]["channel"]) == ("aux", True), s["sources"]
    req(bench, "link_channel", {"channel": 3, "source": ""})


def _collection_scenario(bench, devices, plugin):
    """There and back between the collection `bench` and a new one, three times; with `plugin` the microphone of each
    is checked on the way."""
    def switch(name):
        bench.ws.set_current_scene_collection(name)
        wait_until(lambda: bench.ws.get_scene_collection_list().current_scene_collection_name == name,
                   what=f"collection {name}")

    add_mic(bench, devices[0])
    if plugin:
        listen_without_stream(bench)
        assert_heard(bench)
        first = state(bench)["uuid"]
    bench.ws.create_scene_collection("other")
    wait_until(lambda: bench.ws.get_scene_collection_list().current_scene_collection_name == "other",
               what="collection other")
    scene = bench.ws.get_scene_list().scenes[0]["sceneName"]
    if plugin:
        wait_link(bench, "no microphone in the new collection", found=False, attached=False)
        req(bench, "link_freeze", {"on": True})
    add_mic(bench, devices[1], "guest", scene)
    add_mic(bench, devices[2], "mic", scene)
    if plugin:
        req(bench, "link_freeze", {"on": False})
    for _ in range(3):
        if plugin:
            wait_link(bench, "found by its name", name="mic", found=True)
            assert state(bench)["uuid"] != first
            assert_heard(bench)
        switch("bench")
        if plugin:
            wait_link(bench, "found again", name="mic", found=True)
            assert_heard(bench)
        switch("other")


def test_collection_switch(bench, sine):
    """R87: another scene collection: the callback leaves, and the microphone used before is found there by name.
    Saving still works and nothing is left behind (OBS leaks a little on each switch by itself)."""
    devices = [sine(f"jbbmic{i}") for i in range(3)]
    bench.stop_obs()
    bench.reset_config()
    bench.restart_obs(env={"JBB_NO_PLUGIN": "1"})
    _collection_scenario(bench, devices, plugin=False)
    assert bench.stop_obs() == 0
    expected = leak_count(log())

    for f in os.listdir(f"{CONFIG}/basic/scenes"):
        if f.startswith("other"):
            os.remove(f"{CONFIG}/basic/scenes/{f}")
    bench.reset_config()
    bench.restart_obs()
    _collection_scenario(bench, devices, plugin=True)
    assert log_count('[jeetbot-link] microphone "mic" is gone') >= 6
    assert bench.stop_obs() == 0
    assert "Not all sources were cleared" not in log()
    assert leak_count(log()) == expected
    assert read_collection() is not None
    bench.restart_obs()


def test_source_destroyed_while_streaming(bench, sine, rtmp):
    """R85: twenty microphones deleted under the tap, by the two routes OBS has: removing the input, and removing its
    last scene item, which ends in the destroy signal alone. Nothing looks at the world while each one dies: the
    callback leaves it by the destroy signal."""
    add_picture(bench)
    device = sine()
    mode(bench)
    start_stream(bench)
    for i in range(20):
        name = f"rm{i}"
        item = add_mic(bench, device, name).scene_item_id
        wait_link(bench, f"tapped {name}", name=name, attached=True)
        req(bench, "link_freeze", {"on": True})
        if i % 2:
            bench.ws.remove_scene_item("bench", item)
        else:
            bench.ws.remove_input(name)
        wait_link(bench, f"the callback off {name}", attached=False)
        req(bench, "link_freeze", {"on": False})
        wait_link(bench, f"{name} lost", found=False, attached=False)
    assert quiet_window(bench)["samples"] == 0
    stop_stream(bench)
