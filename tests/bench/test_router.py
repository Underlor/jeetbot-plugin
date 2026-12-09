""""Enable" and "Undo" (R62-R68): moving OBS monitoring to a device no input hears and the streamer hears, through
libobs and the profile's [Audio] keys, with an undo record in the profile's [Jeetbot] section. The mixer is the one of
test_selftest.py: monitoring on `virt`, which the "headset" `hw` and the "stream bus" `streammix` both get by loopback;
`streammic` takes the stream bus as a microphone, so the stream hears what monitoring plays until monitoring moves."""
import os
import time

import pytest

from lib import obsbench
from lib.mixer import LATENCY_MS, load, mixer_setup, null_sink, pactl, sink_input_of, unload
from lib.obsbench import REF_DB, log, log_count, log_lines, profile_ini_section, wait_until
from routing import add_capture, ears, monitor_on, probe_twins, route, route_ends

SERIES = os.environ.get("BENCH_OBS_SERIES")


def leaking_mixer(bench, m):
    monitor_on(bench, "Virt", "virt")
    add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")


# [Audio] keys OBS gives a default, which any save of the profile writes (OBSBasic::InitBasicConfigDefaults)
OBS_AUDIO_DEFAULTS = {"MonitoringDeviceName", "MonitoringDeviceId", "SampleRate", "ChannelSetup", "MeterDecayRate",
                      "PeakMeterType"}


def media_state(bench):
    return bench.ws.get_media_input_status("media").media_state


def ini_items(section):
    """The key=value lines of one section as profile_ini_section gives it -> a dict."""
    return dict(line.split("=", 1) for line in section.splitlines()[1:] if "=" in line)


def device(bench):
    return bench.state()["device"]["id"]


def undo(bench):
    return bench.bench_req("monitor_route_undo")


def test_route_mixer(bench):
    """R62: the check finds the stream bus hearing the monitoring device, the ears probe finds the headset hearing it,
    and "Enable" moves monitoring to the headset, which no input hears; libobs and the profile both say so, and the
    undo record is written."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        assert ears()["Headset"][0] == "yes"
        assert log_lines(r'route: try "Headset" id=hw why=ears -> pass')
        assert log_lines(r'route: set "Headset" id=hw from "Virt" id=virt had_keys=')
        assert device(bench) == "hw"
        audio = profile_ini_section("Audio")
        assert "MonitoringDeviceId=hw\n" in audio and "MonitoringDeviceName=Headset\n" in audio
        record = profile_ini_section("Jeetbot")
        for line in ("RoutedFromName=Virt", "RoutedFromId=virt", "RoutedToId=hw"):
            assert line + "\n" in record, record


def test_route_mixer_many_virtual(bench):
    """R62, R69: more virtual mixer devices than ears probes, all listed before the headset (as Sonar's are): the
    headset is still probed, so "Enable" finds it; the cap leaves out only virtual devices and the log names them."""
    extra = [null_sink(f"aux{i}", f"SteelSeries Sonar - Aux {i}") for i in range(16)]
    try:
        with mixer_setup(bench) as m:
            leaking_mixer(bench, m)
            assert route(bench) == "routed"
            assert ears()["Headset"][0] == "yes"
            assert log_lines(r'route: try "Headset" id=hw why=ears -> pass')
            skipped = log_lines(r'route: no ears probe for "')
            assert len(skipped) == 4 and all('"SteelSeries Sonar - Aux ' in ln for ln in skipped), skipped
    finally:
        for index in extra:
            unload(index)


def test_route_only_output_captures_take_an_endpoint_out(bench):
    """R62: an endpoint is left out of "Enable" as captured only for an output capture of it. A microphone's device
    id (here PulseAudio's monitor source of Monitor2, which an input capture may take) is no such capture: the
    measurement decides about that endpoint like about any other."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        add_capture(bench, m, "monmic", "pulse_input_capture", "mon2.monitor")
        assert route(bench) == "routed"
        assert not log_lines(r"-> captured")


def test_route_second_fix_keeps_origin(bench):
    """R64, R67: "Fix" again on a moved setup - an input now hears the device monitoring was moved to - moves it on,
    and the record still leads back to where the first "Fix" started: one "Undo" brings monitoring and the profile
    back to how they were before either."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        before = profile_ini_section("Audio")
        assert route(bench) == "routed" and device(bench) == "hw"
        # a second headset the first one feeds, and a microphone on the first one's sound
        m.modules["hw2"] = null_sink("hw2", "Headset 2")
        m.modules["hw2ears"] = load("module-loopback", "source=hw.monitor", "sink=hw2", f"latency_msec={LATENCY_MS}")
        pactl("set-sink-input-volume", str(sink_input_of(m.modules["hw2ears"])), "0dB")
        add_capture(bench, m, "hwmic", "pulse_input_capture", "hw.monitor")
        time.sleep(3)  # a new loopback passes its first second or so late, past the delays the check looks at
        assert route(bench) == "routed"
        assert device(bench) == "hw2"
        assert log_lines(r'route: moved before: the record keeps "Virt" id=virt')
        record = ini_items(profile_ini_section("Jeetbot"))
        assert record["RoutedFromId"] == "virt" and record["RoutedToId"] == "hw2", record
        assert undo(bench) == {"ok": True}
        assert device(bench) == "virt"
        after = ini_items(profile_ini_section("Audio"))
        expected = dict(ini_items(before), MonitoringDeviceName="Virt", MonitoringDeviceId="virt")
        assert {k: after.get(k) for k in expected} == expected
        assert set(after) - set(expected) <= OBS_AUDIO_DEFAULTS
        assert ini_items(profile_ini_section("Jeetbot")) == {}


def assert_not_written(audio_before):
    """The bench profile has no trace of a move: no record, and an [Audio] section as before, give or take the defaults
    any save of the profile writes."""
    after = ini_items(profile_ini_section("Audio"))
    before = ini_items(audio_before)
    assert after.get("MonitoringDeviceId") != "hw", after
    assert {k: after.get(k) for k in before} == before
    assert set(after) - set(before) <= OBS_AUDIO_DEFAULTS
    assert profile_ini_section("Jeetbot") == ""


def _start_ask(bench, m):
    """"Enable" on the named mixer up to its question about the headset -> the count of route ends before it."""
    monitor_on(bench, "Speakers (Bench Nova)", "virt")
    add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
    n = len(route_ends())
    assert bench.bench_req("monitor_route") == {"ok": True}
    wait_until(lambda: bench.state()["ask"] == "play", ceiling=40, what="the question")
    assert device(bench) == "hw"
    return n


def test_route_ask_ends_when_output_starts(bench):
    """R57, R63: a recording that starts while "Enable" waits for the answer ends the move at once and monitoring goes
    back: it never stays on a device nobody confirmed while an output runs."""
    with mixer_setup(bench, "named") as m:
        n = _start_ask(bench, m)
        bench.ws.start_record()
        try:
            wait_until(lambda: len(route_ends()) > n, ceiling=5, what="the end of Enable")
            assert route_ends()[-1] == "aborted"
            assert log_lines(r"route: stopped: an output started")
            # the dock's state is published right after the end line
            wait_until(lambda: device(bench) == "virt", ceiling=5, what="monitoring back on virt")
            assert profile_ini_section("Jeetbot") == ""
        finally:
            os.remove(bench.stop_record())


def test_route_ask_ends_when_monitoring_moves(bench):
    """R63, R67: the streamer picks another device while "Enable" waits for the answer: the move ends and leaves
    monitoring where the streamer put it; nothing is written."""
    with mixer_setup(bench, "named") as m:
        before = profile_ini_section("Audio")
        n = _start_ask(bench, m)
        assert bench.set_monitoring_device("Monitor2", "mon2") == {"ok": True}
        wait_until(lambda: len(route_ends()) > n, ceiling=10, what="the end of Enable")
        assert route_ends()[-1] == "aborted"
        assert log_lines(r'route: monitoring went to "Monitor2" id=mon2 during the move')
        assert log_lines(r'route: monitoring is on "Monitor2" id=mon2, not where the move put it: left there')
        assert device(bench) == "mon2"
        assert_not_written(before)


def test_route_ask_ends_on_new_profile(bench):
    """R63, R67: a new profile made while "Enable" waits for the answer (New, like Duplicate and Rename, switches
    profiles with no warning before): the move ends at once, the new profile keeps the device it brings, and neither
    profile gets the move written into it."""
    with mixer_setup(bench, "named") as m:
        before = profile_ini_section("Audio")
        n = _start_ask(bench, m)
        bench.ws.create_profile("made")
        try:
            wait_until(lambda: len(route_ends()) > n, ceiling=5, what="the end of Enable")
            assert route_ends()[-1] == "aborted"
            assert log_lines(r"route: stopped: profile change")
            wait_until(lambda: device(bench) != "hw", ceiling=5, what="monitoring off the headset")
            assert_not_written(before)
            with open(f"{obsbench.CONFIG}/basic/profiles/made/basic.ini", errors="replace") as f:
                made = f.read()
            assert "[Jeetbot]" not in made and "MonitoringDeviceId=hw\n" not in made
        finally:
            bench.set_profile("bench")
            bench.ws.remove_profile("made")


def test_route_no_candidate(bench):
    """R62: no device to move to (nothing else hears the monitoring device, and no name suggests one): monitoring
    stays where it was and the profile is not written."""
    monitor_on(bench, "Monitor2", "mon2")
    add_capture(bench, None, "desk", "pulse_output_capture", "mon2.monitor")
    before = profile_ini_section("Audio")
    assert route(bench) == "no_candidate"
    assert device(bench) == "mon2"
    assert profile_ini_section("Audio") == before and profile_ini_section("Jeetbot") == ""
    assert not log_lines(r"route: set ")
    assert log_lines(r'route: not "Monitor2" id=mon2 -> monitoring')


def _ask(bench, heard):
    n = log_count("route: ask ")
    wait_until(lambda: log_count("route: ask ") > n, what="the ask step")
    time.sleep(0.5)
    assert bench.bench_req("test_answer", {"heard": heard}) == {"ok": True}


def test_route_ask_path(bench):
    """R63: a device without measured proof (same product name as the monitoring device) is tried only after the
    question: "no" goes on to the next and in the end back to where it was; "yes" lets the measurement decide."""
    with mixer_setup(bench, "named") as m:
        monitor_on(bench, "Speakers (Bench Nova)", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")

        n = len(route_ends())
        assert bench.bench_req("monitor_route") == {"ok": True}
        _ask(bench, False)
        wait_until(lambda: len(route_ends()) > n, ceiling=60, what="the end of Enable")
        assert route_ends()[-1] == "no_pass"
        assert log_lines(r'route: try "Headset \(Bench Nova Chat\)" id=hw why=same-product -> asked-no')
        assert log_lines(r"check: chime played")
        assert device(bench) == "virt" and profile_ini_section("Jeetbot") == ""

        n = len(route_ends())
        assert bench.bench_req("monitor_route") == {"ok": True}
        _ask(bench, True)
        wait_until(lambda: len(route_ends()) > n, ceiling=60, what="the end of Enable")
        assert route_ends()[-1] == "routed"
        assert log_lines(r'route: try "Headset \(Bench Nova Chat\)" id=hw why=same-product -> pass')
        assert device(bench) == "hw"


@pytest.mark.parametrize("keys", ["absent", "present"])
def test_route_undo_exact(bench, keys):
    """R64: "Undo" puts the profile's [Audio] section back - every key with its value from before - removes the record
    and moves monitoring back to the exact name and id; twice in a row. libobs keeps every default OBS sets as a user
    value too (config_set_item_default), so the monitoring keys always count as set, and any save of the profile, OBS's
    own included, writes OBS's [Audio] defaults; the section may gain those, nothing else. Here monitoring was moved to
    virt without the profile keys, so with keys absent "Undo" writes virt's."""
    with mixer_setup(bench) as m:
        if keys == "present":
            bench.stop_obs()
            with open(obsbench.PROFILE) as f:
                text = f.read()
            with open(obsbench.PROFILE, "w") as f:
                f.write(text.replace("[Audio]\n", "[Audio]\nMonitoringDeviceName=Virt\nMonitoringDeviceId=virt\n", 1))
            bench.restart_obs()
        leaking_mixer(bench, m)
        for _ in range(2):
            before = profile_ini_section("Audio")
            assert route(bench) == "routed"
            assert profile_ini_section("Audio") != before
            assert undo(bench) == {"ok": True}
            after = ini_items(profile_ini_section("Audio"))
            expected = dict(ini_items(before), MonitoringDeviceName="Virt", MonitoringDeviceId="virt")
            assert {k: after.get(k) for k in expected} == expected
            assert set(after) - set(expected) <= OBS_AUDIO_DEFAULTS
            assert ini_items(profile_ini_section("Jeetbot")) == {}  # libobs removes keys, never a section
            assert device(bench) == "virt"
            assert log_lines(r'route: undo -> "Virt" id=virt')
        assert undo(bench) == {"ok": False, "error": "no_record"}


def test_route_record_without_origin_dropped(bench):
    """R64, R67: a record that does not name the device it came from could never be undone: it is removed, the line
    is no longer the moved one, monitoring and [Audio] stay, and "Undo" has nothing to do."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        audio = profile_ini_section("Audio")
        bench.ws.set_profile_parameter("Jeetbot", "RoutedFromName", None)
        wait_until(lambda: not bench.state()["routed"], what="the record dropped")
        assert log_lines(r"route: the record to id=hw names no device it came from: removed saved=1")
        assert "RoutedToId" not in ini_items(profile_ini_section("Jeetbot"))
        assert device(bench) == "hw" and profile_ini_section("Audio") == audio
        assert undo(bench) == {"ok": False, "error": "no_record"}
        assert bench.state()["routing"] != "undo_failed"


def test_undo_back_to_measured_device_no_hint(bench):
    """R60, R64: "Enable" measured both devices, so its end and "Undo" take the stored results of the device they
    leave monitoring on as the last check: no hint after the move back (the leak is muted, nothing else to say). An
    input those results do not cover still brings the hint."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        assert log_lines(r"route: baseline hw from results: (\d+) of \1 inputs")
        bench.ws.set_input_mute("streammic", True)
        assert undo(bench) == {"ok": True}
        assert log_lines(r"route: baseline virt from results: (\d+) of \1 inputs")
        wait_until(lambda: bench.state()["routing"] == "clean", what="the clean line after Undo")
        time.sleep(5)  # past the tick and the settle time: nothing brings the hint
        assert bench.state()["routing"] == "clean"
        add_capture(bench, m, "other", "pulse_output_capture", "hw.monitor")
        wait_until(lambda: bench.state()["routing"] == "hint", what="the hint for the new input")


def test_route_restart_persists(bench):
    """R62: after a restart OBS opens the routed device from the profile, OBS's own save kept the record, and
    "Undo" still works."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        bench.restart_obs()
        assert device(bench) == "hw"
        assert "RoutedToId=hw\n" in profile_ini_section("Jeetbot")
        assert log_lines(r"route: record to=hw current=hw valid=1")
        assert undo(bench) == {"ok": True}
        assert device(bench) == "virt"


def test_route_user_takes_over(bench):
    """R67: the user picks another device after the move: the record no longer counts, there is nothing to undo, and
    it is removed, so that the device picked back later by hand does not revive an "Undo" of the old move."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        monitor_on(bench, "Monitor2", "mon2")
        assert undo(bench) == {"ok": False, "error": "no_record"}
        assert device(bench) == "mon2"
        wait_until(lambda: log_lines(r"route: monitoring is on id=mon2, not on id=hw: record removed saved=1"),
                   what="the record removed")
        assert ini_items(profile_ini_section("Jeetbot")) == {}
        monitor_on(bench, "Headset", "hw")
        time.sleep(3)  # past the tick
        assert undo(bench) == {"ok": False, "error": "no_record"}
        assert bench.state()["routed"] is False


def test_route_profile_switch(bench):
    """R68: another profile brings its own device and no record; switching back brings the routed device and its
    undo."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        bench.set_profile("other")
        wait_until(lambda: device(bench) != "hw", what="the other profile's device")
        assert undo(bench) == {"ok": False, "error": "no_record"}
        bench.set_profile("bench")
        wait_until(lambda: device(bench) == "hw", what="the routed device back")
        assert undo(bench) == {"ok": True}
        assert device(bench) == "virt"
        bench.ws.remove_profile("other")


def test_routed_device_lost(bench):
    """R66: the routed device goes away: the plugin says so and reverts nothing; it says so again when it is back."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        assert route(bench) == "routed"
        m.unload_sink("hw")
        wait_until(lambda: log_lines(r'route: device "Headset" id=hw missing'), what="the missing line")
        assert device(bench) == "hw" and "RoutedToId=hw\n" in profile_ini_section("Jeetbot")
        m.reload_sink("hw")
        wait_until(lambda: log_lines(r'route: device "Headset" id=hw back'), what="the back line")


def test_stock_sources_after_route(bench):
    """R65: a source on OBS's own monitoring moves with it: after the move it reaches the recording once, at its own
    fader (before, an output capture of the monitoring device recorded it too)."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "desk", "pulse_output_capture", "virt.monitor")
        bench.add_media("media")
        bench.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
        if SERIES != "31":  # 32+: deduplication keeps it single before the move too
            assert bench.measure()[1] == pytest.approx(REF_DB, abs=1.0)
        # a sine under the marker makes the capture noisy and the check stops: pause it (mute does not reach OBS's
        # monitoring, and a pause sent before the media plays is lost)
        wait_until(lambda: media_state(bench) == "OBS_MEDIA_STATE_PLAYING", what="the media playing")
        bench.ws.trigger_media_input_action("media", "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_PAUSE")
        wait_until(lambda: media_state(bench) == "OBS_MEDIA_STATE_PAUSED", what="the media paused")
        assert route(bench) == "routed"
        assert device(bench) != "virt"
        bench.ws.trigger_media_input_action("media", "OBS_WEBSOCKET_MEDIA_INPUT_ACTION_PLAY")
        # a resumed media source reads a few dB low for some seconds, as after any re-activation: poll the level
        levels = []
        wait_until(lambda: levels.append(bench.measure(seconds=2)[1]) or abs(levels[-1] - REF_DB) <= 0.5,
                   ceiling=40, what=f"the recording at {REF_DB} dB")


def test_route_refused_while_recording(bench):
    """R57, decision of the move: "Enable" does nothing while a recording runs."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        bench.ws.start_record()
        wait_until(lambda: bench.ws.get_record_status().output_active, what="recording")
        assert bench.bench_req("monitor_route") == {"ok": False, "error": "recording"}
        bench.stop_record()
        assert probe_twins() == 0 and route_ends() == [] and not log_lines(r"route: start")
        assert device(bench) == "virt"


def test_undo_while_recording(bench):
    """R64: "Undo" works while live, and the twin never plays into the device the recording takes: the recording has
    the source at its fader level all the way through the switch."""
    with mixer_setup(bench) as m:
        leaking_mixer(bench, m)
        add_capture(bench, m, "desk", "pulse_output_capture", "virt.monitor")
        bench.add_media("media")
        bench.wait_state("media", "off")
        assert route(bench) == "routed"
        assert bench.set_own("media", -10) == {"ok": True}
        bench.wait_state("media", "own")
        time.sleep(2)
        bench.ws.start_record()
        time.sleep(2)
        assert undo(bench) == {"ok": True}
        time.sleep(3)
        path = bench.stop_record()
        rec = obsbench.decode_rec(path)
        os.remove(path)
        win = obsbench.SR // 10
        levels = [obsbench.rms_db(rec[i:i + win]) for i in range(obsbench.SR, len(rec) - win, win)]
        assert all(abs(x - REF_DB) <= 1.0 for x in levels), [round(x, 1) for x in levels]
        assert log_count("route: undo -> ") == 1
