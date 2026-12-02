"""Setup and measurement shared by the timing tests and the long run: a click source on track 1 only, a capture of the
monitoring device on track 2 only, and the delay between them read from the recording. The capture records the
monitoring device, which is a conflict by design, so every start here carries the bench override."""
import os
import statistics
import time

from . import tracks
from .obsbench import TOL, db, monitor_buffer_ms, obs_running, wait_until

IGNORE_CONFLICT = {"JEETBOT_BENCH_IGNORE_CONFLICT": "1"}
CLICKS = "clicks"
CAPTURE = "cap"
OWN_DB = -10.0
AUDIO_TICK_MS = 21.4  # 1024 samples at 48 kHz
TRACK1 = {str(i): i == 1 for i in range(1, 7)}
TRACK2 = {str(i): i == 2 for i in range(1, 7)}
MONITOR = "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT"
NONE = "OBS_MONITORING_TYPE_NONE"


def stream_name(mode):
    """media.name of the Pulse stream that carries the clicks: the source's name in stock, the twin's in OWN."""
    return CLICKS if mode == "stock" else f"{CLICKS} (Jeetbot)"


def start_run(bench, mode, own_db=OWN_DB, enter=True):
    """A fresh OBS start (the start phase is part of what is measured) with the click source and the capture; `enter`
    puts the click source in STOCK (core monitoring) or OWN. Waits for nothing about the delay: the caller goes through
    ensure_not_latched."""
    if obs_running():
        bench.stop_obs()
    bench.reset_config()  # the pristine collection: the sources of the last run are gone before their names are used again
    bench.restart_obs(env=IGNORE_CONFLICT)
    ws = bench.ws
    for i in ws.get_input_list().inputs:
        ws.remove_input(i["inputName"])
    bench.add_browser(CLICKS, page="browser_clicks.html")
    ws.create_input("bench", CAPTURE, "pulse_output_capture", {"device_id": "mon.monitor"}, True)
    ws.set_input_audio_tracks(CLICKS, TRACK1)
    ws.set_input_audio_tracks(CAPTURE, TRACK2)
    ws.set_input_audio_monitor_type(CAPTURE, NONE)
    ws.set_input_mute(CLICKS, False)
    ws.set_input_mute(CAPTURE, False)
    time.sleep(6)  # the page loads and the capture starts: a stream started before the first audio comes up late
    if enter:
        enter_mode(bench, mode, own_db)


def enter_mode(bench, mode, own_db=OWN_DB):
    if mode == "stock":
        bench.ws.set_input_audio_monitor_type(CLICKS, MONITOR)
        return
    bench.wait_state(CLICKS, "off")
    assert bench.set_own(CLICKS, own_db) == {"ok": True}
    bench.wait_state(CLICKS, "own")


def restart_fn(bench, mode):
    """What ensure_not_latched calls to start the stream again: the resync for a twin, monitoring off and on for stock."""
    if mode == "own":
        return bench.resync

    def cycle():
        bench.ws.set_input_audio_monitor_type(CLICKS, NONE)
        time.sleep(0.5)
        bench.ws.set_input_audio_monitor_type(CLICKS, MONITOR)
    return cycle


def record_clicks(bench, seconds, stream, every=0.5):
    """Records `seconds` with both tracks; samples the stream's buffer every `every` s meanwhile. -> (rows, buffers):
    tracks.analyze rows (n, t1, L ms, peak1, peak2) and the buffer samples in ms. The first 5 s are not dropped here."""
    bench.ws.start_record()
    t0 = time.monotonic()
    bufs = []
    while time.monotonic() - t0 < seconds:
        b = monitor_buffer_ms(stream)
        if b is not None:
            bufs.append(b)
        time.sleep(every)
    path = bench.stop_record()
    try:
        _, rows = tracks.analyze(path)
    finally:
        os.remove(path)
    return rows, bufs


def delays(rows):
    """L in ms of every click after the first 5 s of the recording."""
    return [r[2] for r in rows if r[1] > 5.0]


def valid_delays(rows, seconds, mode, own_db=OWN_DB):
    """delays(rows) after checking that the recording measured what it should; an invalid run fails here by name, so it
    is never averaged in. L is the capture's click time minus the source's, each on its own timeline, so it carries a
    constant offset that the start phase sets (in stock too, and within one run it does not move): it can read a little
    below zero, never by more than one audio tick. A pairing slip is a whole second, a capture of something else shows in
    the level of its clicks, and a recording that lost clicks is short of pairs."""
    ls = delays(rows)
    assert len(ls) >= 0.8 * (seconds - 5), f"invalid measurement: {len(ls)} paired clicks in {seconds} s"
    med = statistics.median(ls)
    assert med >= -AUDIO_TICK_MS, f"invalid measurement: median delay {med:.1f} ms is more than one audio tick below zero"
    ratio = statistics.median(db(r[4] / r[3]) for r in rows)
    want = own_db if mode == "own" else 0.0
    assert abs(ratio - want) <= 1.0, f"invalid measurement: track 2 clicks are {ratio:.1f} dB from track 1, want {want}"
    return ls


def p95(values):
    s = sorted(values)
    return s[min(len(s) - 1, int(round(0.95 * (len(s) - 1))))]


def click_levels(bench, seconds=6):
    """-> (twin level dB relative to the source's track, source's own level dB on track 1): the medians of the click
    peaks of the two tracks. The clicks need not be paired, so a short recording does."""
    bench.ws.start_record()
    time.sleep(seconds)
    path = bench.stop_record()
    try:
        _, pk1 = tracks.onsets(tracks.decode(path, 0))
        _, pk2 = tracks.onsets(tracks.decode(path, 1))
    finally:
        os.remove(path)
    if len(pk1) == 0 or len(pk2) == 0:
        return None, None
    m1, m2 = float(statistics.median(pk1)), float(statistics.median(pk2))
    return db(m2 / m1), db(m1)


def wait_click_level(bench, target_db, tol=TOL, ceiling=60):
    """Polls until the monitor carries the clicks at `target_db` relative to the source (0 for stock, the own level for
    a twin); -> (level, track 1 level). The first reading after a start or a resync is low or empty, so the poll is
    what makes it stable. A Pulse stream fed nothing reports a small buffer too, so the buffer alone proves nothing."""
    seen = []

    def at_level():
        seen.append(click_levels(bench))
        return seen[-1][0] is not None and abs(seen[-1][0] - target_db) <= tol
    try:
        wait_until(at_level, ceiling=ceiling, interval=0.1, what=f"click level {target_db:.2f} dB")
    except AssertionError as e:
        raise AssertionError(f"{e}; last readings {[None if x[0] is None else round(x[0], 2) for x in seen[-4:]]}") \
            from None
    return seen[-1]


