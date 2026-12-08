"""State and level: what the plugin plays for the user and what the stream gets, on a real OBS. Rows are cited as R<n>
(docs/states.md). Every test asserts by level, state or log, never by elapsed time."""
import os
import threading

import pytest

from lib.obsbench import REF_DB, TOL, log, log_count, sink_inputs, wait_until

SERIES = os.environ.get("BENCH_OBS_SERIES")
MEDIA, TWIN = "media", "media (Jeetbot)"


def solo(bench, name=MEDIA, kind="media"):
    """One audible source and the rest silenced; -> its name."""
    bench.add_media(name) if kind == "media" else bench.add_browser(name)
    bench.mute_others(name)
    bench.wait_state(name, "off")
    return name


def stock_on(bench, name=MEDIA):
    bench.ws.set_input_audio_monitor_type(name, "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    bench.wait_state(name, "stock")


def streams():
    return [s["name"] for s in sink_inputs()]


def request(bench, **data):
    return bench.bench_req("monitor_set_source", data)


@pytest.mark.parametrize("kind", ["media", "browser"])
def test_own_level_independent(bench, kind):
    """R2, R4: the level for me is own + reference whatever the fader says, and the recording is reference + fader
    whatever the own level says. A source that gets its sound from the fader (a double, or a level that follows it) shows
    as a monitor level that moves with the fader."""
    name = solo(bench, kind, kind)
    for fader in (0, -20):
        for own in (0, -10, -30):
            where = f"{kind}: fader {fader}, own {own}"
            bench.ws.set_input_volume(name, vol_db=float(fader))
            assert bench.bench_req("monitor_set_source", {"source": name, "state": "own", "db": own})["ok"], where
            bench.wait_state(name, "own")
            bench.wait_monitor(REF_DB + own)
            mon, rec = bench.measure()
            print(f"{where}: monitor {mon:.2f} recording {rec:.2f}")
            assert abs(mon - (REF_DB + own)) <= TOL, f"{where}: monitor {mon:.2f}, expected {REF_DB + own:.2f}"
            assert abs(rec - (REF_DB + fader)) <= TOL, f"{where}: recording {rec:.2f}, expected {REF_DB + fader:.2f}"
            assert bench.row(name)["state"] == "own", where
    assert log_count(f'twin created "{name} (Jeetbot)"') == 1  # one twin for the whole matrix


def test_takeover_from_stock_no_double(bench):
    """R3: dragging the slider on a source in stock monitoring switches OBS's monitoring off and plays the dragged
    level; never both copies. A second copy would show as a monitor level near the stock one."""
    solo(bench)
    bench.ws.set_input_volume(MEDIA, vol_db=-6.0)
    stock_on(bench)
    bench.wait_monitor(REF_DB - 6)
    assert MEDIA in streams()  # the stock stream, named after the source

    assert request(bench, source=MEDIA, state="own", db=-12)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 12)
    wait_until(lambda: MEDIA not in streams(), what="the stock stream gone")
    assert TWIN in streams()
    assert bench.ws.get_input_audio_monitor_type(MEDIA).monitor_type == "OBS_MONITORING_TYPE_NONE"
    mon, rec = bench.measure()
    assert abs(mon - (REF_DB - 12)) <= TOL, f"monitor {mon:.2f}: one copy at the dragged level expected"
    assert abs(rec - (REF_DB - 6)) <= TOL, f"recording {rec:.2f}: the stream is unchanged"


def test_use_stock_roundtrip(bench):
    """R5: "As in stream" (the value menu) lets go of the source first, then switches OBS's monitoring on, and the saved mode becomes
    off: the source stays in stock (no flip back to own on a later pass) and plays once, at the fader level."""
    solo(bench)
    bench.ws.set_input_volume(MEDIA, vol_db=-6.0)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)

    assert request(bench, source=MEDIA, state="stock")["ok"]
    bench.wait_state(MEDIA, "stock")
    wait_until(lambda: log_count(f'twin released "{TWIN}"') == 1, what="the twin released")
    bench.wait_monitor(REF_DB - 6)
    assert bench.resync() == {"ok": True}  # a pass that would re-enter own if the mode had not become off
    bench.wait_state(MEDIA, "stock")
    mon, rec = bench.measure()
    assert abs(mon - (REF_DB - 6)) <= TOL, f"monitor {mon:.2f}: one copy at the fader level expected"
    assert abs(rec - (REF_DB - 6)) <= TOL, f"recording {rec:.2f}"
    assert TWIN not in streams()
    assert bench.row(MEDIA)["state"] == "stock"


def test_core_on_wins_while_own(bench):
    """R6, case 1: OBS's monitoring switched on while the source is in own: the plugin steps aside, the source is stock
    and the level is the fader's, one copy. A double would be 10 dB louder here."""
    solo(bench)
    bench.ws.set_input_volume(MEDIA, vol_db=-20.0)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)

    stock_on(bench)
    wait_until(lambda: log_count(f'twin released "{TWIN}"') == 1, what="the twin released")
    bench.wait_monitor(REF_DB - 20)
    mon, _ = bench.measure()
    assert abs(mon - (REF_DB - 20)) <= TOL, f"monitor {mon:.2f}: one copy at the fader level expected"
    assert TWIN not in streams()


def test_core_on_and_off_inside_one_reconcile_keeps_own(bench, slow_tick):
    """R6, case 2: OBS's monitoring is switched on and off again while a reconcile sleeps between gathering its facts
    and applying them. The yield handler cleared the forward flag and no row changed; the flag must come back through
    the posted reconcile, not by a difference in the row: the state is own again and the monitor is at the own level."""
    solo(bench)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)
    assert bench.pause("reconcile_apply", 300) == {"ok": True}
    begins, ends = log_count("bench pause reconcile_apply begin"), log_count("bench pause reconcile_apply end")
    try:
        other = bench.new_client()
        sender = threading.Thread(target=lambda: bench.bench_req(
            "monitor_set_source", {"source": MEDIA, "db": -12}, client=other))
        sender.start()  # its reconcile sleeps 300 ms in the apply step
        wait_until(lambda: log_count("bench pause reconcile_apply begin") > begins, interval=0.01,
                   what="the reconcile asleep in its apply step")
        bench.ws.set_input_audio_monitor_type(MEDIA, "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
        bench.ws.set_input_audio_monitor_type(MEDIA, "OBS_MONITORING_TYPE_NONE")
        # both requests are answered and that reconcile has not woken yet: they landed inside its window
        assert log_count("bench pause reconcile_apply end") == ends, "the on/off came after the reconcile woke"
        assert log_count("bench pause reconcile_apply begin") == begins + 1
        sender.join()
    finally:
        bench.pause("reconcile_apply", 0)
    bench.wait_state(MEDIA, "own")
    # a cleared flag still lets the chunks already queued play out (and so does the change from -10): the first reading
    # is thrown away and the level must hold over the next three
    bench.monitor_db()
    readings = [bench.monitor_db() for _ in range(3)]
    assert all(abs(x - (REF_DB - 12)) <= TOL for x in readings), f"monitor readings {readings}, expected {REF_DB - 12:.2f}"


@pytest.mark.skipif(SERIES == "33", reason="OBS 33 has no Monitor Only mode")
def test_monitor_only_untouched(bench):
    """R7: a source on OBS's Monitor Only is a read-only stock_only row; the plugin never changes its monitoring, makes
    no twin for it and refuses the own level; the stream stays silent for it as OBS has it."""
    solo(bench)
    bench.ws.set_input_audio_monitor_type(MEDIA, "OBS_MONITORING_TYPE_MONITOR_ONLY")
    bench.wait_state(MEDIA, "stock_only")
    assert request(bench, source=MEDIA, state="own", db=-10) == {"ok": False, "error": "monitor_only"}
    assert bench.resync() == {"ok": True}
    bench.wait_state(MEDIA, "stock_only")
    assert bench.ws.get_input_audio_monitor_type(MEDIA).monitor_type == "OBS_MONITORING_TYPE_MONITOR_ONLY"
    assert log_count("twin created") == 0
    bench.wait_monitor(REF_DB)
    _, rec = bench.measure()
    assert rec < -100, f"recording {rec:.2f}: Monitor Only keeps the source out of the stream"


def test_stream_mute_keeps_for_me(bench):
    """R8: muting the source in the mixer silences the stream and not the level for me."""
    solo(bench)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)
    bench.ws.set_input_mute(MEDIA, True)
    bench.wait_monitor(REF_DB - 10)
    mon, rec = bench.measure()
    assert abs(mon - (REF_DB - 10)) <= TOL, f"monitor {mon:.2f}: still playing for me"
    assert rec < -100, f"recording {rec:.2f}: muted in the mixer"
    assert bench.row(MEDIA)["state"] == "own"


def test_mute_for_me(bench):
    """R8: "mute for me" silences the monitor only: state own_muted, the recording keeps the fader level; unmuting
    brings the level back."""
    solo(bench)
    bench.ws.set_input_volume(MEDIA, vol_db=-6.0)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)

    assert request(bench, source=MEDIA, muted=True)["ok"]
    bench.wait_state(MEDIA, "own_muted")
    bench.wait_silent()
    _, rec = bench.measure()
    assert abs(rec - (REF_DB - 6)) <= TOL, f"recording {rec:.2f}: muting for me leaves the stream alone"

    assert request(bench, source=MEDIA, muted=False)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)


def test_inactive_not_played(bench):
    """R10: a source that is not in the program scene is not played, and plays again when it comes back."""
    solo(bench)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)

    bench.ws.create_scene("empty")
    bench.ws.set_current_program_scene("empty")
    bench.wait_silent()
    assert bench.row(MEDIA)["state"] == "own"

    bench.ws.set_current_program_scene("bench")
    bench.wait_monitor(REF_DB - 10)


def browser_row(bench):
    return bench.row("browser")


def test_browser_unrouted_needs_setup(bench):
    """R12, R13: a browser source without "Control audio via OBS" is a setup row and gets no twin; ticking the box makes
    it a normal row; unticking it while in own lets go of the source, which goes back to the setup row, and the own
    level is kept for when the box is ticked again."""
    bench.ws.create_input("bench", "browser", "browser_source",
                          {"is_local_file": True, "local_file": "/opt/bench-assets/browser.html", "reroute_audio": False,
                           "width": 320, "height": 240, "restart_when_active": False, "shutdown": False}, True)
    bench.mute_others("browser")
    bench.wait_state("browser", "needs_setup")
    assert log_count("twin created") == 0

    bench.ws.set_input_settings("browser", {"reroute_audio": True}, True)
    bench.wait_state("browser", "off")
    assert bench.set_own("browser", -10)["ok"]
    bench.wait_state("browser", "own")
    bench.wait_monitor(REF_DB - 10)

    bench.ws.set_input_settings("browser", {"reroute_audio": False}, True)
    bench.wait_state("browser", "needs_setup")
    wait_until(lambda: log_count('twin released "browser (Jeetbot)"') == 1, what="the twin released")

    bench.ws.set_input_settings("browser", {"reroute_audio": True}, True)
    bench.wait_state("browser", "own")
    assert abs(browser_row(bench)["db"] - (-10)) < 0.05, "the own level was lost"
    bench.wait_monitor(REF_DB - 10)


def test_matching_capture_not_listed(bench):
    """R14: an output capture of the monitoring device is not a row, and the plugin never attaches to it."""
    solo(bench)
    bench.ws.create_input("bench", "feedback", "pulse_output_capture", {"device_id": "default"}, True)
    wait_until(lambda: bench.state()["conflict"]["active"], what="the conflict")
    assert bench.row("feedback") is None
    assert request(bench, source="feedback", state="own") == {"ok": False, "error": "not_listed"}
    assert bench.row(MEDIA) is not None
    assert log_count('twin created "feedback') == 0


def test_rename(bench):
    """R16: a renamed source keeps its row, state and level under the new name, and keeps playing."""
    solo(bench)
    assert bench.set_own(MEDIA, -10)["ok"]
    bench.wait_state(MEDIA, "own")
    bench.wait_monitor(REF_DB - 10)

    bench.ws.set_input_name(MEDIA, "renamed")
    bench.wait_state("renamed", "own")
    assert bench.row(MEDIA) is None
    assert abs(bench.row("renamed")["db"] - (-10)) < 0.05
    bench.wait_monitor(REF_DB - 10)
    assert log_count("twin created") == 1


def test_second_scene_item_one_twin(bench):
    """R18: a second scene item of the same source is not a second source: one row, one twin, the level unchanged. (The
    copy of a source that can be copied is not reachable over obs-websocket.)"""
    name = solo(bench, "browser", "browser")
    assert bench.set_own(name, -10)["ok"]
    bench.wait_state(name, "own")
    bench.wait_monitor(REF_DB - 10)
    item = bench.ws.get_scene_item_id("bench", name).scene_item_id

    bench.ws.duplicate_scene_item("bench", item)
    assert len(bench.ws.get_scene_item_list("bench").scene_items) == 2
    assert bench.resync() == {"ok": True}
    bench.wait_state(name, "own")
    rows = [s for s in bench.state()["sources"] if s["name"] == name]
    assert len(rows) == 1
    assert log_count(f'twin created "{name} (Jeetbot)"') == 1
    bench.wait_monitor(REF_DB - 10)


def test_no_deprecation_lines(bench):
    """R37: a session driven only through the plugin's own requests (own on, a level change, "=", off) logs no
    deprecation warning of the monitoring calls. (obs-websocket's own monitor-type requests log one on OBS 33 in stock
    too, so none is used here.)"""
    bench.ws.create_input("bench", MEDIA, "ffmpeg_source",
                          {"local_file": "/opt/bench-assets/sine1k.wav", "looping": True,
                           "close_when_inactive": False, "is_local_file": True}, True)
    bench.wait_state(MEDIA, "off")
    assert request(bench, source=MEDIA, state="own", db=-10)["ok"]
    bench.wait_state(MEDIA, "own")
    assert request(bench, source=MEDIA, db=-20)["ok"]
    assert request(bench, source=MEDIA, state="stock")["ok"]
    bench.wait_state(MEDIA, "stock")
    assert request(bench, source=MEDIA, state="off")["ok"]
    bench.wait_state(MEDIA, "off")
    text = log()
    assert f"monitoring api: {'bool' if SERIES == '33' else 'type'}" in text
    assert [ln for ln in text.splitlines() if "deprecated" in ln and "monitoring" in ln] == []
