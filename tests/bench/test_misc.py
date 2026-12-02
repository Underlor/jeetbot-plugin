"""Hints, the log, the resync and the stall report (R34, R37, R47, R50)."""
import re

import pytest

from lib import obsbench
from lib.obsbench import REF_DB, TOL, freeze_obs, log, wait_until
from saved import assert_level, edit_collection, play_own, row


def test_am_filter_hint(bench):
    """R50: a source carrying an Audio Monitor filter, enabled or not, is flagged so the dock can show the hint; a
    source without one is not."""
    for name in ("with_filter", "disabled_filter", "plain"):
        bench.add_media(name)
    bench.stop_obs()

    def filter_json(name, enabled):
        return {"name": name, "id": "audio_monitor", "versioned_id": "audio_monitor", "settings": {},
                "enabled": enabled, "muted": False, "volume": 1.0, "private_settings": {}}

    def seed(data):
        for s in data["sources"]:
            if s["name"] == "with_filter":
                s["filters"] = [filter_json("Audio Monitor", True)]
            elif s["name"] == "disabled_filter":
                s["filters"] = [filter_json("Audio Monitor", False)]
    edit_collection(seed)

    bench.restart_obs()
    wait_until(lambda: len(bench.state()["sources"]) == 3, what="three rows")
    flags = {s["name"]: s["am_filter"] for s in bench.state()["sources"]}
    assert flags == {"with_filter": True, "disabled_filter": True, "plain": False}


def test_no_deprecation_lines(bench):
    """R37: a session through the plugin (ear on, level change, «=», ear off) logs no deprecation line for the
    monitoring-type calls. Sources are made and muted without obs-websocket's own monitor-type requests, which log
    that warning on stock OBS too."""
    bench.ws.create_input("bench", "media", "ffmpeg_source",
                          {"local_file": f"{obsbench.ASSETS}/sine1k.wav", "looping": True,
                           "close_when_inactive": False, "is_local_file": True}, True)
    for i in bench.ws.get_input_list().inputs:
        if i["inputName"] != "media":
            bench.ws.set_input_mute(i["inputName"], True)
    bench.wait_state("media", "off")
    for req in ({"state": "own", "db": -10}, {"db": -20}, {"state": "stock"}, {"state": "off"}):
        r = bench.bench_req("monitor_set_source", dict(req, source="media"))
        assert r["ok"], (req, r)
    bench.wait_state("media", "off")
    assert [ln for ln in log().splitlines() if re.search(r"monitoring_type.*deprecated|deprecated.*monitoring", ln)] == []
    assert "monitoring api bool" in log() or bench.ws.get_version().obs_version.split(".")[0] != "33"


def test_resync_restores_level(bench):
    """R47: after each of five resyncs the source is in OWN again and plays at its level; the stream never moves. With
    the reconcile tick stretched, only the resync's own reconcile can bring forwarding back, so this fails when the
    resync leaves every source silent."""
    play_own(bench, db=-10)
    assert_level(bench, -10)
    bench.set_tick(600_000)
    try:
        for i in range(5):
            assert bench.resync()["ok"]
            bench.wait_state("media", "own")
            bench.warm = True  # the first measurement after the resync is a warm-up

            def back():
                mon, rec = bench.measure()
                assert abs(rec - REF_DB) <= TOL, f"recording {rec:.2f} dB moved at resync {i}"
                return abs(mon - (REF_DB - 10)) <= TOL
            wait_until(back, ceiling=60, interval=0, what=f"the level after resync {i}")
    finally:
        bench.set_tick(2000)


def test_gap_is_reported(bench):
    """R34: a stall of the audio thread shows in a stats line of the source as a gap of at least 400 ms. The line that
    closes the period of the stall may be written just before the first chunk after the stall is forwarded, so the
    gap can be in the line after it."""
    play_own(bench, db=-10)
    assert_level(bench, -10)  # audio is flowing: a stall before the first chunk leaves no gap to report
    rx = re.compile(r'stats "media": .*max_gap_ms=([0-9.]+)')
    seen = len(rx.findall(log()))
    freeze_obs(500)
    try:
        wait_until(lambda: any(float(g) >= 400 for g in rx.findall(log())[seen:]), ceiling=200, interval=2,
                   what="a stats line with the gap")
    except AssertionError as e:
        raise AssertionError(f"{e}; {[ln for ln in log().splitlines() if 'jeetbot' in ln][-15:]}") from None
