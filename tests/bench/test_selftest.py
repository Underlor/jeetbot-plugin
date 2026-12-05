"""The routing check (R56-R59, R69): a short soft marker played to the monitoring device through a private twin, and
which inputs hear it. The mixer of these tests is PulseAudio modules (lib/mixer.py): OBS monitoring on the sink
`virt`, a loopback of it into the "stream bus" `streammix`, whose remap `streammic` a pulse_input_capture takes as an
ordinary microphone.

Nothing in the plugin starts a check by itself: every check here is the "Check" button through the test interface,
and the tests read the plugin's log lines for each check (one per input, one result line)."""
import os
import random
import re
import time

import pytest

from lib import obsbench
from lib.obsbench import REF_DB, SR, decode_rec, leak_count, log, log_count, log_lines, rms_db, wait_until
from routing import (add_capture, check, inputs, mixer_setup, monitor_on, probe_twins, results, route, run_check,
                     run_check_settled, wait_results)

SERIES = os.environ.get("BENCH_OBS_SERIES")


def test_no_sound_without_click(bench):
    """R56: across a session in which everything that used to start a check happens - OBS starting with saved results
    and a mixer present, an ear switched on, a capture added, the monitoring device changed, a recording started and
    stopped - no check runs and nothing is played: no check line, no probe twin."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        run_check(bench)  # the saved results the next start finds
        bench.restart_obs()
        assert probe_twins() == 0

        bench.add_media("media")
        bench.wait_state("media", "off")
        assert bench.set_own("media", -10) == {"ok": True}
        add_capture(bench, m, "desk", "pulse_output_capture", "virt.monitor")
        monitor_on(bench, "Monitor2", "mon2")
        monitor_on(bench, "Virt", "virt")
        bench.ws.start_record()
        time.sleep(2)
        bench.stop_record()
        time.sleep(5)  # longer than any test would take to start, with the 2 s tick running
        assert results() == []
        assert log_lines(r"\] check") == []
        assert probe_twins() == 0


def test_check_clean_setup(bench):
    """R56: nothing hears the monitoring device: every input is clean or silent and the result is clean; the probe
    twin is created and released once."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Monitor2", "mon2")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        add_capture(bench, m, "other", "pulse_output_capture", "mon.monitor")
        reason, _, seconds, result = run_check(bench)
        assert (reason, result) == ("button", "clean")
        assert float(seconds) == pytest.approx(2.0, abs=0.05)
        found = inputs()
        assert found["streammic"][0] in ("clean", "silent") and found["other"][0] in ("clean", "silent"), found
        assert probe_twins() == 1 and log_count("probe twin released") == 1


def test_check_output_capture_hears(bench):
    """R58: an output capture of the monitoring device hears the marker at about the level it was played."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "desk", "pulse_output_capture", "virt.monitor")
        assert run_check_settled(bench)[3] == "leak"
        cls, gain = inputs()["desk"]
        assert cls == "hears" and gain == pytest.approx(0, abs=3), (cls, gain)


def test_check_input_capture_hears(bench):
    """R58: the case ids cannot see - a microphone input set to a mixer's stream device, which the mixer feeds from
    the monitoring device - hears the marker."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        assert run_check_settled(bench)[3] == "leak"
        cls, gain = inputs()["streammic"]
        assert cls == "hears" and gain == pytest.approx(0, abs=3), (cls, gain)


def test_check_negligible_bleed(bench):
    """R58: a route 40 dB down is a negligible bleed: clean, and its gain is in the log."""
    with mixer_setup(bench, "bleed") as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        assert run_check_settled(bench)[3] == "clean"
        cls, gain = inputs()["streammic"]
        assert cls == "clean" and gain == pytest.approx(-40, abs=3), (cls, gain)


def test_check_noisy_input(bench):
    """R59: an input too loud to tell stays untested: noisy, never clean and never a leak."""
    with mixer_setup(bench) as m:
        m.play_noise("noisy", -15.0)
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "loud", "pulse_output_capture", "noisy.monitor")
        reason, marker_db, _, result = run_check(bench)
        assert result == "noisy"
        assert inputs()["loud"][0] == "noisy"
        assert float(marker_db) <= -30.0  # raised by the background, never above the cap


def _enable_replay_buffer():
    """OBS's own saves write RecRB=false (a default libobs keeps as a value), and of two keys the later wins: drop the
    old ones first."""
    with open(obsbench.PROFILE) as f:
        text = re.sub(r"^RecRB(Time|Size)?=.*\n", "", f.read(), flags=re.M)
    with open(obsbench.PROFILE, "w") as f:
        f.write(text.replace("[AdvOut]\n", "[AdvOut]\nRecRB=true\nRecRBTime=5\nRecRBSize=64\n", 1))


def test_check_blocked_by_outputs(bench):
    """R57: while a recording or the replay buffer runs "Check" plays nothing and says which output to stop; after
    the output stops nothing starts by itself."""
    bench.stop_obs()
    _enable_replay_buffer()
    bench.restart_obs()
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")

        bench.ws.start_record()
        wait_until(lambda: bench.ws.get_record_status().output_active, what="recording")
        assert check(bench) == {"ok": False, "error": "recording"}
        assert log_count("check: blocked by recording") == 1
        bench.stop_record()

        bench.add_media("media")  # OBS asks before it starts an output for a scene with nothing to show
        bench.ws.start_replay_buffer()
        wait_until(lambda: bench.ws.get_replay_buffer_status().output_active, what="replay buffer")
        assert check(bench) == {"ok": False, "error": "replay_buffer"}
        assert log_count("check: blocked by replay_buffer") == 1
        bench.ws.stop_replay_buffer()
        wait_until(lambda: not bench.ws.get_replay_buffer_status().output_active, what="replay buffer stopped")

        time.sleep(5)
        assert results() == [] and probe_twins() == 0


def _start_and_wait_marker(bench):
    """Presses "Check" and returns once the marker plays (the pre-roll is 0.5 s)."""
    n = probe_twins()
    assert check(bench) == {"ok": True}
    wait_until(lambda: probe_twins() > n, what="the probe twin")
    time.sleep(0.8)


def test_check_aborts_on_output_start(bench):
    """R57: a recording that starts while the marker plays stops the check (aborted, the log says an output
    started), and nothing runs again by itself after the recording stops."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        _start_and_wait_marker(bench)
        bench.ws.start_record()
        _, _, seconds, result = wait_results(1)
        assert result == "aborted" and float(seconds) < 2.0
        assert log_count("result=aborted (an output started)") == 1
        assert log_count("probe twin released") == 1
        bench.stop_record()
        time.sleep(5)
        assert len(results()) == 1 and probe_twins() == 1


@pytest.mark.local
def test_check_abort_bound(bench):
    """R57: what a recording that starts during the marker gets of it: at most 150 ms, never above -30 dBFS."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "desk", "pulse_output_capture", "virt.monitor")  # the stream records the device
        _start_and_wait_marker(bench)
        bench.ws.start_record()
        wait_results(1)
        time.sleep(1)
        path = bench.stop_record()
        rec = decode_rec(path)
        os.remove(path)
        frame = SR // 100
        levels = [rms_db(rec[i:i + frame]) for i in range(0, len(rec) - frame, frame)]
        loud = [x for x in levels if x > -70]
        assert len(loud) * 10 <= 150, f"{len(loud) * 10} ms of the marker in the recording"
        peak = max((abs(s) for s in rec), default=0)
        assert obsbench.db(peak) <= -30.0 + 0.5, f"peak {obsbench.db(peak):.1f} dBFS"


@pytest.mark.skipif(SERIES == "31", reason="OBS 31.1 has no deduplication")
def test_dedup_slot_untouched(bench):
    """R69: a check with ears probes leaves core's deduplication alone: no probe ever takes the slot, and a
    stock-monitored source with an output capture of the monitoring device is still recorded once."""
    monitor_on(bench, "Monitor2", "mon2")
    add_capture(bench, None, "desk", "pulse_output_capture", "mon2.monitor")
    bench.add_media("media")
    bench.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    assert route(bench) == "no_candidate"  # one check, with a probe on `mon`, and nothing moved
    assert ", 1 ears probes" in log()
    text = log()
    assert "Deduplication logic stopped" not in text
    assert not [ln for ln in text.splitlines() if "Device for 'Audio Output Capture'" in ln and "Jeetbot" in ln]
    _, rec = bench.measure()
    assert rec == pytest.approx(REF_DB, abs=1.0), f"recording {rec:.2f} dB: the source reaches it twice"


def test_check_input_removed_mid_test(bench):
    """RA1 for the listeners: an input removed while the marker plays - through RemoveInput, or by removing its only
    scene item, which destroys it without a remove signal - drops out of the result; 20 rounds, nothing crashes and
    every probe twin is released."""
    rnd = random.Random(3)
    for i in range(20):
        name = f"cap{i}"
        add_capture(bench, None, name, "pulse_output_capture", "mon.monitor")
        n = len(results())
        _start_and_wait_marker(bench)
        time.sleep(rnd.uniform(0, 1.2))
        if i % 2:
            bench.ws.remove_input(name)
        else:
            item = bench.ws.get_scene_item_id("bench", name).scene_item_id
            bench.ws.remove_scene_item("bench", item)
        wait_results(n + 1)
        assert name not in inputs(), f"round {i}: a removed input in the result"
    assert probe_twins() == 20 and log_count("probe twin released") == 20


def _switch_mid_check(bench, plugin):
    add_capture(bench, None, "cap", "pulse_output_capture", "mon.monitor")
    if plugin:
        _start_and_wait_marker(bench)
    bench.ws.create_scene_collection("other")
    wait_until(lambda: bench.ws.get_scene_collection_list().current_scene_collection_name == "other",
               what="collection other")
    if plugin:
        wait_until(lambda: log_count("check: button stopped: collection change") == 1, what="the check stopped")
        assert results()[-1][3] == "aborted" and log_count("probe twin released") == 1
    bench.ws.set_current_scene_collection("bench")
    wait_until(lambda: bench.ws.get_scene_collection_list().current_scene_collection_name == "bench",
               what="back on bench")


def test_check_collection_switch_mid_test(bench):
    """RA1: a scene collection switch while the marker plays stops the check before the sources go; OBS exits
    cleanly afterwards with the leaks of the same switch without the plugin (OBS leaks on a switch by itself)."""
    bench.stop_obs()
    bench.reset_config()
    bench.restart_obs(env={"JBB_NO_PLUGIN": "1"})
    _switch_mid_check(bench, plugin=False)
    assert bench.stop_obs() == 0
    expected = leak_count(log())

    bench.reset_config()
    bench.restart_obs()
    _switch_mid_check(bench, plugin=True)
    assert bench.stop_obs() == 0
    assert leak_count(log()) == expected
    assert "Not all sources were cleared" not in log()
    bench.reset_config()
    bench.restart_obs()


def test_check_exit_mid_test(bench):
    """RA1: OBS quit while the marker plays: the check stops, everything is released, OBS exits cleanly."""
    add_capture(bench, None, "cap", "pulse_output_capture", "mon.monitor")
    _start_and_wait_marker(bench)
    assert bench.stop_obs() == 0
    text = log()
    assert "check: button stopped: exit" in text
    assert text.count("probe twin created") == text.count("probe twin released") == 1
    assert "Not all sources were cleared" not in text
    bench.restart_obs()
