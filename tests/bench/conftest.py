import os

import pytest

from fake_link_server import FakeLinkServer
from lib import obsbench
from lib.mixer import mixer_setup
from lib.obsbench import Bench, leak_count, log

SHOTS = "/tmp/shots"
TLS = "/opt/bench/tls"  # certificates of the test authority the image trusts (Dockerfile)


@pytest.fixture(scope="session")
def bench():
    """The bench of this container. The leak count of a run without our modules is taken first."""
    b = Bench()
    b.close_link_dock()
    b.baseline_leaks()
    os.makedirs(SHOTS, exist_ok=True)
    yield b
    if obsbench.obs_running():
        b.stop_obs()


@pytest.fixture(autouse=True)
def obs(bench):
    """OBS on the pristine seeded collection for each test. After the test OBS is quit with SIGINT and the log is
    checked: the asserts every test shares."""
    problem = obsbench.pulse_problem()
    assert problem is None, f"before the test: {problem}"
    bench.reset_config()
    bench.ensure_obs()
    yield bench
    problem = obsbench.pulse_problem()
    assert problem is None, f"during or at the end of this test: {problem}"
    exit_code = bench.stop_obs() if obsbench.obs_running() else None
    check_log(bench, exit_code)


def check_log(bench, exit_code):
    text = log()
    assert "Not all sources were cleared" not in text
    created = text.count("twin created")
    released = text.count("twin released")
    assert created == released, f"twin created {created} times, released {released} times"
    for ln in text.splitlines():
        if "(Jeetbot)" in ln and ("milliseconds of audio buffering" in ln or "Max audio buffering reached" in ln):
            raise AssertionError(f"audio buffering caused by a twin: {ln}")
        assert not ln.startswith(("error: [jeetbot]", "error: [jeetbot-link]")), ln
    if not bench.killed:
        assert exit_code == 0, f"OBS exit code {exit_code} after SIGINT\n{obsbench.crash_report()}".rstrip()
        assert leak_count(text) == bench.baseline_leaks(), "memory leaks differ from the run without the plugin"


@pytest.fixture
def link_server():
    """The fake «JeetBot» server (fake_link_server.py) with a certificate OBS in this image trusts."""
    server = FakeLinkServer(f"{TLS}/server.pem", f"{TLS}/server.key").start()
    yield server
    server.stop()


@pytest.fixture
def slow_tick(bench):
    """The reconcile tick stretched to 10 minutes: whatever happens in the test was done by a trigger, not by the tick."""
    bench.set_tick(600_000)
    yield
    bench.set_tick(2000)


@pytest.fixture
def mixer(bench, request):
    """The emulated mixer of lib/mixer.py for one test; the variant comes from indirect parametrisation, "plain"
    otherwise. -> the Mixer."""
    with mixer_setup(bench, getattr(request, "param", "plain")) as m:
        yield m
