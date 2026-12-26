"""The socket of the «JeetBot» module against the fake server, over good and bad networks. It runs the module's network
code in link_probe (no OBS): the probe's "microphone" numbers every 100 ms of sound, so the server can tell what arrived.
These tests do not depend on the OBS version and run in one series only."""
import array
import json
import os
import socket
import time

import pytest

from certificates import make_certificates
from fake_link_server import CONTRACT, NO_ANSWER, FakeLinkServer
from lib.link_probe import BAD_NET, Probe, Proxy
from lib.obsbench import wait_until

pytestmark = pytest.mark.skipif(os.environ.get("BENCH_OBS_SERIES", "31") != "31",
                                reason="no OBS involved: run once, in the series CI builds in")

STEP = 32767 / 4096  # the sample value of chunk n in the probe is (n % 1000 + 1) * STEP


@pytest.fixture(autouse=True)
def obs():
    """These tests start no OBS (this replaces the fixture of conftest.py)."""
    yield


@pytest.fixture(scope="module")
def certificates(tmp_path_factory):
    return make_certificates(tmp_path_factory.mktemp("tls"))


class Stand:
    """A fake server, what is put in front of it and the probes; all torn down after the test."""

    def __init__(self, certificates):
        self.authority, self.certificate, self.key = certificates
        self._cleanup = []

    def server(self, certificate=None, key=None, tls=True, **options):
        certificate, key = (certificate or self.certificate, key or self.key) if tls else (None, None)
        server = FakeLinkServer(certificate, key, **options).start()
        server.link("test-token")  # what the probe signs in with
        self._cleanup.append(server.stop)
        return server

    def proxy(self, server, **options):
        proxy = Proxy(server.port, **options)
        self._cleanup.append(proxy.close)
        return proxy

    def probe(self, *ports_or_urls, env=None):
        urls = [u if isinstance(u, str) else f"wss://localhost:{u}" for u in ports_or_urls]
        probe = Probe(urls, self.authority, env)
        self._cleanup.append(probe.kill)
        return probe

    def close(self):
        for end in reversed(self._cleanup):
            end()


@pytest.fixture
def stand(certificates):
    s = Stand(certificates)
    yield s
    s.close()


def listening(probe, mic=True):
    probe.expect("^listening ")
    if mic:
        probe.send("mic on")


def numbers(frames):
    """The chunk number of every frame: the middle sample is inside one chunk whatever the filter does at its edges."""
    out = []
    for frame in frames:
        assert len(frame) == 3200, f"a frame of {len(frame)} bytes"
        samples = array.array("h", frame)
        middle = sorted(samples[400:1200])[400]
        out.append(round(middle / STEP) - 1)
    return out


def in_order_without_gaps(found, allowed_missing=0):
    assert found == sorted(set(found)), f"repeated or out of order: {found}"
    missing = sorted(set(range(found[0], found[-1] + 1)) - set(found))
    assert len(missing) <= allowed_missing, f"missing chunks {missing}"


def more_audio(server, count, sid=None):
    have = len(server.audio(sid))
    wait_until(lambda: len(server.audio(sid)) >= have + count, what=f"{count} more audio frames")


def shape(value):
    """The names and the types of a message, whatever its values are."""
    if isinstance(value, dict):
        return {name: shape(inner) for name, inner in value.items()}
    return type(value).__name__


def stays_silent(server, seconds=1.5):
    have = len(server.received())
    time.sleep(seconds)
    assert len(server.received()) == have, "audio still arrives"


def test_signs_in_and_streams(stand):
    """R80: what the server gets from start to end: sign-in, asr_start, numbered audio in order, asr_stop on exit."""
    server = stand.server()
    probe = stand.probe(server.port)
    assert "libcurl/8.12.1" in probe.expect("^library (.*)")[1]
    probe.expect(r"^token refused=0$")
    found = probe.expect(r"^signed-in .* channel=(\d+) latest= text=(\w+)")
    assert (found[1], found[2]) == ("42", "streamer")
    listening(probe)
    more_audio(server, 20)
    probe.quit()
    assert server.names() == ["authenticate", "asr_start", "asr_stop"]
    assert server.events[0][3] == {"auth_token": "test-token", "run_id": "7b0f5c1e-3a52-4a43-9d0e-1c6f2f2f8a11",
                                   "client": {"protocol": 1, "entry": "obs-link/0.0.0"}}
    assert server.events[1][3] == {"sample_rate": 16000}
    in_order_without_gaps(numbers(server.audio()))
    assert not server.dropped and not server.stray
    assert probe.count("^lost ") == 0
    sent = {name: data for _, _, name, data in server.events}
    for name, data in sent.items():
        assert shape(data) == shape(CONTRACT["client_events"][name]), name
    assert len(server.audio()[0]) == CONTRACT["client_events"]["asr_audio"]["example_bytes"]


def test_reads_the_servers_words(stand):
    """The recognised words arrive as the server sends them; what the client has no use for, an event of a newer server
    included, costs nothing."""
    server = stand.server()
    probe = stand.probe(server.port)
    listening(probe)
    events = CONTRACT["server_events"]
    server.emit("asr_segment_failed", events["asr_segment_failed"])
    server.emit("asr_partial", events["asr_partial"])
    server.emit("asr_segment", events["asr_segment"])
    probe.expect("^partial .*text=%s$" % events["asr_partial"]["text"])
    probe.expect("^segment .*text=%s$" % events["asr_segment"]["text"])
    more_audio(server, 5)
    assert probe.count("^lost |^refused ") == 0


def test_stays_up_through_pings(stand):
    """R91: the server's engine.io and WebSocket pings are answered, so a live connection is never taken for dead."""
    server = stand.server(ping_interval=1, ping_timeout=1, ws_ping_interval=0.3)
    probe = stand.probe(server.port)
    listening(probe)
    more_audio(server, 60)
    assert probe.count("^lost ") == 0 and len(server.sids) == 1 and not server.gone


@pytest.mark.local
def test_stays_up_for_minutes_with_the_servers_pings(stand):
    """R91: a minute and a half with the pings at the server's own intervals, the WebSocket ones included."""
    server = stand.server()
    probe = stand.probe(server.port)
    listening(probe)
    time.sleep(90)
    assert probe.count("^lost ") == 0 and len(server.sids) == 1 and not server.gone
    more_audio(server, 10)


def test_forced_disconnect_keeps_audio(stand):
    """R90: after a dropped connection the client is back and sends what was recorded meanwhile, no faster than the server
    takes it."""
    server = stand.server()
    proxy = stand.proxy(server)
    probe = stand.probe(proxy.port)
    listening(probe)
    more_audio(server, 10)
    proxy.mode = "refuse"
    proxy.cut()
    probe.expect("^lost ")
    # the first attempt, about 1 s later, is refused; the second, about 3 s after the loss, gets through
    time.sleep(2)
    proxy.mode = "forward"
    probe.expect("^listening ")
    more_audio(server, 60)
    # at most what was on its way when the connection was cut is lost
    in_order_without_gaps(numbers(server.received()), allowed_missing=3)
    assert not server.dropped, "the server's rate guard dropped part of the backlog"


def test_only_the_last_five_seconds_are_kept(stand):
    """R90: a longer outage costs the oldest audio, not the newest."""
    server = stand.server()
    proxy = stand.proxy(server)
    probe = stand.probe(proxy.port)
    listening(probe)
    more_audio(server, 10)
    proxy.mode = "refuse"
    proxy.cut()
    probe.expect("^lost ")
    last_before = numbers(server.received())[-1]
    time.sleep(8)
    proxy.mode = "forward"
    probe.expect("^listening ", ceiling=40)
    more_audio(server, 55)
    after = [n for n in numbers(server.received()) if n > last_before + 3]
    assert after[0] >= last_before + 20, f"nothing was thrown away after 8 s without a connection: {after[0]}"
    in_order_without_gaps(after)


def test_namespace_disconnect_is_a_loss(stand):
    """R92: the server closes the namespace and leaves the socket open: the client connects anew."""
    server = stand.server()
    probe = stand.probe(server.port)
    listening(probe)
    more_audio(server, 5)
    server.disconnect_namespace()
    probe.expect("^lost .*text=the server closed the namespace")
    probe.expect("^listening ")
    wait_until(lambda: len(server.sids) == 2, what="a second connection")
    more_audio(server, 5, server.sids[1])


def test_silent_network(stand):
    """R91: packets stop arriving and nothing is closed: the missing pings give the connection away."""
    server = stand.server(ping_interval=1, ping_timeout=2)
    proxy = stand.proxy(server)
    probe = stand.probe(proxy.port)
    listening(probe)
    more_audio(server, 5)
    proxy.mode = "blackhole"
    probe.expect("^lost .*text=nothing from the server")
    proxy.mode = "forward"
    probe.expect("^listening ", ceiling=60)


@pytest.mark.parametrize("scheme", ["wss", "ws"])
def test_messages_leave_in_pieces(stand, scheme):
    """R90: a server that reads more slowly than audio is made: the socket fills, messages leave in pieces while pings
    keep coming, and every frame still arrives whole and in order. Without TLS the kernel takes a frame in parts; with it
    a frame goes whole or not at all."""
    server = stand.server(tls=scheme == "wss", ping_interval=1, ping_timeout=20, ws_ping_interval=0.1)
    proxy = stand.proxy(server, receive_buffer=4096)
    probe = stand.probe(f"{scheme}://localhost:{proxy.port}", env={"LD_PRELOAD": BAD_NET, "PROBE_SNDBUF": "4096"})
    listening(probe)
    more_audio(server, 5)
    proxy.mode = "trickle"
    time.sleep(4)
    proxy.mode = "forward"
    more_audio(server, 40)
    assert probe.count("^lost ") == 0, "\n".join(probe.lines)
    in_order_without_gaps(numbers(server.received()))


def test_a_full_socket_does_not_trap_the_client(stand, tmp_path):
    """R80: the socket takes not one byte more and a ping arrives meanwhile: the client does not get caught answering it,
    and OBS can still close."""
    flag = tmp_path / "full"
    server = stand.server(ws_ping_interval=0.3)
    probe = stand.probe(server.port, env={"LD_PRELOAD": BAD_NET, "PROBE_FULL": str(flag)})
    listening(probe, mic=False)
    probe.send("ui off")  # nothing of ours is on its way
    time.sleep(4)
    flag.touch()
    time.sleep(2)
    probe.quit()


def test_a_ping_in_the_middle_of_a_message_waits(stand, tmp_path):
    """R90: a ping has arrived and the socket reports room while a message is still partly on its way: the answer waits
    until the message is out, and the connection and the audio survive."""
    flag = tmp_path / "jammed"
    server = stand.server(ws_ping_interval=0.3)
    probe = stand.probe(server.port, env={"LD_PRELOAD": BAD_NET, "PROBE_JAMMED": str(flag)})
    listening(probe)
    more_audio(server, 5)
    flag.touch()
    time.sleep(1.5)
    flag.unlink()
    more_audio(server, 20)
    assert probe.count("^lost ") == 0, "\n".join(probe.lines)
    in_order_without_gaps(numbers(server.received()))


def test_blocked_send_is_a_loss(stand):
    """R91: the server takes nothing more although its pings still arrive: after ten seconds the client starts anew."""
    server = stand.server()
    proxy = stand.proxy(server, receive_buffer=4096)
    probe = stand.probe(proxy.port, env={"LD_PRELOAD": BAD_NET, "PROBE_SNDBUF": "4096"})
    listening(probe)
    more_audio(server, 5)
    proxy.mode = "stall"
    probe.expect("^lost .*text=a send was blocked for too long", ceiling=30)
    proxy.mode = "forward"
    probe.expect("^listening ")


def test_second_host(stand):
    """R93: three connections in a row that get no answer move the client to the other name."""
    server = stand.server()
    with socket.socket() as closed:
        closed.bind(("127.0.0.1", 0))
        probe = stand.probe(closed.getsockname()[1], server.port)
        for _ in range(3):
            probe.expect("^connect-failed host=0 open=1 ")
        probe.expect("^connected host=1 ")
        listening(probe)
        more_audio(server, 5)


def test_an_http_refusal_keeps_the_host(stand):
    """R93: a server that answers, even with a refusal, is reachable: the client stays with it."""
    server = stand.server()
    probe = stand.probe(f"wss://localhost:{server.port}/nothing-here", server.port)
    for _ in range(4):
        probe.expect("^connect-failed host=0 open=3 ")
    assert not server.sids


@pytest.mark.parametrize("flaw", ["unknown authority", "another name"])
def test_wrong_certificate_is_refused(stand, tmp_path, flaw):
    """R94: a certificate that does not pass the check ends the attempt before a byte of ours is sent."""
    if flaw == "unknown authority":
        _, certificate, key = make_certificates(tmp_path, prefix="other-")
        server = stand.server(certificate, key)
    else:
        stand.authority, certificate, key = make_certificates(tmp_path, names="DNS:other.test")
        server = stand.server(certificate, key)
    probe = stand.probe(server.port)
    probe.expect("^connect-failed host=0 open=2 ")
    probe.expect("^connect-failed host=0 open=2 ")
    assert probe.count("^connected |^token ") == 0 and not server.sids and not server.events


def test_restart_starts_again_at_once(stand):
    """R100: the server ends the recognition with `restart`: asr_start follows on the same connection."""
    server = stand.server()
    probe = stand.probe(server.port)
    listening(probe)
    more_audio(server, 5)
    server.emit("asr_status", {"state": "error", "error": "restart"})
    probe.expect("^refused .*error=9 ")
    probe.expect("^listening ")
    assert server.names() == ["authenticate", "asr_start", "asr_start"]
    assert probe.count("^lost |^connecting ") == 1
    more_audio(server, 5)


@pytest.mark.parametrize("answer", [{"ok": False, "error": "asr_unavailable"}, NO_ANSWER], ids=["refused", "silent"])
def test_unavailable_recognition_is_retried(stand, answer):
    """R95: `asr_unavailable`, or no answer to asr_start in 15 s, closes the connection and the backoff opens another."""
    server = stand.server()
    server.script("asr_start", answer)
    probe = stand.probe(server.port)
    probe.expect("^refused .*error=%d " % (4 if answer is NO_ANSWER else 5), ceiling=30)
    probe.expect("^lost .*retry=[1-9]")
    listening(probe)
    assert len(server.sids) == 2


def test_refused_token_is_refreshed_once_at_once(stand):
    """R110: `token_invalid` asks for a refreshed token and signs in again without waiting; a second refusal in a row
    waits."""
    server = stand.server()
    refusal = {"ok": False, "error": "token_invalid"}
    server.script("authenticate", refusal, refusal)
    probe = stand.probe(server.port)
    probe.expect("^token refused=0$")
    probe.expect("^lost .*retry=0 ")
    probe.expect("^token refused=1$")
    probe.expect("^lost .*retry=[1-9]")
    probe.expect("^token refused=1$")
    listening(probe)


def test_a_new_token_is_waited_for_a_second(stand):
    """R110: the new token is not there yet when it is asked for: one second, however long the pause of a lost
    connection has grown; when it is still not there, that pause."""
    server = stand.server()
    server.script("authenticate", *[{"ok": False, "error": "unavailable"}] * 3, {"ok": False, "error": "token_invalid"})
    probe = stand.probe(server.port, env={"LATE_TOKEN": "2"})
    probe.expect("^token refused=1$")
    assert int(probe.expect(r"^lost .*retry=(\d+)").group(1)) == 1000
    probe.expect("^token refused=1$")
    assert int(probe.expect(r"^lost .*retry=(\d+)").group(1)) >= 6000
    listening(probe)


def test_without_a_subscription_nothing_is_retried(stand):
    """R96: `subscription_required` leaves the client waiting for its owner: no new connection on its own."""
    server = stand.server()
    server.script("asr_start", {"ok": False, "error": "subscription_required"})
    probe = stand.probe(server.port)
    probe.expect("^refused .*error=11 ")
    time.sleep(3)
    assert probe.count("^connecting ") == 1 and len(server.sids) == 1


def test_a_closed_gate_sends_nothing(stand):
    """R74: once the gate is closed nothing leaves; also when nobody keeps it open any more, three seconds later."""
    server = stand.server()
    probe = stand.probe(server.port)
    listening(probe)
    more_audio(server, 10)
    probe.send("close-gate")
    time.sleep(0.5)  # the one message that was already on its way
    stays_silent(server)
    probe.send("ui on")
    more_audio(server, 10)
    probe.send("ui off")
    time.sleep(3.5)
    stays_silent(server)


def test_silence_for_a_device_that_gives_nothing(stand):
    """R88: nothing comes from the microphone: zeroes go out at real time and the session lives on."""
    server = stand.server()
    probe = stand.probe(server.port)
    listening(probe)
    more_audio(server, 10)
    probe.send("mic off")
    time.sleep(1)
    more_audio(server, 20)
    assert set(server.audio()[-1]) == {0}


def silent_port():
    """A port that takes the TCP connection and never says a word of TLS."""
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(16)
    return listener


def test_exit_does_not_wait_for_a_name_look_up(stand):
    """R80: OBS closes while the client looks up the server's name: it does not wait for that (here it would take a
    minute)."""
    probe = stand.probe("wss://server.slow.test:1", env={"LD_PRELOAD": BAD_NET})
    probe.expect("^connecting ")
    time.sleep(1)
    probe.quit()
    assert probe.count("^connect-failed ") == 0


@pytest.mark.local
@pytest.mark.parametrize("state", ["name look-up", "TLS handshake", "listening", "silent network", "blocked send"])
def test_exit_takes_under_two_seconds(stand, state):
    """R80: stop() and the end of the process take less than two seconds whatever the network does."""
    server = stand.server()
    proxy = stand.proxy(server, receive_buffer=4096)
    with silent_port() as listener:
        if state == "name look-up":
            probe = stand.probe("wss://server.slow.test:1", env={"LD_PRELOAD": BAD_NET})
        elif state == "TLS handshake":
            probe = stand.probe(listener.getsockname()[1])
        else:
            probe = stand.probe(proxy.port, env={"LD_PRELOAD": BAD_NET, "PROBE_SNDBUF": "4096"})
        if state in ("listening", "silent network", "blocked send"):
            listening(probe)
            more_audio(server, 10)
            proxy.mode = {"listening": "forward", "silent network": "blackhole", "blocked send": "stall"}[state]
        time.sleep(2)
        took = probe.quit()
    print(f"{state}: exit took {took:.2f} s, {probe.expect('^stopped ms=(.*)')[1]} ms in stop()")
    assert took < 2.0
