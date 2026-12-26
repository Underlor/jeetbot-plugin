"""The «JeetBot» module as a whole: a linked account, the microphone and the streams of test_link_live.py, and the fake
server in place of the service (JBL_BENCH_SERVER, a bench build only). What the module does is judged by what the server
receives; the bench interface (vendor jeetbot_link_bench) presses the user's buttons and says what the module shows."""
import array
import base64
import json
import math
import os
import shutil
import signal
import subprocess
import time
import wave
from types import SimpleNamespace

import obsws_python as obsws
import pytest

from certificates import make_certificates
from fake_link_server import CHANNEL, CONTRACT, NO_ANSWER, FakeLinkServer
from lib.link_probe import Proxy
from lib.obsbench import CONFIG, LINK_CONFIG, PASSWORD, leak_count, log, log_count, wait_until
from test_link_live import (add_mic, add_picture, req, rtmp, second, second_active, sine, start_second, start_stream,
                            state, stop_stream, wait_link)

__all__ = ["rtmp", "sine"]  # fixtures of test_link_live.py

LINK_FILE = f"{LINK_CONFIG}/link.json"
MINUTE_MS = 60_000


def press(bench, action, **kw):
    req(bench, "link_action", {"action": action, **kw})


def advance(bench, ms):
    """Moves the module's clock forward."""
    req(bench, "link_advance", {"ms": ms})


def write_link(refresh):
    """link.json of an account that is linked already (on Linux the token is stored as it is)."""
    os.makedirs(LINK_CONFIG, exist_ok=True)
    with open(LINK_FILE, "w") as f:
        json.dump({"v": 1, "refresh": base64.b64encode(refresh.encode()).decode(), "channel": CHANNEL}, f)


def start_obs(bench, port):
    """OBS with the module pointed at the server on this port of this machine."""
    bench.restart_obs(env={"JBL_BENCH_SERVER": f"localhost:{port}"})


def add_devices(bench, device):
    add_picture(bench)
    add_mic(bench, device)
    wait_link(bench, "the microphone chosen", name="mic", found=True)


@pytest.fixture
def tokens():
    return SimpleNamespace(access="", refresh="")


@pytest.fixture
def linked(bench, link_server, sine, tokens):
    """OBS with a linked account and one microphone "mic" in the scene. -> the fake server"""
    tokens.access, tokens.refresh = link_server.link()
    write_link(tokens.refresh)
    start_obs(bench, link_server.port)
    add_devices(bench, sine())
    wait_link(bench, "linked and waiting", linked=True, status="waiting")
    return link_server


def loud(frame):
    return max(abs(s) for s in array.array("h", frame)) > 1000


def asked(server, name):
    return server.names().count(name)


def token_requests(server, grant):
    return [fields for _, path, fields in list(server.requests)
            if path == "/o/token/" and fields.get("grant_type") == grant]


def more_audio(server, count=15, sid=None):
    have = len(server.audio(sid))
    wait_until(lambda: len(server.audio(sid)) >= have + count, interval=0.1, what=f"{count} more audio frames")


def no_more_audio(server, seconds=1.5):
    have = len(server.received())
    time.sleep(seconds)
    assert len(server.received()) == have, "audio still arrives"


def listening(bench, server):
    """Until the server takes the microphone's sound and the module says so."""
    wait_link(bench, "listening", socket=True, attached=True, send_open=True)
    more_audio(server)
    # a capture that was just made delivers nothing for a moment, and silence stands in for it
    wait_until(lambda: loud(server.audio()[-1]), interval=0.1, what="the microphone's sound")
    assert not server.dropped


def closed(bench, server, sid):
    """R74: the recognition is ended, the connection closed, the microphone let go."""
    wait_until(lambda: sid in server.gone, what="the connection closed")
    wait_link(bench, "nothing tapped", socket=False, attached=False, send_open=False)
    no_more_audio(server)


def connections_to(port):
    """The TCP connections of this container with this port at one end, listeners left out. (OBS itself talks to
    obsproject.com, so not every connection is the module's.)"""
    end = f":{port:04X}"
    found = set()
    for table in ("/proc/net/tcp", "/proc/net/tcp6"):
        with open(table) as f:
            for row in (line.split() for line in f.readlines()[1:]):
                local, remote = row[1], row[2]
                if row[3] != "0A" and (local.endswith(end) or remote.endswith(end)):
                    found.add((local, remote))
    return found


# ---- when nothing may happen -----------------------------------------------------------------------------------
def test_idle_opens_nothing(bench, link_server, sine):
    """R71, R72: not linked, no connection of any kind and no callback; linked and no stream, one renewal of the sign-in
    at the start and nothing else, and no socket."""
    start_obs(bench, link_server.port)
    add_devices(bench, sine())
    time.sleep(3)
    s = wait_link(bench, "not linked", status="not_linked", linked=False, attached=False, socket=False)
    assert s["listen"] is True and s["send_open"] is False
    assert not connections_to(link_server.port) and not link_server.requests and not link_server.sids

    bench.stop_obs()
    _, refresh = link_server.link()
    write_link(refresh)
    start_obs(bench, link_server.port)
    wait_link(bench, "waiting for a stream", linked=True, status="waiting", channel=CHANNEL["name"])
    wait_until(lambda: link_server.requests, what="the renewal")
    time.sleep(3)
    assert [(path, fields["grant_type"]) for _, path, fields in link_server.requests] == [
        ("/o/token/", "refresh_token")]
    assert not link_server.sids and not state(bench)["attached"]


# ---- streams ---------------------------------------------------------------------------------------------------
def test_stream_start_stop(bench, linked, rtmp, tokens):
    """R73, R74, R83: a stream opens the socket, signs in, asks for recognition and sends the microphone; its end says
    goodbye and closes. During the stream there is nothing to check."""
    start_stream(bench)
    wait_link(bench, "listening", status="listening", channel_id=CHANNEL["id"])
    listening(bench, linked)
    assert linked.names() == ["authenticate", "asr_start"]
    sent = linked.events[0][3]
    assert sent["client"]["protocol"] == CONTRACT["client_events"]["authenticate"]["client"]["protocol"]
    assert sent["client"]["entry"].startswith("obs-link/") and len(sent["run_id"]) == 36
    press(bench, "check")
    assert state(bench)["check_left_ms"] == 0 and len(linked.sids) == 1

    linked.emit("asr_partial", CONTRACT["server_events"]["asr_partial"])
    wait_link(bench, "the words shown", phrase=CONTRACT["server_events"]["asr_partial"]["text"])
    stop_stream(bench)
    wait_until(lambda: asked(linked, "asr_stop"), what="asr_stop")
    closed(bench, linked, linked.sids[0])
    wait_link(bench, "waiting again", status="waiting", phrase="")
    assert not linked.stray

    text = log()
    for line in ("status: waiting for a stream", "status: listening to the microphone",
                 f"signed in to channel {CHANNEL['id']}"):
        assert f"[jeetbot-link] {line}" in text, line
    # no token, and no word of what was said
    assert tokens.refresh not in text and tokens.access not in text
    assert CONTRACT["server_events"]["asr_partial"]["text"] not in text


def test_multistream_is_one_session(bench, linked, rtmp):
    """R76: the session goes on while at least one of two stream outputs runs, and ends with the last."""
    start_stream(bench)
    listening(bench, linked)
    start_second(bench)
    stop_stream(bench)
    wait_link(bench, "live on the second output alone", live=True, socket=True)
    more_audio(linked)
    assert len(linked.sids) == 1 and asked(linked, "asr_start") == 1
    second(bench, "stop")
    wait_until(lambda: not second_active(bench), what="the second output over")
    closed(bench, linked, linked.sids[0])


def test_switch_off_during_a_stream(bench, linked, rtmp):
    """R79: the switch ends the listening at once; on again, it starts again. It is kept in config.json."""
    start_stream(bench)
    listening(bench, linked)
    press(bench, "switch", on=False)
    s = wait_link(bench, "off", status="off", listen=False)
    assert s["send_open"] is False and s["attached"] is False and s["live"] is True
    closed(bench, linked, linked.sids[0])
    with open(f"{LINK_CONFIG}/config.json") as f:
        assert json.load(f)["listen"] is False
    press(bench, "switch", on=True)
    wait_link(bench, "listening again", status="listening")
    listening(bench, linked)
    assert len(linked.sids) == 2
    stop_stream(bench)


def test_a_microphone_that_delivers_nothing_is_not_called_muted(bench, link_server, rtmp):
    """R88, R78: a device OBS gets nothing from: silence is sent, and it is not said to be muted in OBS."""
    _, refresh = link_server.link()
    write_link(refresh)
    start_obs(bench, link_server.port)
    add_devices(bench, "jbbnothere")  # no such device: the capture never delivers a sample
    start_stream(bench)
    wait_link(bench, "the server takes the sound", socket=True, attached=True, send_open=True)
    more_audio(link_server)
    s = state(bench)
    assert s["status"] == "listening" and not any(loud(f) for f in link_server.audio()), s
    assert "viewers do not hear" not in log()
    stop_stream(bench)


# ---- the check -------------------------------------------------------------------------------------------------
def test_check_five_minutes(bench, linked):
    """R81, R84: a check listens without a stream for 5 minutes or until the button is pressed again, and a restart of
    OBS does not bring it back."""
    press(bench, "check")
    wait_link(bench, "checking", status="checking", live=False)
    listening(bench, linked)
    linked.emit("asr_segment", CONTRACT["server_events"]["asr_segment"])
    wait_link(bench, "the phrase shown", phrase=CONTRACT["server_events"]["asr_segment"]["text"])
    advance(bench, 4 * MINUTE_MS)
    s = state(bench)
    assert s["status"] == "checking" and 0 < s["check_left_ms"] <= MINUTE_MS, s
    more_audio(linked)
    advance(bench, MINUTE_MS)
    wait_link(bench, "the check over", status="waiting", check_left_ms=0)
    closed(bench, linked, linked.sids[0])
    assert asked(linked, "asr_stop") == 1

    press(bench, "check")
    wait_link(bench, "checking again", status="checking")
    listening(bench, linked)
    press(bench, "check")
    wait_link(bench, "stopped by the button", status="waiting", check_left_ms=0)
    closed(bench, linked, linked.sids[1])

    press(bench, "check")
    listening(bench, linked)
    start_obs(bench, linked.port)
    wait_link(bench, "no check after the restart", linked=True, status="waiting", check_left_ms=0)
    sessions = len(linked.sids)
    time.sleep(2)
    assert len(linked.sids) == sessions and not state(bench)["attached"]


def test_stream_during_check(bench, linked, rtmp):
    """R82: a stream that starts during a check takes the session over without a gap, and the end of the stream
    is the end of the listening."""
    press(bench, "check")
    listening(bench, linked)
    start_stream(bench)
    wait_link(bench, "the stream's", status="listening", check_left_ms=0)
    listening(bench, linked)
    assert len(linked.sids) == 1 and linked.names() == ["authenticate", "asr_start"]
    stop_stream(bench)
    closed(bench, linked, linked.sids[0])
    assert state(bench)["status"] == "waiting"


# ---- what the server says --------------------------------------------------------------------------------------
def test_recognition_unavailable_is_tried_again(bench, linked):
    """R95: a refusal and an answer that does not come are both tried again, and the status says why meanwhile."""
    linked.script("asr_start", {"ok": False, "error": "asr_unavailable"}, NO_ANSWER)
    press(bench, "check")
    wait_link(bench, "unavailable", status="refused", refusal="asr_unavailable")
    wait_link(bench, "no answer", status="refused", refusal="unavailable")
    wait_link(bench, "listening at last", status="checking", refusal="")
    listening(bench, linked)
    assert asked(linked, "asr_start") == 3 and len(linked.sids) == 3
    assert log_count("[jeetbot-link] the server refused: asr_unavailable") == 1
    assert log_count("[jeetbot-link] status: the server refused (unavailable)") == 1


def test_no_subscription_waits(bench, linked, rtmp):
    """R96: no retry until a stream starts, a check, or 10 minutes."""
    refusal = {"ok": False, "error": "subscription_required"}
    linked.script("asr_start", refusal, refusal)
    press(bench, "check")
    wait_link(bench, "refused", status="refused", refusal="subscription_required", socket=False)
    time.sleep(3)
    assert asked(linked, "asr_start") == 1 and len(linked.sids) == 1
    start_stream(bench)  # a new stream asks again, and is refused again
    wait_until(lambda: asked(linked, "asr_start") == 2, what="asked again")
    wait_link(bench, "refused again", status="refused", socket=False)
    time.sleep(3)
    assert asked(linked, "asr_start") == 2
    advance(bench, 10 * MINUTE_MS)
    wait_link(bench, "listening", status="listening", refusal="")
    listening(bench, linked)
    stop_stream(bench)


def test_too_old_waits_for_the_user_and_a_newer_version_is_shown(bench, linked):
    """R98: "update_required" is not tried again until the user does something. R99: the version the server names is
    kept, and shown when it is newer."""
    newer = dict(CONTRACT["acks"]["authenticate"]["ok"], latest_version="99.0.0")
    linked.script("authenticate", {"ok": False, "error": "update_required"}, newer)
    press(bench, "check")
    wait_link(bench, "too old", status="refused", refusal="update_required", socket=False)
    advance(bench, 11 * MINUTE_MS)  # past the check and past any pause
    time.sleep(2)
    assert len(linked.sids) == 1
    press(bench, "check")
    wait_link(bench, "listening", status="checking", newer_version="99.0.0")
    listening(bench, linked)
    press(bench, "check")


def test_language_change_restarts(bench, linked):
    """R100: the server ends the recognition to have it started again: at once, on the same connection."""
    press(bench, "check")
    listening(bench, linked)
    linked.emit("asr_status", {"state": "error", "error": "restart"})
    wait_until(lambda: asked(linked, "asr_start") == 2, what="started again")
    listening(bench, linked)
    assert len(linked.sids) == 1 and state(bench)["status"] == "checking"


# ---- the sign-in -----------------------------------------------------------------------------------------------
def test_token_expired_during_a_stream(bench, linked, rtmp):
    """R109, R110: an access token that stops being good does not touch the open socket; the next connection is refused
    once, gets a new token and goes on."""
    start_stream(bench)
    listening(bench, linked)
    linked.expire_access_tokens()
    more_audio(linked, 30)
    assert len(linked.sids) == 1 and len(token_requests(linked, "refresh_token")) == 1
    linked.disconnect_namespace()
    wait_until(lambda: len(linked.sids) >= 2 and asked(linked, "asr_start") == 2, what="signed in again")
    listening(bench, linked)
    assert len(token_requests(linked, "refresh_token")) == 2 and state(bench)["linked"]
    stop_stream(bench)


def test_revoked_on_site(bench, linked, rtmp):
    """R110: the access is disconnected on the site during a stream: the module forgets the sign-in and says so."""
    start_stream(bench)
    listening(bench, linked)
    linked.revoke()
    wait_link(bench, "disconnected", linked=False, disconnected=True, status="not_linked", socket=False,
              attached=False, send_open=False)
    assert not os.path.exists(LINK_FILE)
    no_more_audio(linked)
    stop_stream(bench)


def test_no_network_keeps_the_account(bench, link_server, sine):
    """R111: the renewal cannot reach the server: the account stays linked, nothing is tapped before there is a token,
    and listening starts by itself when the network is back."""
    _, refresh = link_server.link()
    write_link(refresh)
    proxy = Proxy(link_server.port)
    try:
        proxy.mode = "refuse"
        start_obs(bench, proxy.port)
        add_devices(bench, sine())
        press(bench, "check")
        wait_link(bench, "no connection", linked=True, status="no_connection", disconnected=False)
        time.sleep(3)
        s = state(bench)
        assert s["linked"] and not s["socket"] and not s["attached"] and os.path.exists(LINK_FILE), s
        proxy.mode = "forward"
        wait_link(bench, "listening", status="checking")
        listening(bench, link_server)
        press(bench, "check")
    finally:
        proxy.close()


def test_certificate_that_does_not_pass(bench, sine, tmp_path):
    """R94: a server whose certificate nobody trusts gets nothing, and the module says what is wrong."""
    _, certificate, key = make_certificates(tmp_path, prefix="untrusted-")
    server = FakeLinkServer(certificate, key).start()
    try:
        _, refresh = server.link()
        write_link(refresh)
        start_obs(bench, server.port)
        add_devices(bench, sine())
        wait_link(bench, "known before the stream", insecure=True, linked=True, status="waiting")
        press(bench, "check")
        wait_link(bench, "insecure", insecure=True, linked=True, status="no_connection")
        time.sleep(2)
        assert not server.requests and not server.sids and not state(bench)["attached"]
        press(bench, "check")
    finally:
        server.stop()


def test_link_disconnect_and_link_again(bench, link_server, sine, rtmp):
    """R72, R108, R114, R116: linking by a code; disconnecting during a stream ends the session, the sign-in
    and its file; linked again, the new session comes after the old one is over."""
    link_server.interval = 1
    start_obs(bench, link_server.port)
    add_devices(bench, sine())
    press(bench, "link")
    code = wait_until(lambda: state(bench)["user_code"], what="the code")
    s = wait_link(bench, "the code shown", linking=True, status="not_linked")
    assert len(code) == 8 and s["link_page"] == f"https://jeetbot.cc/oauth/device?user_code={code}"
    link_server.deny()
    wait_link(bench, "refused by the user", linking=False, link_failed="denied", linked=False)
    press(bench, "link")
    wait_until(lambda: state(bench)["user_code"], what="a new code")
    press(bench, "cancel")
    wait_link(bench, "cancelled", linking=False, user_code="", linked=False)

    press(bench, "link")
    wait_until(lambda: state(bench)["user_code"], what="a code")
    link_server.approve()
    wait_link(bench, "linked", linked=True, linking=False, saved_link=True, channel=CHANNEL["name"])
    assert os.path.exists(LINK_FILE)
    start_stream(bench)
    listening(bench, link_server)

    press(bench, "unlink")
    wait_link(bench, "disconnected", linked=False, status="not_linked", disconnected=False, send_open=False,
              attached=False)
    first = link_server.sids[0]
    wait_until(lambda: first in link_server.gone, what="the old session over")
    wait_until(lambda: any(path == "/o/revoke_token/" for _, path, _ in link_server.requests), what="the revocation")
    assert not os.path.exists(LINK_FILE)
    no_more_audio(link_server)

    press(bench, "link")
    wait_until(lambda: state(bench)["user_code"], what="a code")
    link_server.approve()
    wait_link(bench, "listening to the new one", linked=True, status="listening")
    listening(bench, link_server)
    assert len(link_server.sids) == 2
    stop_stream(bench)

    press(bench, "relink")
    wait_until(lambda: state(bench)["user_code"], what="a code although the old account was only just let go")
    link_server.approve()
    wait_link(bench, "linked once more", linked=True, status="waiting")


# ---- closing ---------------------------------------------------------------------------------------------------
def test_exit_while_listening(bench, linked):
    """R80: OBS closes during a check: the server is told goodbye, and nothing of the module is left behind."""
    press(bench, "check")
    listening(bench, linked)
    assert bench.stop_obs() == 0
    assert leak_count(log()) == bench.baseline_leaks()
    assert asked(linked, "asr_stop") == 1
    wait_until(lambda: linked.sids[0] in linked.gone, what="the connection closed")
    bench.restart_obs()


@pytest.mark.local
def test_exit_with_a_dead_network(bench, link_server, sine):
    """R80: nor does closing wait for a network that has died: not for the socket, not for a call of the account. OBS
    takes its own time to close, so each quit is measured against one with a healthy network."""
    _, refresh = link_server.link()
    write_link(refresh)
    proxy = Proxy(link_server.port)

    def quit_time():
        started = time.monotonic()
        assert bench.stop_obs() == 0
        return time.monotonic() - started
    try:
        start_obs(bench, proxy.port)
        add_devices(bench, sine())
        press(bench, "check")
        listening(bench, link_server)
        healthy = quit_time()
        start_obs(bench, proxy.port)
        press(bench, "check")
        listening(bench, link_server)
        proxy.mode = "blackhole"
        dead = quit_time()
        start_obs(bench, proxy.port)  # now the renewal at the start hangs
        time.sleep(1)
        renewing = quit_time()
        print(f"quit: healthy {healthy:.2f} s, dead network {dead:.2f} s, renewing {renewing:.2f} s")
        assert dead - healthy < 2 and renewing - healthy < 2, (healthy, dead, renewing)
    finally:
        proxy.close()
        bench.ensure_obs()


# ---- two copies of OBS -----------------------------------------------------------------------------------------
class SecondObs:
    """A second copy of OBS beside the first, on a copy of its settings, so with the same account."""

    def __init__(self, port):
        home = "/tmp/obs2"
        shutil.rmtree(home, ignore_errors=True)
        shutil.copytree(CONFIG, f"{home}/.config/obs-studio", symlinks=True)
        env = dict(os.environ, HOME=home, JBL_BENCH_SERVER=f"localhost:{port}", BENCH_CRASH_FILE="/tmp/obs.crash-2")
        preload = os.environ.get("BENCH_OBS_LD_PRELOAD")
        if preload:
            env["LD_PRELOAD"] = preload
        with open("/tmp/obs.log-2", "w") as out:
            self.process = subprocess.Popen(
                ["obs", "--disable-shutdown-check", "--disable-missing-files-check", "--multi", "--minimize-to-tray",
                 "--websocket_port", "4456", "--websocket_password", PASSWORD], env=env, stdout=out,
                stderr=subprocess.STDOUT)

        def connect():
            try:
                client = obsws.ReqClient(host="127.0.0.1", port=4456, password=PASSWORD, timeout=5)
                client.get_scene_list()
                return client
            except Exception:  # noqa: BLE001 - obs-websocket is not up yet, whatever the reason
                return None
        self.ws = wait_until(connect, ceiling=90, interval=1, what="the second obs-websocket")

    def stop(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGINT)
            try:
                self.process.wait(30)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(10)


def test_two_copies_of_obs(bench, linked, rtmp):
    """R104, R112: two copies of OBS with one account go live: the first is listened to, the second is told that another
    one is, and takes over when the first stops. Both stay linked."""
    start_stream(bench)
    listening(bench, linked)
    first = linked.sids[0]
    other = SecondObs(linked.port)
    try:
        # what OBS had written of the collection when it was copied may lack the sources
        inputs = {i["inputName"] for i in other.ws.get_input_list().inputs}
        if "picture" not in inputs:
            add_picture(other)
        if "mic" not in inputs:
            add_mic(other, "jbbmic.monitor")
        wait_link(other, "the second linked", linked=True, status="waiting", name="mic")
        other.ws.set_stream_service_settings("rtmp_custom", {"server": "rtmp://127.0.0.1:1936/live", "key": "second"})
        other.ws.start_stream()
        wait_link(other, "busy elsewhere", status="refused", refusal="busy")
        assert state(bench)["status"] == "listening" and state(bench)["linked"]
        more_audio(linked, sid=first)
        assert len({event[3]["run_id"] for event in linked.events if event[2] == "authenticate"}) == 2

        stop_stream(bench)
        wait_until(lambda: first in linked.gone, what="the first one over")
        wait_until(lambda: state(other)["status"] == "listening", ceiling=60, what="the second one listened to")
        more_audio(linked)
        assert state(bench)["linked"] and state(other)["linked"]
        other.ws.stop_stream()
        wait_until(lambda: not other.ws.get_stream_status().output_active, ceiling=60, what="the second stream over")
    finally:
        other.stop()


# ---- what arrives is what was recorded -------------------------------------------------------------------------
RATE = 16000
WINDOW = RATE // 100  # 10 ms


@pytest.fixture
def noise():
    """A microphone that hears noise, which has no period to mistake one moment for another. -> its device id"""
    import numpy as np
    n = 48000 * 120
    spectrum = np.fft.rfft(np.random.default_rng(1).standard_normal(n))
    frequencies = np.fft.rfftfreq(n, 1 / 48000)
    spectrum[(frequencies < 150) | (frequencies > 3000)] = 0  # well below what either resampler may cut
    samples = np.fft.irfft(spectrum, n)
    samples *= 0.15 / math.sqrt(float(np.mean(samples ** 2)))
    path = "/tmp/noise.wav"
    with wave.open(path, "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(48000)
        f.writeframes((np.clip(samples, -1, 1) * 32767).astype(np.int16).tobytes())
    sink = subprocess.run(["pactl", "load-module", "module-null-sink", "sink_name=jbbnoise", "rate=48000"],
                          check=True, capture_output=True, text=True, timeout=10).stdout.strip()
    player = subprocess.Popen(["paplay", "--device=jbbnoise", path])
    yield "jbbnoise.monitor"
    player.kill()
    player.wait()
    subprocess.run(["pactl", "unload-module", sink], capture_output=True, timeout=10)


def test_received_equals_recorded(bench, link_server, noise, rtmp):
    """R73, R74, R78: over mutes, another scene and a fader, the server gets what the recording of the program has: the
    same sound at the same moments and zeroes where it has none, to within one frame at each switch."""
    import numpy as np
    _, refresh = link_server.link()
    write_link(refresh)
    start_obs(bench, link_server.port)
    add_picture(bench)
    add_mic(bench, noise)
    bench.ws.create_scene("away")
    bench.ws.set_current_scene_transition("Cut")  # a fade would be a slow mute
    wait_link(bench, "waiting", status="waiting", name="mic")
    start_stream(bench)
    listening(bench, link_server)
    bench.ws.start_record()
    steps = [lambda: bench.ws.set_input_mute("mic", True), lambda: bench.ws.set_input_mute("mic", False),
             lambda: bench.ws.set_current_program_scene("away"), lambda: bench.ws.set_current_program_scene("bench"),
             lambda: bench.ws.set_input_volume("mic", vol_mul=0.0),
             lambda: bench.ws.set_input_volume("mic", vol_mul=1.0)]
    for step in steps:
        time.sleep(3)
        step()
    time.sleep(3)
    path = bench.stop_record()
    time.sleep(1)
    stop_stream(bench)
    wait_until(lambda: asked(link_server, "asr_stop"), what="asr_stop")
    assert not link_server.dropped and len(link_server.sids) == 1

    received = np.frombuffer(b"".join(link_server.audio()), dtype=np.int16).astype(np.float64) / 32768
    recorded = np.array(decode_rec_16k(path))
    os.remove(path)

    # where the recording's second second is in what was received
    piece = recorded[RATE:3 * RATE]
    size = len(received) + len(piece)
    found = np.fft.irfft(np.fft.rfft(received, size) * np.conj(np.fft.rfft(piece, size)), size)
    offset = int(np.argmax(found[:len(received) - len(piece)])) - RATE
    assert offset >= 0, offset
    # the recording's first half second is left out (its sound starts a moment after it does), and so is its last
    length = min(len(recorded), len(received) - offset) - RATE
    recorded, received = recorded[RATE // 2:][:length], received[offset + RATE // 2:][:length]

    windows = length // WINDOW

    def rms(samples):
        return np.sqrt(np.mean(samples[:windows * WINDOW].reshape(windows, WINDOW) ** 2, axis=1))
    on_recorded, on_received = rms(recorded) > 0.05, rms(received) > 0.05
    edges = [i for i in range(1, windows) if on_recorded[i] != on_recorded[i - 1]]
    near = np.zeros(windows, dtype=bool)
    for i in edges:  # one frame of 100 ms either way, and the 10 ms window the switch falls in
        near[max(i - 11, 0):i + 11] = True
    # OBS, without the plugin too, often cuts 10-60 ms out of the sound right after a scene switch: a switch is where a
    # stretch longer than that begins
    switches = [i for i, end in zip(edges, edges[1:] + [windows]) if end - i > 20]
    assert len(switches) == 6, edges
    wrong = np.flatnonzero((on_recorded != on_received) & ~near)
    assert not len(wrong), f"windows of 10 ms that differ: {wrong[:20]}, switches {switches}"
    silent = ~on_recorded & ~near
    assert silent.any() and float(rms(received)[silent].max()) < 0.001, "sound where the recording has none"

    # and it is the same sound, stretch by stretch
    bounds = [0] + switches + [windows]
    for start, end in zip(bounds, bounds[1:]):
        if not on_recorded[start + (end - start) // 2]:
            continue
        a, b = (start + 15) * WINDOW, (end - 15) * WINDOW
        part = recorded[a:b]
        best = max(float(np.dot(part, received[a + d:b + d]) /
                         math.sqrt(float(np.dot(part, part) * np.dot(received[a + d:b + d], received[a + d:b + d]))))
                   for d in range(-48, 49) if a + d >= 0 and b + d <= length)
        assert best > 0.95, f"stretch at {a / RATE:.1f} s: correlation {best:.3f}"


def decode_rec_16k(path):
    """Track 1 of a recording, mixed to mono at the rate of the server."""
    out = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:a:0", "-ac", "1", "-ar", str(RATE), "-f",
                          "f32le", "-"], capture_output=True, check=True).stdout
    samples = array.array("f")
    samples.frombytes(out)
    return list(samples)
