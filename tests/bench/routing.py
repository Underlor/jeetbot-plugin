"""What the routing-check and "Enable" tests share: the mixer setup around a test, the buttons, and the log lines the
plugin writes for each check and each routing step (they are what the tests read)."""
import contextlib
import re
import time

from lib import obsbench
from lib.mixer import Mixer, modules
from lib.obsbench import log, log_count, log_lines, wait_until

RESULT_RE = re.compile(r"\[jeetbot\] check: (\w+) marker=(\S+)/(\S+) result=(\w+)")
INPUT_RE = re.compile(r'\[jeetbot\] check input "([^"]*)" \((\S+)\) dev=(\S*) -> (\w+) gain=(\S+) lag_ms=(\S+) snr=(\S+)')
EARS_RE = re.compile(r'\[jeetbot\] check ears "([^"]*)" -> (\w+) gain=(\S+)')


@contextlib.contextmanager
def mixer_setup(bench, kind="plain"):
    """The mixer for the length of the test. At its end monitoring goes back to the default sink and the inputs on
    mixer devices are removed before the modules go, and no module is left behind."""
    before = modules()
    m = Mixer(kind)
    m.inputs = []
    m.setup()
    # OBS 30/31 re-add their own Desktop Audio on the default device (muted in the seed); the check tests muted inputs
    # too, so it would join every check of these tests
    if any(i["inputName"] == "Desktop Audio" for i in bench.ws.get_input_list().inputs):
        bench.ws.remove_input("Desktop Audio")
    try:
        yield m
    finally:
        if obsbench.obs_running() and bench.ws is not None:
            for name in m.inputs:
                with contextlib.suppress(Exception):
                    bench.ws.remove_input(name)
            with contextlib.suppress(Exception):
                bench.set_monitoring_device("Default", "default")
        m.teardown()
        after = modules()
        assert after == before, f"modules left behind: {sorted(set(after) - set(before))}, gone: " \
                                f"{sorted(set(before) - set(after))}"


def add_capture(bench, m, name, kind, device):
    """An unmuted input of `kind` (pulse_output_capture or pulse_input_capture) on `device`."""
    bench.ws.create_input("bench", name, kind, {"device_id": device}, True)
    bench.ws.set_input_mute(name, False)
    bench.ws.set_input_audio_monitor_type(name, "OBS_MONITORING_TYPE_NONE")
    if m is not None:
        m.inputs.append(name)


def monitor_on(bench, name, device_id):
    """Moves monitoring and lets PulseAudio settle: a monitor stream opened on a sink within a second or two of the
    move starts up to a second late on this bench, which would put a check's marker past the delays it looks at."""
    assert bench.set_monitoring_device(name, device_id) == {"ok": True}
    wait_until(lambda: bench.state()["device"]["id"] == device_id, what=f"monitoring on {device_id}")
    time.sleep(2)


def results():
    """Every `check:` result line of this OBS start -> [(reason, marker dB, seconds, result)]."""
    return [m.groups() for m in map(RESULT_RE.search, log().splitlines()) if m]


def wait_results(n, ceiling=40):
    """Waits for the n-th result line -> the last one."""
    wait_until(lambda: len(results()) >= n, ceiling=ceiling, what=f"check result {n}")
    return results()[-1]


def inputs():
    """{input name: (class, gain dB)} of every input line of this start; a later line replaces an earlier one."""
    out = {}
    for m in map(INPUT_RE.search, log().splitlines()):
        if m:
            out[m.group(1)] = (m.group(4), float(m.group(5)))
    return out


def ears():
    return {m.group(1): (m.group(2), float(m.group(3))) for m in map(EARS_RE.search, log().splitlines()) if m}


def check(bench):
    """Presses "Check" -> the answer ({"ok": True}, or the refusal)."""
    return bench.bench_req("monitor_check")


def run_check(bench):
    """Presses "Check" and waits for its result line -> (reason, marker dB, seconds, result)."""
    n = len(results())
    assert check(bench) == {"ok": True}
    return wait_results(n + 1)


def run_check_settled(bench):
    """Two checks, the result of the second. On this bench the first check after OBS starts or monitoring moves plays
    through a PulseAudio stream that starts up to a second late, and a stream that starts that late plays the marker
    a few dB low; the classification holds, the logged gain does not. A test that reads the gain reads the second."""
    run_check(bench)
    return run_check(bench)


def probe_twins():
    return log_count("probe twin created")


def route_ends():
    return [ln.split("route: end -> ", 1)[1].strip() for ln in log_lines(r"\] route: end -> ")]


def route(bench, ceiling=60):
    """Presses "Enable" and waits for the move to end -> how it ended (routed, no_candidate, no_pass, ...)."""
    n = len(route_ends())
    assert bench.bench_req("monitor_route") == {"ok": True}
    wait_until(lambda: len(route_ends()) > n, ceiling=ceiling, what="the end of Enable")
    return route_ends()[-1]
