"""The account of the «JeetBot» module against the fake server: linking by a code, renewing, disconnecting, and the file
that keeps the sign-in. It runs the module's account code in account_probe (no OBS), over real TLS and a real file. These
tests do not depend on the OBS version and run in one series only."""
import base64
import json
import os
import stat
import time

import pytest

from lib.link_probe import AccountProbe, Proxy
from lib.obsbench import wait_until

pytestmark = pytest.mark.skipif(os.environ.get("BENCH_OBS_SERIES", "31") != "31",
                                reason="no OBS involved: run once, in the series CI builds in")


@pytest.fixture(autouse=True)
def obs():
    """These tests start no OBS (this replaces the fixture of conftest.py)."""
    yield


class Stand:
    """The fake server, the file and the probes on it; the probes are ended after the test."""

    def __init__(self, server, folder):
        self.server = server
        self.server.interval = 1
        self.file = folder / "config" / "link.json"
        self._cleanup = []

    def probe(self, *ports, path=None):
        probe = AccountProbe(path or self.file, *(ports or [self.server.port]))
        self._cleanup.append(probe.kill)
        return probe

    def proxy(self):
        proxy = Proxy(self.server.port)
        self._cleanup.append(proxy.close)
        return proxy

    def link(self, probe):
        """Links through the code, as the user does."""
        probe.send("link")
        probe.expect("^code ")
        self.server.approve()
        probe.expect("^linked ")

    def saved(self):
        return json.loads(self.file.read_text())

    def saved_token(self):
        return base64.b64decode(self.saved()["refresh"]).decode()

    def asked(self, path, **fields):
        return [sent for _, at, sent in list(self.server.requests)
                if at == path and all(sent.get(name) == value for name, value in fields.items())]

    def close(self):
        for end in reversed(self._cleanup):
            end()


@pytest.fixture
def stand(link_server, tmp_path):
    s = Stand(link_server, tmp_path)
    yield s
    s.close()


def token(probe):
    """The access token the account gives the socket, asked until it has one."""
    probe.send("token")
    found = probe.expect("^token=(.*)")[1]
    if not found:
        probe.expect("^log the sign-in was renewed")
        probe.send("token")
        found = probe.expect("^token=(.+)")[1]
    return found


def renew(probe):
    """The server did not take the token: the account gets another one."""
    probe.send("refused")
    probe.expect("^token=$")
    probe.expect("^log the sign-in was renewed")


def works(stand, access):
    return stand.server._me(f"Bearer {access}")[0] == 200


def test_link_flow(stand):
    """R72: the code and the page are given, the approval links, only its owner can read the file, and the next start
    renews the sign-in once."""
    probe = stand.probe()
    probe.send("link")
    code = probe.expect(r"^code .* user_code=(\w{8}) page=(\S+) interval=(\d+) expires=(\d+)")
    assert code[2] == f"https://jeetbot.cc/oauth/device?user_code={code[1]}"
    assert (code[3], code[4]) == ("1000", "1800000")
    assert stand.asked("/o/device-authorization/", scope="profile:read microphone:stream")
    stand.server.approve()
    probe.expect(r"^linked .* channel=42 saved=1 name=streamer$")
    access = token(probe)
    assert works(stand, access)

    assert stat.S_IMODE(stand.file.stat().st_mode) == 0o600
    saved = stand.saved()
    assert (saved["v"], saved["channel"]) == (1, {"id": 42, "name": "streamer"})
    assert stand.saved_token() and access not in stand.file.read_text()
    probe.quit()
    assert not any(access in line for line in probe.lines if line.startswith("log "))
    assert not any(stand.saved_token() in line for line in probe.lines)

    asked = len(stand.server.requests)
    again = stand.probe()
    again.expect(r"^linked .* channel=42 saved=1 name=streamer$")
    again.expect("^log the sign-in was renewed")
    time.sleep(1.5)
    assert len(stand.server.requests) == asked + 1
    assert works(stand, token(again))


def test_refused_and_expired_codes(stand):
    """R108: a refusal and an expiry each end the linking, and a code that is over is asked about no more."""
    probe = stand.probe()
    for decide, why in ((stand.server.deny, "denied"), (stand.server.expire_code, "expired")):
        probe.send("link")
        probe.expect("^code ")
        decide()
        probe.expect(f"^link-failed why={why} ")
    stand.server.code_lifetime = 3
    probe.send("link")
    probe.expect("^code ")
    probe.expect("^link-failed why=expired ")
    asked = len(stand.server.requests)
    time.sleep(2.5)
    assert len(stand.server.requests) == asked
    assert not stand.file.exists()


def test_two_processes_one_config(stand):
    """R109, R112: two copies of OBS with one file renew in turn and both stay linked; the file does not change."""
    first = stand.probe()
    stand.link(first)
    written = stand.file.read_text()
    second = stand.probe()
    second.expect("^linked ")
    ones, others = token(first), token(second)
    assert ones != others and not works(stand, ones) and works(stand, others)
    for probe in (first, second, first):
        renew(probe)
        assert works(stand, token(probe))
    assert stand.file.read_text() == written
    assert first.count("^disconnected ") == second.count("^disconnected ") == 0


def test_revoked_on_site(stand):
    """R110: once the access is disconnected on the site the renewal is refused: the file goes."""
    probe = stand.probe()
    stand.link(probe)
    token(probe)
    stand.server.revoke()
    probe.send("refused")
    probe.expect("^disconnected ")
    assert not stand.file.exists() and not list(stand.file.parent.glob("link.json.[bt]*"))


def test_disconnect(stand):
    """R114: disconnecting revokes the refresh token on the server and deletes the file."""
    probe = stand.probe()
    stand.link(probe)
    refresh = stand.saved_token()
    probe.send("unlink")
    probe.expect("^unlinked ")
    wait_until(lambda: stand.asked("/o/revoke_token/", token=refresh), what="the revocation")
    probe.quit()
    assert not list(stand.file.parent.iterdir())


def test_unlink_without_network(stand):
    """R114: the file is deleted also when the server does not answer."""
    proxy = stand.proxy()
    probe = stand.probe(proxy.port)
    stand.link(probe)
    proxy.mode = "refuse"
    proxy.cut()
    probe.send("unlink")
    probe.expect("^unlinked ")
    probe.expect("^log the server was not told to revoke")
    assert not list(stand.file.parent.iterdir())


@pytest.mark.parametrize("content", ['{"v":1,"refresh":', '{"v":1,"refresh":"not base64!"}', '{"v":7,"refresh":"eA=="}'])
def test_a_file_that_cannot_be_read_is_set_aside(stand, content):
    """R115: a broken or foreign file counts as not linked and is renamed."""
    stand.file.parent.mkdir()
    stand.file.write_text(content)
    probe = stand.probe()
    # it can be linked anew
    stand.link(probe)
    assert probe.count("^linked ") == 1
    assert stand.file.with_name("link.json.bad").read_text() == content
    assert stand.saved_token()


def test_a_file_held_by_another_program_is_left_alone(stand):
    """R115: a file that cannot be opened just now is not a broken one: it stays, and the next start reads it."""
    probe = stand.probe()
    stand.link(probe)
    probe.quit()
    content = stand.file.read_bytes()
    backup = stand.file.with_name("link.json.bak")
    backup.write_bytes(content)
    stand.file.chmod(0)  # as an antivirus that holds it for a moment
    held = stand.probe()
    held.expect("not readable now")
    held.quit()
    stand.file.chmod(0o600)
    assert stand.file.read_bytes() == content and backup.read_bytes() == content
    assert not stand.file.with_name("link.json.bad").exists()
    stand.probe().expect("^linked ")


def test_a_file_that_cannot_be_written(stand, tmp_path):
    """R115: the link works and says that it was not saved."""
    (tmp_path / "taken").write_text("a file where the folder should be")
    probe = stand.probe(path=tmp_path / "taken" / "link.json")
    probe.send("link")
    probe.expect("^code ")
    stand.server.approve()
    probe.expect("^linked .* channel=42 saved=0 ")
    assert works(stand, token(probe))


def leaves_at_once(probe):
    took = probe.quit()
    assert took < 2, f"the exit took {took:.1f} s"


@pytest.mark.local
def test_exit_during_refresh(stand):
    """R80: OBS closing does not wait for a renewal that gets no answer, and the sign-in is kept."""
    probe = stand.probe()
    stand.link(probe)
    probe.quit()
    written = stand.file.read_text()
    proxy = stand.proxy()
    proxy.mode = "blackhole"
    probe = stand.probe(proxy.port)
    probe.expect("^linked ")
    wait_until(lambda: proxy.accepted, what="the renewal to connect")
    time.sleep(0.5)
    leaves_at_once(probe)
    assert stand.file.read_text() == written


@pytest.mark.local
def test_exit_while_linking(stand):
    """R80: nor for a request for a code that gets no answer, nor between two questions about a code."""
    proxy = stand.proxy()
    proxy.mode = "blackhole"
    probe = stand.probe(proxy.port)
    probe.send("link")
    wait_until(lambda: proxy.accepted, what="the request to connect")
    time.sleep(0.5)
    leaves_at_once(probe)
    stand.server.interval = 30
    probe = stand.probe()
    probe.send("link")
    probe.expect("^code ")
    leaves_at_once(probe)
    assert not stand.file.exists()
