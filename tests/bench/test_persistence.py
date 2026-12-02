"""What is saved with the collection and what comes back after a restart (R16, R21, R22, R24, R42). A restart is
a quit by SIGINT or, where the point is what was written before it, a kill."""
import threading

import pytest

from lib.obsbench import REF_DB, TOL, wait_until
from saved import (assert_level, edit_collection, play_own, read_collection, saved_settings, saved_source,
                   wait_saved)

SILENT = -80.0  # dBFS: a muted twin reads -200, anything above this is sound


def test_restart_persistence(bench):
    """Level and state come back after a restart (R21), and a change is on disk while OBS still runs, so a kill loses
    nothing that was saved (R24): the level is right from the first audible chunk, without any UI action."""
    play_own(bench, db=-10)
    bench.stop_obs()
    bench.restart_obs()
    bench.wait_state("media", "own")
    assert bench.row("media")["db"] == pytest.approx(-10, abs=0.05)
    assert_level(bench, -10)

    assert bench.bench_req("monitor_set_source", {"source": "media", "db": -20})["ok"]
    wait_saved("media", lambda s: abs(s["db"] + 20) < 0.05, "the new level in the collection file")
    bench.restart_obs(quit=False)  # kill -9
    bench.wait_state("media", "own")
    assert bench.row("media")["db"] == pytest.approx(-20, abs=0.05)
    assert_level(bench, -20)


def test_silent_level_survives_restart(bench):
    """R21: a level taken from a fader at -inf is stored as -96, not dropped by the JSON writer, so after a restart
    the source is still silent for me and does not come back at 0 dB."""
    bench.add_media()
    bench.mute_others("media")
    bench.wait_state("media", "off")
    bench.ws.set_input_volume("media", vol_mul=0.0)  # -inf
    assert bench.bench_req("monitor_set_source", {"source": "media", "state": "own"})["ok"]
    bench.wait_state("media", "own")
    bench.ws.set_input_volume("media", vol_db=0.0)

    assert "db" not in bench.row("media")  # shown as -inf
    mon, rec = bench.measure()
    assert mon < -80, f"monitor {mon:.2f} dB: not silent"
    assert abs(rec - REF_DB) <= TOL
    wait_saved("media", lambda s: s.get("db") == -96, "-96 in the collection file")

    bench.restart_obs()
    bench.wait_state("media", "own")
    assert "db" not in bench.row("media")
    mon, rec = bench.measure()
    assert mon < -80, f"monitor {mon:.2f} dB after the restart: the silent level came back"
    assert abs(rec - REF_DB) <= TOL


def test_newer_settings_preserved(bench):
    """R42: settings written by a newer version (unknown mode, unknown key) read as off, are not rewritten by a run
    without user action, and keep their unknown key when the user does act."""
    bench.add_media()
    bench.mute_others("media")
    bench.wait_state("media", "off")
    bench.stop_obs()
    newer = {"v": 2, "mode": "offset", "x": 1}

    def seed(data):
        next(s for s in data["sources"] if s["name"] == "media")["private_settings"]["jeetbot_monitor"] = newer
    edit_collection(seed)

    bench.restart_obs()
    bench.wait_state("media", "off")
    bench.stop_obs()
    assert saved_settings("media") == newer

    bench.restart_obs()
    bench.wait_state("media", "off")
    assert bench.bench_req("monitor_set_source", {"source": "media", "state": "own", "db": -20})["ok"]
    saved = wait_saved("media", lambda s: s.get("mode") == "own", "the user's change in the collection file")
    assert saved["x"] == 1
    assert saved["db"] == -20


def test_level_of_wrong_type_is_absent(bench):
    """R21: a saved level that is not a number (a string written by hand) counts as no level, so the row follows the
    fader; it does not come back as 0 dB."""
    play_own(bench, db=-10)
    bench.ws.set_input_volume("media", vol_db=-12.0)
    bench.stop_obs()

    def seed(data):
        next(s for s in data["sources"] if s["name"] == "media")["private_settings"]["jeetbot_monitor"]["db"] = "-30"
    edit_collection(seed)

    bench.restart_obs()
    bench.wait_state("media", "own")
    assert bench.row("media")["db"] == pytest.approx(-12, abs=0.2)


def test_saved_conflicting_state(bench):
    """R22: saved with core monitoring on and mode own, a source comes up as stock with one copy at the fader level
    (not two), and its saved mode is rewritten to off."""
    play_own(bench, db=-10)
    bench.stop_obs()

    def seed(data):
        src = next(s for s in data["sources"] if s["name"] == "media")
        src["monitoring_type"] = 2  # monitor and output
        src["monitoring_enabled"] = True  # what OBS 33 reads
    edit_collection(seed)
    assert saved_settings("media")["mode"] == "own"

    bench.restart_obs()
    bench.wait_state("media", "stock")
    assert_level(bench, 0)  # one copy at the fader level; a double is 8 dB or more above
    bench.stop_obs()
    assert saved_settings("media")["mode"] == "off"
    assert saved_source("media")["monitoring_type"] != 0  # core monitoring was not touched
    bench.restart_obs()


def test_rename_persists(bench):
    """R16: a renamed source keeps its level, now under its new name, and the saved settings follow it through a
    restart."""
    play_own(bench, db=-10)
    bench.ws.set_input_name("media", "renamed")
    bench.wait_state("renamed", "own")
    assert bench.row("media") is None
    assert bench.row("renamed")["db"] == pytest.approx(-10, abs=0.05)

    bench.restart_obs()
    bench.wait_state("renamed", "own")
    assert bench.row("renamed")["db"] == pytest.approx(-10, abs=0.05)
    assert_level(bench, -10)
    assert saved_settings("renamed")["db"] == -10


def test_save_during_flood(bench):
    """R24: while level changes keep coming, the collection file shows one of them before they stop, so a save timer
    that restarts on every change (and saves nothing until the stream ends) fails here. After a kill the saved level
    is one of the sent ones."""
    play_own(bench, db=-95)
    first, step = -90.0, 0.0005
    state = {"sent": 0, "stop": False, "error": None}

    def ramp():
        try:
            for k in range(1, 60000):
                if state["stop"]:
                    return
                r = bench.bench_req("monitor_set_source", {"source": "media", "db": first + k * step})
                assert r["ok"], r
                state["sent"] = k
        except Exception as e:  # noqa: BLE001 - reported by the main thread
            state["error"] = e

    t = threading.Thread(target=ramp)
    t.start()
    try:
        seen = wait_saved("media", lambda s: s.get("db", -95) > first, "a ramp value in the collection file", ceiling=90)
        assert t.is_alive() and not state["error"], f"the ramp had ended ({state}) before a value was saved"
    finally:
        state["stop"] = True
        t.join()
    assert state["error"] is None, state["error"]
    assert seen["db"] <= first + state["sent"] * step + 0.01

    bench.restart_obs(quit=False)  # kill -9
    bench.wait_state("media", "own")
    db = bench.row("media")["db"]
    assert first < db <= first + state["sent"] * step + 0.01, f"saved level {db} is not a value of the ramp"


def test_saved_file_is_valid_json_after_kill(bench):
    """R24: a kill never leaves a half-written collection: the file read after it parses, with the source in it."""
    play_own(bench, db=-10)
    wait_saved("media", lambda s: s.get("mode") == "own", "own in the collection file")
    bench.restart_obs(quit=False)
    assert read_collection() is not None
    wait_until(lambda: bench.row("media"), what="media listed after the kill")


def test_ear_off_on_stock_row_is_saved(bench):
    """R24: the ear switched off on a stock row whose saved settings say off already only turns OBS's own monitoring
    off, and that change is on disk while OBS runs too: OBS does not save a monitoring change by itself."""
    play_own(bench, db=-10)
    assert bench.bench_req("monitor_set_source", {"source": "media", "state": "off"})["ok"]
    bench.wait_state("media", "off")
    bench.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    bench.wait_state("media", "stock")
    bench.restart_obs()  # the quit saves the collection, so no save of ours is pending after it
    bench.wait_state("media", "stock")
    assert saved_source("media")["monitoring_type"] == 2
    assert saved_settings("media")["mode"] == "off"

    assert bench.bench_req("monitor_set_source", {"source": "media", "state": "off"})["ok"]
    bench.wait_state("media", "off")
    wait_until(lambda: saved_source("media").get("monitoring_type", 0) == 0,
               what="media saved with OBS's monitoring off")
