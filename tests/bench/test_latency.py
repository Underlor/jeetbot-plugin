"""Timing: the delay of the twin against stock monitoring, the start latch and what a resync does about it, the stall,
and the bound on how long a level change waits to be saved (R24, R34, R35, R46, R47). Every test here compares times
of tens of milliseconds, so they run only on our own host, with nothing else on it: `run.sh <ver> --local`. A Pulse
stream sometimes starts with a constant extra delay (R46), under load more often, and a resync is a new start too: no
test assumes that one start or one resync is clean, they go through ensure_not_latched and resync_until_clean."""
import statistics
import time

import pytest

from lib.latency import (CLICKS, OWN_DB, delays, p95, record_clicks, restart_fn, start_run, stream_name,
                         wait_click_level)
from lib.obsbench import (TOL, ensure_not_latched, freeze_obs, freeze_pulse, log_count, monitor_buffer_ms,
                          resync_until_clean)
from saved import play_own

pytestmark = pytest.mark.local

TWO_TICKS_MS = 45  # two OBS audio ticks (21.3 ms each): a pair of runs cannot resolve less than one


def report(label, **values):
    print(label + ": " + ", ".join(f"{k} {v:.1f}" if isinstance(v, float) else f"{k} {v}" for k, v in values.items()))


def start_clean(bench, mode, own_db=OWN_DB):
    """A fresh start in `mode` with the stream not latched. -> the number of restarts it took."""
    start_run(bench, mode, own_db)
    return ensure_not_latched(stream_name(mode), restart_fn(bench, mode))


def level_target(mode):
    return OWN_DB if mode == "own" else 0.0


def test_latency_vs_stock(bench):
    """R35: three 2-minute runs in stock and three in OWN, each from its own start (the start phase decides the delay
    to within one audio tick), each after ensure_not_latched. Inside a run the delay is steady, the twin's buffer is
    that of a healthy stream, and the twin is no more than two audio ticks behind stock."""
    medians = {"stock": [], "own": []}
    for mode in ("stock", "own", "stock", "own", "stock", "own"):
        restarts = start_clean(bench, mode)
        rows, bufs = record_clicks(bench, 125, stream_name(mode))
        ls = delays(rows)
        assert len(ls) > 90, f"{mode}: only {len(ls)} paired clicks"
        med, spread = statistics.median(ls), p95(ls) - statistics.median(ls)
        buf = statistics.median(bufs)
        report(mode, median_ms=float(med), p95_minus_median_ms=float(spread), buffer_ms=float(buf), restarts=restarts)
        assert spread <= 10, f"{mode}: p95 - median = {spread:.1f} ms inside one run"
        if mode == "own":
            assert buf <= 60, f"twin buffer median {buf:.1f} ms"
        medians[mode].append(med)
    diff = statistics.median(medians["own"]) - statistics.median(medians["stock"])
    report("twin minus stock", diff_ms=float(diff), own=[round(float(x), 1) for x in medians["own"]],
           stock=[round(float(x), 1) for x in medians["stock"]])
    assert diff <= TWO_TICKS_MS, f"the twin is {diff:.1f} ms behind stock (two audio ticks allowed)"


def test_resync_restores_delay(bench):
    """R47: five resyncs, each followed by the sound being back at the own level, leave the delay where it was: the
    median delay over 20 s afterwards is within two audio ticks of the one before."""
    restarts = start_clean(bench, "own")
    wait_click_level(bench, OWN_DB)
    rows, _ = record_clicks(bench, 26, stream_name("own"))
    l0 = statistics.median(delays(rows))
    for _ in range(5):
        bench.resync()
        bench.wait_state(CLICKS, "own")
        wait_click_level(bench, OWN_DB)
    cleaned = 0
    buf = monitor_buffer_ms(stream_name("own"))
    if buf is None or buf > 60:
        cleaned = resync_until_clean(bench, stream_name("own"), max=3)
        wait_click_level(bench, OWN_DB)
    rows, bufs = record_clicks(bench, 26, stream_name("own"))
    l1 = statistics.median(delays(rows))
    report("resync", before_ms=float(l0), after_ms=float(l1), buffer_ms=float(statistics.median(bufs)),
           start_restarts=restarts, extra_resyncs=cleaned)
    assert abs(l1 - l0) <= TWO_TICKS_MS, f"delay {l0:.1f} ms before the resyncs, {l1:.1f} ms after"


def test_resync_cures_latch(bench):
    """R46, R47: a start forced into the latch (Pulse stopped for 800 ms just after the stream starts) is cured by
    the resync: within three resyncs the buffer is that of a healthy stream and the sound is at the own level."""
    start_run(bench, "own", enter=False)
    bench.wait_state(CLICKS, "off")
    stream = stream_name("own")
    for attempt in range(1, 6):
        before = log_count("Started Monitoring")
        assert bench.set_own(CLICKS, OWN_DB) == {"ok": True}
        wait_started = time.monotonic() + 30
        while log_count("Started Monitoring") == before and time.monotonic() < wait_started:
            time.sleep(0.02)
        freeze_pulse(800)
        time.sleep(2)
        buf = monitor_buffer_ms(stream)
        report("forced start", attempt=attempt, buffer_ms=buf)
        if buf is not None and buf > 100:
            break
        assert bench.bench_req("monitor_set_source", {"source": CLICKS, "state": "off"})["ok"]
        bench.wait_state(CLICKS, "off")
    else:
        pytest.fail("five forced starts and none of them latched")
    n = resync_until_clean(bench, stream, max=3)
    wait_click_level(bench, OWN_DB)
    report("cure", resyncs=n, buffer_ms=monitor_buffer_ms(stream))


def test_stall_then_resync(bench):
    """R34, R47: a 0.5 s stop of OBS leaves a delay in stock monitoring too; the twin is not worse than stock, and the
    resync takes the twin's delay away without touching the recording."""
    after = {}
    for mode in ("stock", "own"):
        start_clean(bench, mode)
        wait_click_level(bench, level_target(mode))
        rec_before = wait_click_level(bench, level_target(mode))[1]
        freeze_obs(500)
        time.sleep(5)
        samples = []
        for _ in range(5):
            samples.append(monitor_buffer_ms(stream_name(mode)))
            time.sleep(0.2)
        after[mode] = statistics.median([s for s in samples if s is not None])
        report("after the stall", mode=mode, buffer_ms=float(after[mode]))
    assert after["own"] <= after["stock"] + 60, f"twin {after['own']:.1f} ms, stock {after['stock']:.1f} ms"

    n = resync_until_clean(bench, stream_name("own"), max=3)  # the OWN run of the loop is still up
    level, rec_after = wait_click_level(bench, OWN_DB)
    report("resync after the stall", resyncs=n, recording_before_db=rec_before, recording_after_db=rec_after)
    assert abs(rec_after - rec_before) <= TOL, f"recording {rec_before:.2f} dB before, {rec_after:.2f} dB after"


def test_save_bound(bench):
    """R24: a level changes ten times a second for 20 s, each value stamped with its send time; the process is killed
    at the end. The level that comes back was sent at most 2.5 s before the kill (the 2 s save timer and the save)."""
    first, step = -90.0, 0.1
    play_own(bench, db=-95)
    sent = []
    t0 = time.monotonic()
    for k in range(1, 201):
        wait = t0 + k * 0.1 - time.monotonic()
        if wait > 0:
            time.sleep(wait)
        r = bench.bench_req("monitor_set_source", {"source": "media", "db": first + k * step})
        assert r["ok"], r
        sent.append(time.monotonic())
    killed = time.monotonic()
    bench.restart_obs(quit=False)  # kill -9
    bench.wait_state("media", "own")
    saved = bench.row("media")["db"]
    k = round((saved - first) / step)
    assert 1 <= k <= len(sent), f"saved level {saved} is not a value of the ramp"
    age = killed - sent[k - 1]
    report("save bound", saved_db=saved, age_s=float(age))
    assert age <= 2.5, f"the saved level was sent {age:.2f} s before the kill"
