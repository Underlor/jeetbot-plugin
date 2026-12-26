"""The fake «JeetBot» server itself (fake_link_server.py): the tests of the account and of the session lean on it. No
OBS; run in one series, like test_link_socket.py."""
import asyncio
import hashlib
import json
import os
import ssl
import urllib.error
import urllib.request
from urllib.parse import urlencode

import pytest
from websockets.asyncio.client import connect

from fake_link_server import CONTRACT, CONTRACT_FILE, DEVICE_GRANT, NAMESPACE
from lib.link_probe import Probe
from lib.obsbench import wait_until

pytestmark = pytest.mark.skipif(os.environ.get("BENCH_OBS_SERIES", "31") != "31",
                                reason="no OBS involved: run once, in the series CI builds in")

# obs_link.json is a copy of the server's own file. A new sum means the server's messages changed: copy the file again,
# look at what changed in it and at what the module makes of it, then write the new sum here.
CONTRACT_SHA256 = "695b9097ae43fb5ce91fd73c882b3b97b1b2b654b4c8b0d7bb3abe6bc086be95"
RUN, OTHER_RUN = "7b0f5c1e-3a52-4a43-9d0e-1c6f2f2f8a11", "d3c4a1f0-7b1e-4c55-8a90-0d5f3b8e2c42"


@pytest.fixture(autouse=True)
def obs():
    """These tests start no OBS (this replaces the fixture of conftest.py)."""
    yield


def test_the_contract_is_the_servers():
    assert hashlib.sha256(CONTRACT_FILE.read_bytes()).hexdigest() == CONTRACT_SHA256


def test_the_module_trusts_the_image_authority(link_server):
    """R94: the module checks certificates against the system's store, where the image has the test authority."""
    link_server.link("test-token")
    probe = Probe([f"wss://localhost:{link_server.port}"], None)
    try:
        probe.expect("^listening ")
    finally:
        probe.kill()


def http(server, path, bearer=None, **fields):
    """A POST of the fields, or a GET without any. -> (status, answer)"""
    headers = {"Authorization": f"Bearer {bearer}"} if bearer else {}
    request = urllib.request.Request(f"https://localhost:{server.port}{path}", headers=headers,
                                     data=urlencode(fields).encode() if fields else None)
    try:
        with urllib.request.urlopen(request, timeout=10) as answer:
            return answer.status, json.loads(answer.read() or "null")
    except urllib.error.HTTPError as refusal:
        return refusal.code, json.loads(refusal.read())


def refresh(server, refresh_token):
    return http(server, "/o/token/", grant_type="refresh_token", client_id="client", refresh_token=refresh_token)


def new_code(server):
    status, code = http(server, "/o/device-authorization/", client_id="client", scope="profile:read microphone:stream")
    assert status == 200, code
    return code


def poll(server, code):
    return http(server, "/o/token/", grant_type=DEVICE_GRANT, client_id="client", device_code=code["device_code"])


def test_linking_by_a_code(link_server):
    """A code waits until the user decides, gives tokens once, and says so when it is denied or has expired."""
    server = link_server
    code = new_code(server)
    assert code["verification_uri_complete"].endswith(f"?user_code={code['user_code']}")
    assert (code["interval"], code["expires_in"]) == (5, 1800)
    assert poll(server, code) == (400, {"error": "authorization_pending"})
    server.approve()
    status, tokens = poll(server, code)
    assert status == 200 and tokens["token_type"] == "Bearer" and tokens["expires_in"] == 3600
    assert poll(server, code) == (400, {"error": "expired_token"})
    status, profile = http(server, "/api/oauth/me/", bearer=tokens["access_token"])
    assert status == 200 and profile["channels"][0]["id"] == CONTRACT["acks"]["authenticate"]["ok"]["channel"]["id"]
    for decide, error in ((server.deny, "access_denied"), (server.expire_code, "expired_token")):
        code = new_code(server)
        decide()
        assert poll(server, code) == (400, {"error": error})


def test_the_refresh_token_stays(link_server):
    """Every refresh gives a new access token for the same refresh token, and the one before stops working."""
    server = link_server
    access, refresh_token = server.link()
    status, first = refresh(server, refresh_token)
    assert status == 200 and first["refresh_token"] == refresh_token
    status, second = refresh(server, refresh_token)
    assert status == 200 and second["refresh_token"] == refresh_token
    assert len({access, first["access_token"], second["access_token"]}) == 3
    assert http(server, "/api/oauth/me/", bearer=first["access_token"])[0] == 401
    assert http(server, "/api/oauth/me/", bearer=second["access_token"])[0] == 200
    server.expire_access_tokens()
    assert http(server, "/api/oauth/me/", bearer=second["access_token"])[0] == 401
    assert refresh(server, refresh_token)[0] == 200


def test_revoking(link_server):
    """Revoking the refresh token ends the link; revoking an access token leaves it."""
    server = link_server
    access, refresh_token = server.link()
    assert http(server, "/o/revoke_token/", client_id="client", token=access) == (200, None)
    assert http(server, "/api/oauth/me/", bearer=access)[0] == 401
    status, tokens = refresh(server, refresh_token)
    assert status == 200
    assert http(server, "/o/revoke_token/", client_id="client", token=refresh_token) == (200, None)
    assert refresh(server, refresh_token) == (400, {"error": "invalid_grant"})
    assert http(server, "/api/oauth/me/", bearer=tokens["access_token"])[0] == 401
    assert [path for _, path, _ in server.requests].count("/o/revoke_token/") == 2


class Wire:
    """A client of the namespace written at the level of the wire, to say what the module never says. It is the asyncio
    client on a loop of its own: the threaded one of websockets 15 now and then loses what it writes over TLS."""

    def __init__(self, server):
        self._loop = asyncio.new_event_loop()
        url = f"wss://localhost:{server.port}/socket.io/?EIO=4&transport=websocket"
        self._socket = self._do(connect(url, ssl=ssl.create_default_context()))
        assert self._recv().startswith("0{")
        self._send(f"40{NAMESPACE},")
        assert self._recv().startswith(f"40{NAMESPACE},")
        self.statuses = []
        self._ack = 0

    def _do(self, awaitable):
        return self._loop.run_until_complete(asyncio.wait_for(awaitable, 10))

    def _send(self, message):
        self._do(self._socket.send(message))

    def _recv(self):
        return self._do(self._socket.recv())

    def close(self):
        self._do(self._socket.close())
        self._loop.close()

    def _read(self):
        message = self._recv()
        if message.startswith(f"42{NAMESPACE},"):
            name, data = json.loads(message[message.index("["):])
            if name == "asr_status":
                self.statuses.append(data)
        return message

    def call(self, name, data):
        """The server's answer to an event."""
        self._ack += 1
        self._send(f"42{NAMESPACE},{self._ack}{json.dumps([name, data])}")
        while not (message := self._read()).startswith(f"43{NAMESPACE},{self._ack}["):
            pass
        return json.loads(message[message.index("["):])[0]

    def status(self):
        """The next status the server sends, or has sent."""
        while not self.statuses:
            self._read()
        return self.statuses.pop(0)

    def audio(self, data):
        self._send(f'451-{NAMESPACE},["asr_audio",{{"_placeholder":true,"num":0}}]')
        self._send(data)


def authenticate(wire, token, run_id=RUN, **change):
    sent = dict(CONTRACT["client_events"]["authenticate"], auth_token=token, run_id=run_id, **change)
    return wire.call("authenticate", sent)


def start(wire):
    return wire.call("asr_start", CONTRACT["client_events"]["asr_start"])


def error(code):
    return {"ok": False, "error": code}


@pytest.fixture
def wires(link_server):
    made = []

    def make():
        made.append(Wire(link_server))
        return made[-1]

    yield make
    for wire in made:
        wire.close()


def test_the_namespace_answers_by_the_contract(link_server, wires):
    """What is wrong with a sign-in or a start is answered with the code the contract has for it."""
    server, acks = link_server, CONTRACT["acks"]
    token, _ = server.link()
    wire = wires()
    assert start(wire) == error("invalid")
    assert authenticate(wire, "") == error("token_invalid")
    assert authenticate(wire, "nobody's") == error("token_invalid")
    assert authenticate(wire, token, run_id="x") == error("invalid")
    assert authenticate(wire, token, client={"protocol": 0, "entry": "obs-link/0.1"}) == error("update_required")
    assert authenticate(wire, token) == acks["authenticate"]["ok_no_latest_version"]
    assert wire.call("asr_start", {"sample_rate": 8000}) == error("invalid")
    assert start(wire) == acks["asr_start"]["ok"]
    assert wire.status() == {"state": "listening"}
    assert start(wire) == error("busy")
    assert wire.call("asr_stop", {}) == acks["asr_stop"]["ok"]
    assert wire.status() == {"state": "stopped"}


def test_one_microphone_per_channel(link_server, wires):
    """A second copy of OBS is told the channel is busy; the same copy on a new connection takes over; audio
    outside a recognition is set apart."""
    server = link_server
    token, _ = server.link()
    first, second, again = wires(), wires(), wires()
    for wire, run_id in ((first, RUN), (second, OTHER_RUN), (again, RUN)):
        assert authenticate(wire, token, run_id)["ok"]
    second.audio(bytes(3200))
    assert start(first)["ok"]
    assert start(second) == error("busy")
    first.audio(bytes([1]) * 3200)
    wait_until(server.audio, what="the frame of the first copy")  # the other connection must not overtake it
    assert start(again)["ok"]
    assert [first.status(), first.status()] == [{"state": "listening"}, {"state": "error", "error": "taken_over"}]
    first.audio(bytes([2]) * 3200)
    first.call("asr_stop", {})  # its answer comes after the audio before it has been read
    assert server.audio() == [bytes([1]) * 3200]
    assert sorted(frame for _, _, frame in server.stray) == [bytes(3200), bytes([2]) * 3200]


def test_a_disconnect_on_the_site(link_server, wires):
    """The running recognition ends with token_invalid, and neither token is good any more."""
    server = link_server
    token, refresh_token = server.link()
    wire = wires()
    assert authenticate(wire, token)["ok"] and start(wire)["ok"]
    server.revoke()
    assert [wire.status(), wire.status()] == [{"state": "listening"}, {"state": "error", "error": "token_invalid"}]
    assert start(wire) == error("token_invalid")
    assert authenticate(wire, token) == error("token_invalid")
    assert refresh(server, refresh_token) == (400, {"error": "invalid_grant"})


@pytest.mark.parametrize("name, answer", [
    ("asr_start", {"ok": False, "error": "forbidden"}),
    ("asr_start", {"ok": True}),
    ("authenticate", {"ok": True, "channel": {"id": 42, "name": "streamer"}}),
    ("asr_stop", {"ok": False, "error": "busy"}),
])
def test_only_answers_of_the_contract_can_be_scripted(link_server, name, answer):
    with pytest.raises(ValueError):
        link_server.script(name, answer)


@pytest.mark.parametrize("event, data", [
    ("asr_status", {"state": "error", "error": "busy"}),
    ("asr_partial", {"words": "hello"}),
])
def test_only_events_of_the_contract_can_be_sent(link_server, event, data):
    with pytest.raises(ValueError):
        link_server.emit(event, data)
