"""The routing check (R56-R59, R69): a short soft marker played to the monitoring device through a private twin, and
which inputs hear it. The mixer of these tests is PulseAudio modules (lib/mixer.py): OBS monitoring on the sink
`virt`, a loopback of it into the "stream bus" `streammix`, whose remap `streammic` a pulse_input_capture takes as an
ordinary microphone.

Nothing in the plugin starts a check by itself: every check here is the "Check" button through the test interface,
and the tests read the plugin's log lines for each check (one per input, one result line)."""
import json
import os
import random
import re
import time

import pytest

from lib import obsbench
from lib.mixer import mixer_setup, pactl, sink_input_of
from lib.obsbench import REF_DB, leak_count, log, log_count, log_lines, record_marker_energy, wait_until
from routing import (add_capture, check, inputs, monitor_on, probe_twins, results, route, run_check, run_check_settled,
                     wait_results)

SERIES = os.environ.get("BENCH_OBS_SERIES")


def stored_results():
    """The routing-check results the plugin keeps in its config file -> a list, [] when there is no file at all. OBS
    saves the file by renaming the old one to .bak and only then the new one, written as .tmp, into place: no file but
    a .tmp is a save in between, and the read waits for the new file."""

    def read():
        path = obsbench.PLUGIN_CONFIG
        try:
            with open(path) as f:
                return (json.load(f).get("results", []),)
        except FileNotFoundError:
            return None if os.path.exists(f"{path}.tmp") or os.path.exists(path) else ([],)
        except json.JSONDecodeError:
            return None

    return wait_until(read, ceiling=5, what="a readable plugin config")[0]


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


def test_check_gated_input_hears(bench):
    """R58: Mic/Aux on the mixer's stream bus behind a noise gate. The gate stays closed for the quiet test sound and
    opens for anything loud, so what passes the filters says nothing: the input is measured before them, through a
    private copy of it, and hears the monitoring device. The same input on a device nothing feeds is clean; never left
    untested because it has a filter."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.ws.create_source_filter("streammic", "gate", "noise_gate_filter", {})
        assert run_check_settled(bench)[3] == "leak"
        assert inputs()["streammic"][0] == "hears"
        assert log_lines(r'check: "streammic" has audio filters: measured after them and, through a copy, before them')
        assert log_lines(r'check input "streammic": after its filters silent gain=\S+, before them hears')
        assert log_count("probe twin released") == log_count("probe twin created")

        monitor_on(bench, "Monitor2", "mon2")
        assert run_check(bench)[3] == "clean"
        assert inputs()["streammic"][0] in ("clean", "silent")
        assert not log_lines(r"-> untested")


def test_check_gated_input_over_a_room_floor(bench):
    """R56, R58: Mic/Aux behind a noise gate in a room with a steady floor of -42 dBFS on its device, which keeps the
    gate closed. After its filters the input is silent; its copy without them hears the floor, so the test sound is
    raised by that floor as well. With nothing routed the input is clean, not too loud to tell; a route 20 dB down,
    under the floor, is found."""
    with mixer_setup(bench) as m:
        m.play_noise("streammix", -42.0, seconds=60)
        pactl("set-sink-input-volume", str(sink_input_of(m.modules["stream"])), "-20dB")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.ws.create_source_filter("streammic", "gate", "noise_gate_filter", {})
        monitor_on(bench, "Monitor2", "mon2")
        _, marker_db, _, result = run_check(bench)
        assert (result, inputs()["streammic"][0]) == ("clean", "clean")
        assert log_lines(r'check input "streammic": after its filters silent gain=\S+, before them clean')
        assert float(marker_db) == pytest.approx(-35, abs=2)  # the floor plus 7 dB

        monitor_on(bench, "Virt", "virt")
        assert run_check_settled(bench)[3] == "leak"
        assert inputs()["streammic"][0] == "hears"
        assert log_lines(r'check input "streammic": after its filters silent gain=\S+, before them hears')


def test_check_moved_monitoring_mid_test(bench):
    """R56, R58: the monitoring device changes between the pre-roll and the marker: the sound went to another device
    than the one the check is for, so the check ends aborted and keeps no result."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        assert bench.pause("check_marker", 10000) == {"ok": True}
        try:
            assert check(bench) == {"ok": True}
            wait_until(lambda: log_lines(r"bench pause check_marker begin"), what="the hold before the marker")
            assert bench.set_monitoring_device("Monitor2", "mon2") == {"ok": True}
        finally:
            bench.pause("check_marker", 0)
        assert wait_results(1)[3] == "aborted"
        assert log_lines(r"check: monitoring moved from virt \(\) to mon2 \(\) during the test")
        assert inputs() == {}
        assert stored_results() == []


def test_check_output_before_marker_plays_nothing(bench):
    """R57: a recording that starts after the pre-roll, before the first chunk of the marker: not even the fade-out of
    a stopped marker goes out, and the recording has nothing of the test sound."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "desk", "pulse_output_capture", "virt.monitor")  # the stream records the device
        assert bench.pause("check_marker", 10000) == {"ok": True}
        try:
            assert check(bench) == {"ok": True}
            wait_until(lambda: log_lines(r"bench pause check_marker begin"), what="the hold before the marker")
            bench.ws.start_record()
            wait_until(lambda: bench.ws.get_record_status().output_active, what="recording")
        finally:
            bench.pause("check_marker", 0)
        _, _, seconds, result = wait_results(1)
        assert result == "aborted" and float(seconds) == 0.0
        time.sleep(1)
        path = bench.stop_record()
        ms, peak = record_marker_energy(path)
        os.remove(path)
        assert ms == 0, f"{ms} ms of sound in the recording, peak {peak:.1f} dBFS"


def test_check_drops_results_of_removed_inputs(bench):
    """R56, R58: a check drops the stored results of inputs its collection no longer has."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "gone", "pulse_output_capture", "mon.monitor")
        add_capture(bench, m, "kept", "pulse_output_capture", "mon.monitor")
        uuids = {i["inputName"]: i["inputUuid"] for i in bench.ws.get_input_list().inputs}
        run_check(bench)

        def stored():  # the router writes the file after the check has reported
            return {r["uuid"]: r["collection"] for r in stored_results()}

        def dropped():
            s = stored()
            return uuids["gone"] not in s and uuids["kept"] in s

        wait_until(lambda: {uuids["gone"], uuids["kept"]} <= set(stored()), what="both results stored")
        assert stored()[uuids["kept"]] == "bench"
        bench.ws.remove_input("gone")
        m.inputs.remove("gone")
        run_check(bench)
        wait_until(dropped, what="the removed input's result dropped and the other one kept")


def test_check_gain_filter_lifts_a_bleed(bench):
    """R58: a route 40 dB down is a negligible bleed before the filters, but a gain filter of +20 dB lifts it to
    -20 dB in what the stream gets: the input itself hears the device, its copy does not, and the worse answer
    counts."""
    with mixer_setup(bench, "bleed") as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.ws.create_source_filter("streammic", "gain", "gain_filter", {"db": 20.0})
        assert run_check_settled(bench)[3] == "leak"
        cls, gain = inputs()["streammic"]
        assert cls == "hears" and gain == pytest.approx(-20, abs=3), (cls, gain)
        assert log_lines(r'check input "streammic": after its filters hears gain=\S+, before them clean gain=-(3\d|4\d)')


def test_check_filtered_input_without_sound_is_silent(bench):
    """R58: a filtered input whose device sends nothing at all - an idle loopback on Windows, here a device that does
    not exist - sends nothing through its copy either: silent like any input without sound, a result and a clean
    check, never untested."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "idle", "pulse_output_capture", "nosuch.monitor")
        bench.ws.create_source_filter("idle", "gain", "gain_filter", {"db": 0.0})
        assert run_check(bench)[3] == "clean"
        assert inputs()["idle"][0] == "silent"
        assert not log_lines(r"-> untested")
        wait_until(lambda: bench.state()["routing"] == "clean", what="the clean line")


def test_check_copy_unheard_says_why_untested(bench):
    """R58, R59: a gated microphone whose copy sends nothing (a test interface switch stands for a device that does
    not open a second time) while the gate stays closed for the test sound: untested, the check counts nothing, and
    the line names the input and says that its filters stood in the way. Once the copy works, the input has a result
    and the reason goes."""
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.ws.create_source_filter("streammic", "gate", "noise_gate_filter", {})
        assert bench.pause("check_copy_unheard", 1) == {"ok": True}
        try:
            run_check(bench)
        finally:
            bench.pause("check_copy_unheard", 0)
        assert log_lines(r'check input "streammic" \(pulse_input_capture\) dev=streammic -> untested: its copy without '
                         r"filters sent no sound")
        wait_until(lambda: bench.state()["routing"] == "unchecked", what="the line that asks for a check")
        assert bench.state()["untested_input"] == "streammic" and bench.state()["untested_filter"]
        assert run_check(bench)[3] == "leak"
        wait_until(lambda: bench.state()["untested_input"] == "", what="no reason once it has a result")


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
    with mixer_setup(bench, "noise") as m:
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
        ms, peak = record_marker_energy(path)
        os.remove(path)
        assert ms <= 150, f"{ms} ms of the marker in the recording"
        assert peak <= -30.0 + 0.5, f"peak {peak:.1f} dBFS"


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
    """The listeners' teardown: an input removed while the marker plays - through RemoveInput, or by removing its
    only scene item, which destroys it without a remove signal - drops out of the result; 20 rounds, nothing crashes
    and every probe twin is released."""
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
    """A scene collection switch while the marker plays stops the check before the sources go; OBS exits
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
    """OBS quit while the marker plays: the check stops, everything is released, OBS exits cleanly."""
    add_capture(bench, None, "cap", "pulse_output_capture", "mon.monitor")
    _start_and_wait_marker(bench)
    assert bench.stop_obs() == 0
    text = log()
    assert "check: button stopped: exit" in text
    assert text.count("probe twin created") == text.count("probe twin released") == 1
    assert "Not all sources were cleared" not in text
    bench.restart_obs()
