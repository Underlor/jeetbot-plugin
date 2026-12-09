"""The routing line of the dock (R14, R56, R57, R60, R61) and the leak set it reads: monitor_get_state carries the line
as the dock shows it ("routing", "blocked_by", "can_route", ...). Nothing here starts a check except the "Check"
button; every hint and every line comes from what the plugin saw, never from a sound it played by itself."""
import os

from lib.mixer import mixer_setup
from lib.obsbench import log_lines, record_marker_energy, wait_until
from routing import add_capture, monitor_on, probe_twins, results, route, run_check


def routing(bench):
    return bench.state()["routing"]


def wait_routing(bench, line, ceiling=30):
    """The tick is 2 s, and the baseline of what counts as a change is taken 3 s after loading."""
    return wait_until(lambda: routing(bench) == line, ceiling=ceiling, what=f"the routing line {line}")


def test_feedback_input_hidden(bench):
    """R14, R31, R58: an input the check measured as hearing the monitoring device - Mic/Aux on the mixer's stream
    device, which no id shows - leaves the list, and an OWN source pauses while it is live; the line offers "Enable"
    (the headset is another device to try)."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.add_media("media")
        assert bench.set_own("media", -10) == {"ok": True}
        bench.wait_state("media", "own")
        wait_until(lambda: bench.row("streammic") is not None, what="streammic listed before the check")
        assert not bench.state()["conflict"]["active"]

        run_check(bench)
        wait_until(lambda: bench.row("streammic") is None, what="streammic hidden")
        bench.wait_state("media", "own_blocked")
        state = bench.state()
        assert state["conflict"] == {"active": True, "source": "streammic"}
        assert state["routing"] == "leak_fix" and state["can_route"] is True
        assert log_lines(r'conflict: capture "streammic" id=streammic monitor=virt match=no heard=1 live=1')

        bench.ws.set_input_mute("streammic", True)  # R32: a muted member is not live
        bench.wait_state("media", "own")


def test_ear_click_plays_nothing(bench):
    """R56: an ear switched on while an input is unchecked plays no test sound: the line says the sound is not
    checked yet and offers "Check"; the id rule decides meanwhile."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.add_media("media")
        bench.wait_state("media", "off")
        wait_routing(bench, "unchecked")
        assert bench.set_own("media", -10) == {"ok": True}
        bench.wait_state("media", "own")
        assert routing(bench) == "unchecked"
        assert results() == [] and probe_twins() == 0


def test_capture_set_change_shows_hint(bench):
    """R60: after a check, an input added (and later its device changed) shows the hint and nothing else: no check
    runs and no test sound reaches a recording made meanwhile. A check takes the hint away."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Monitor2", "mon2")
        add_capture(bench, m, "other", "pulse_output_capture", "mon.monitor")
        wait_routing(bench, "unchecked")
        run_check(bench)
        wait_routing(bench, "clean")

        bench.ws.start_record()
        wait_until(lambda: bench.ws.get_record_status().output_active, what="recording")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        state = wait_until(lambda: (s := bench.state())["routing"] == "blocked" and s, what="blocked while recording")
        assert state["blocked_by"] == "recording"
        path = bench.stop_record()
        ms, _ = record_marker_energy(path)
        os.remove(path)
        assert ms == 0, f"{ms} ms of sound in the recording"
        wait_routing(bench, "hint")
        assert len(results()) == 1 and probe_twins() == 1

        run_check(bench)
        wait_routing(bench, "clean")
        bench.ws.set_input_settings("streammic", {"device_id": "hw.monitor"}, True)
        wait_routing(bench, "hint")
        assert len(results()) == 2


def test_change_during_recording_hint_after_stop(bench):
    """R57, R60: monitoring moved while a recording runs: no hint and no check while it runs (the line only says
    what to stop), the hint once it stops, and still no check."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        run_check(bench)
        wait_routing(bench, "leak_fix")
        bench.ws.set_input_mute("streammic", True)
        wait_routing(bench, "clean")

        bench.ws.start_record()
        wait_until(lambda: bench.ws.get_record_status().output_active, what="recording")
        monitor_on(bench, "Monitor2", "mon2")
        state = wait_until(lambda: (s := bench.state())["routing"] == "blocked" and s, what="blocked")
        assert state["blocked_by"] == "recording"
        assert bench.bench_req("monitor_check") == {"ok": False, "error": "recording"}
        path = bench.stop_record()
        os.remove(path)
        wait_routing(bench, "hint")
        assert len(results()) == 1 and probe_twins() == 1


def test_recheck_clean_setup(bench):
    """R56, R57: a checked, clean setup says it works; "Check again" in the dock's "⋯" menu brings back "Check" with its
    warning and plays nothing by itself, also not once a recording stops; "Check" stays refused while it runs."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Monitor2", "mon2")
        add_capture(bench, m, "other", "pulse_output_capture", "mon.monitor")
        wait_routing(bench, "unchecked")
        run_check(bench)
        wait_routing(bench, "clean")
        n, twins = len(results()), probe_twins()

        assert bench.bench_req("monitor_recheck", {"on": True}) == {"ok": True}
        wait_routing(bench, "recheck")
        assert bench.bench_req("monitor_recheck", {"on": False}) == {"ok": True}
        wait_routing(bench, "clean")
        assert bench.bench_req("monitor_recheck", {"on": True}) == {"ok": True}
        wait_routing(bench, "recheck")

        bench.ws.start_record()
        wait_until(lambda: bench.ws.get_record_status().output_active, what="recording")
        state = wait_until(lambda: (s := bench.state())["blocked_by"] == "recording" and s, what="blocked_by")
        assert state["routing"] == "recheck"
        assert bench.bench_req("monitor_check") == {"ok": False, "error": "recording"}
        path = bench.stop_record()
        ms, _ = record_marker_energy(path)
        os.remove(path)
        assert ms == 0, f"{ms} ms of sound in the recording"
        wait_until(lambda: bench.state()["blocked_by"] == "", what="no output")
        assert routing(bench) == "recheck"
        assert len(results()) == n and probe_twins() == twins

        run_check(bench)
        wait_routing(bench, "clean")


def test_recheck_routed_setup(bench):
    """R56, R64: after "Enable", "Check again" works too: the line offers "Check" and "Undo" stays in the menu; off
    again, the moved setup's line comes back. Nothing plays until "Check"."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        run_check(bench)
        wait_routing(bench, "leak_fix")
        assert route(bench) == "routed"
        wait_routing(bench, "routed")
        assert bench.state()["routed"] is True
        n, twins = len(results()), probe_twins()

        assert bench.bench_req("monitor_recheck", {"on": True}) == {"ok": True}
        wait_routing(bench, "recheck")
        state = bench.state()
        assert state["routed"] is True and state["route_device"] != ""
        assert bench.bench_req("monitor_recheck", {"on": False}) == {"ok": True}
        wait_routing(bench, "routed")
        assert len(results()) == n and probe_twins() == twins


def test_routed_setup_asks_for_a_check(bench):
    """R60, R62: a moved setup says what any other says when an input comes that no check covers: the line asks for a
    check; "Undo" stays, and the device monitoring was moved to is still named."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        assert route(bench) == "routed"
        wait_routing(bench, "routed")
        add_capture(bench, m, "other", "pulse_output_capture", "mon.monitor")
        wait_routing(bench, "hint")
        state = bench.state()
        assert state["routed"] is True and state["route_device"] == "Headset", state
