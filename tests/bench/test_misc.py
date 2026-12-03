"""Hints, the log, the resync and the stall report (R34, R47, R50)."""
import re
import time

from lib.obsbench import REF_DB, TOL, freeze_obs, log, log_lines, wait_until
from saved import assert_level, edit_collection, play_own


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


def test_short_break_adds_no_buffering(bench):
    """R47: a short break in what the twin is given leaves the stream untouched: OBS adds no audio buffering. On
    Windows the refresh button makes such a break while the device reopens; here mute for me off and on makes it.
    OBS 33 queues the twin's audio for the mix. When the queue had run dry over a break of about three audio ticks, a
    chunk stamped at its arrival was moved back to where the previous one ended, behind the mix, and OBS buffered every
    source from then on. The source plays packets of one tick, so a break of 56-64 ms skips three of them, and a long
    break before each short one leaves the twin's queue at its shortest."""
    bench.add_media(file="sine1k_tick.mkv")
    play_own(bench, db=-10, add=False)

    def mute(on):
        assert bench.bench_req("monitor_set_source", {"source": "media", "state": "own", "muted": on})["ok"]
    for short_ms in [56, 60, 64] * 3:
        for ms in (150, short_ms):
            mute(True)
            time.sleep(ms / 1000)
            mute(False)
            time.sleep(0.1)
        time.sleep(0.4)
    assert log_lines(r"audio buffering.*\(Jeetbot\)") == []
    bench.wait_monitor(REF_DB - 10)


def test_gap_is_reported(bench):
    """R34: a stall of the audio thread shows in a stats line of the source as a gap of at least 400 ms. The line that
    closes the period of the stall may be written just before the first chunk after the stall is forwarded, so the
    gap can be in the line after it. Only a playing source gets the line: one in own but muted for me, whose
    chunks all go unforwarded, gets none."""
    play_own(bench, db=-10)
    bench.add_media("quiet")
    bench.ws.set_input_volume("quiet", vol_mul=0)  # not in the recording that assert_level measures
    assert bench.bench_req("monitor_set_source", {"source": "quiet", "state": "own", "muted": True})["ok"]
    bench.wait_state("quiet", "own_muted")
    assert_level(bench, -10)  # audio is flowing: a stall before the first chunk leaves no gap to report
    rx = re.compile(r'stats "media": .*max_gap_ms=([0-9.]+)')
    closed = len(rx.findall(log()))
    # the periods after the next line have quiet muted throughout
    wait_until(lambda: len(rx.findall(log())) > closed, ceiling=90, interval=2, what="a stats line of media")
    quiet_from = len(log().splitlines())
    seen = len(rx.findall(log()))
    freeze_obs(500)
    try:
        wait_until(lambda: any(float(g) >= 400 for g in rx.findall(log())[seen:]), ceiling=200, interval=2,
                   what="a stats line with the gap")
    except AssertionError as e:
        raise AssertionError(f"{e}; {[ln for ln in log().splitlines() if 'jeetbot' in ln][-15:]}") from None
    quiet = [ln for ln in log().splitlines()[quiet_from:] if 'stats "quiet"' in ln]
    assert not quiet, quiet
