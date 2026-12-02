"""The bench interface itself: a flood of level changes (R41) and refusals that come from the product, not from the
interface."""
import os

import pytest

from lib.obsbench import wait_until


def source(bench, name):
    return next((s for s in bench.state()["sources"] if s["name"] == name), None)


def test_set_flood(bench):
    """2000 level changes as fast as the interface answers (R41): the level is the last one sent and OBS is alive."""
    bench.add_media()
    bench.mute_others("media")
    bench.wait_state("media", "off")
    assert bench.bench_req("monitor_set_source", {"source": "media", "state": "own", "db": -10})["ok"]
    bench.wait_state("media", "own")

    last = -17.0
    for i in range(2000):
        db = last if i == 1999 else -60.0 + (i % 50)
        r = bench.bench_req("monitor_set_source", {"source": "media", "db": db})
        assert r["ok"], r
    wait_until(lambda: abs((source(bench, "media") or {}).get("db", 0) - last) < 0.05, what="the last level")
    assert source(bench, "media")["state"] == "own"
    assert bench.ws.get_version().obs_version  # OBS answers


def test_refusals_come_from_the_product(bench):
    """own on a stock_only source answers monitor_only; own on a Stock source during the conflict answers blocked;
    the state is unchanged in both."""
    bench.add_media()
    bench.mute_others("media")
    bench.wait_state("media", "off")

    if os.environ.get("BENCH_OBS_SERIES") in ("31", "32"):  # 33 has no monitor-only type
        bench.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_ONLY")
        bench.wait_state("media", "stock_only")
        before = source(bench, "media")
        assert bench.bench_req("monitor_set_source", {"source": "media", "state": "own"}) == {
            "ok": False, "error": "monitor_only"}
        assert source(bench, "media") == before

    bench.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    bench.wait_state("media", "stock")
    # an unmuted capture of the monitoring device is the conflict
    bench.ws.create_input("bench", "feedback", "pulse_output_capture", {"device_id": "default"}, True)
    wait_until(lambda: bench.state()["conflict"]["active"], what="the conflict")
    before = source(bench, "media")
    assert bench.bench_req("monitor_set_source", {"source": "media", "state": "own", "db": -10}) == {
        "ok": False, "error": "blocked"}
    assert source(bench, "media") == before
    assert bench.bench_req("monitor_set_source", {"source": "nothing"}) == {"ok": False, "error": "not_listed"}


def test_hook_requests_answer(bench):
    assert bench.pause("resync", 0) == {"ok": True}
    assert bench.pause("nowhere", 5)["ok"] is False
    assert bench.set_tick(2000) == {"ok": True}
    assert bench.set_monitoring_device("Default", "default") == {"ok": True}
    assert bench.resync() == {"ok": True}
