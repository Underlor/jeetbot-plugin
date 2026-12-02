"""The conflict: an output capture of the monitoring device records the twin's playback, so the plugin blocks its own
playback while one is live (R14, R25, R31-R33, R48, R53). Captures are pulse_output_capture inputs; the monitoring device
is the null sink `mon` (the Pulse default), `mon2` is a second sink the captures can be pointed at.

Where a state has to come from a trigger and not from the tick, the test runs under `slow_tick`: the tick is 10 minutes,
so only the trigger can have produced what `wait_state` finds."""
import contextlib
import os

from lib import obsbench
from lib.obsbench import REF_DB, SR, TOL, decode_rec, log_lines, rms_db, wait_until

OWN_DB = -10.0
SILENT = -80.0  # dBFS; a twin that is not forwarding leaves the monitor at -200 or close to it
ONE_TRACK = {str(n): n == 1 for n in range(1, 7)}
SECOND_TRACK = {str(n): n == 2 for n in range(1, 7)}
NO_TRACK = {str(n): False for n in range(1, 7)}


# ---- helpers ---------------------------------------------------------------------------------------------------
def add_capture(bench, name, device, scene="bench"):
    """Unmuted output capture of `device`. The Pulse default device is the monitoring device itself."""
    bench.ws.create_input(scene, name, "pulse_output_capture", {"device_id": device}, True)
    bench.ws.set_input_mute(name, False)
    bench.warm = True


def own_source(bench, name="media", db=OWN_DB):
    """Looped sine in OWN at `db`; the state is `own`, or `own_blocked` while the conflict lasts."""
    bench.add_media(name)
    bench.wait_state(name, "off")
    set_own(bench, name, db)


def set_own(bench, name="media", db=OWN_DB):
    r = bench.bench_req("monitor_set_source", {"source": name, "state": "own", "db": db})
    assert r == {"ok": True}, r


def source_names(bench):
    return [s["name"] for s in bench.state()["sources"]]


def conflict(bench):
    return bench.state()["conflict"]


@contextlib.contextmanager
def monitor_sink(name):
    """`Bench.measure` reads the sink `mon`; this points it at another one for the length of the block."""
    old = obsbench.MONITOR_SINK
    obsbench.MONITOR_SINK = name
    try:
        yield
    finally:
        obsbench.MONITOR_SINK = old


def measure_tracks(bench, seconds=4, sink="mon", tracks=(0,)):
    """-> (monitor dBFS on `sink`, [recording dBFS of each of `tracks`]), as `Bench.measure`, which reads track 1 only.
    The first measurement after a start or a re-activation is a warm-up and is thrown away."""
    if bench.warm:
        bench.warm = False
        measure_tracks(bench, 2, sink, tracks)
    with monitor_sink(sink):
        mon, path = bench._record(seconds + 1.5)
    recs = [rms_db(decode_rec(path, t)[int(SR * 1.5):int(SR * (1.5 + seconds))]) for t in tracks]
    os.remove(path)
    return rms_db(mon[SR:SR * (1 + seconds)]), recs


def assert_playing(bench, db=OWN_DB, sink="mon", tries=3):
    """OWN plays: the monitor is at reference + `db`, the recording at the fader level (R2). A twin that starts
    forwarding reads 0.1-0.5 dB low for a while, as a re-activated source does: the level is polled, and it is the last
    reading that counts."""
    for _ in range(tries):
        bench.warm = True
        mon, (rec,) = measure_tracks(bench, sink=sink)
        if abs(mon - (REF_DB + db)) <= TOL:
            break
    assert abs(mon - (REF_DB + db)) <= TOL, f"monitor {mon:.2f} dB, expected {REF_DB + db:.2f}"
    assert abs(rec - REF_DB) <= TOL, f"recording {rec:.2f} dB, expected {REF_DB:.2f}"


def assert_blocked(bench, sink="mon"):
    """The twin is silent and the stream gets the source as before."""
    bench.warm = True  # what the twin had buffered when it was blocked is not what the test looks at
    mon, (rec,) = measure_tracks(bench, sink=sink)
    assert mon < SILENT, f"monitor {mon:.2f} dB while blocked"
    assert abs(rec - REF_DB) <= TOL, f"recording {rec:.2f} dB, expected {REF_DB:.2f}"


# ---- tests -----------------------------------------------------------------------------------------------------
def test_conflict_blocks_and_recovers(bench, slow_tick):
    """A live capture of the monitoring device must silence the twin, and ending the conflict (mute, fader to 0) must
    bring it back at once, whatever the tick does (R31, R32)."""
    own_source(bench)
    bench.wait_state("media", "own")
    assert_playing(bench)

    add_capture(bench, "feedback", "default")  # default / default
    bench.wait_state("media", "own_blocked")
    assert conflict(bench) == {"active": True, "source": "feedback"}
    assert_blocked(bench)

    bench.ws.set_input_mute("feedback", True)
    bench.wait_state("media", "own")
    assert conflict(bench)["active"] is False
    assert_playing(bench)

    bench.ws.set_input_mute("feedback", False)
    bench.wait_state("media", "own_blocked")
    bench.ws.set_input_volume("feedback", vol_mul=0.0)  # a capture at 0 records nothing: not a conflict
    bench.wait_state("media", "own")
    assert_playing(bench)
    bench.ws.set_input_volume("feedback", vol_mul=1.0)
    bench.wait_state("media", "own_blocked")
    assert_blocked(bench)

    # every change of the capture's liveness is in the log
    lines = log_lines(r'conflict: capture "feedback" .*match=yes')
    assert any("live=1" in ln for ln in lines) and any("live=0" in ln for ln in lines), lines


def test_conflict_explicit_ids(bench, slow_tick):
    """With explicit ids only the capture of the monitoring device itself blocks; a capture of another device is not a
    conflict and stays a listed row, one of the monitoring device is not listed (R14)."""
    bench.set_monitoring_device("Monitor", "mon")
    own_source(bench)
    bench.wait_state("media", "own")

    add_capture(bench, "feedback", "mon.monitor")  # the sink name and its .monitor source are one device
    bench.wait_state("media", "own_blocked")
    assert "feedback" not in source_names(bench)
    assert_blocked(bench)
    bench.ws.remove_input("feedback")
    bench.wait_state("media", "own")

    add_capture(bench, "other", "mon2.monitor")
    wait_until(lambda: "other" in source_names(bench), what="the capture of the other device listed")
    assert bench.source_state("media") == "own"
    assert conflict(bench)["active"] is False
    assert_playing(bench)


def test_conflict_unknown_is_blocked(bench, slow_tick):
    """A capture of `default` against an explicit monitoring device cannot be resolved here and counts as the conflict:
    a missed one doubles the sound on the stream (R33)."""
    bench.set_monitoring_device("Monitor", "mon")
    own_source(bench)
    bench.wait_state("media", "own")
    add_capture(bench, "feedback", "default")
    bench.wait_state("media", "own_blocked")
    assert_blocked(bench)
    assert any("match=unknown" in ln for ln in log_lines(r'conflict: capture "feedback"'))


def test_conflict_two_captures(bench, slow_tick):
    """The conflict lasts while any matching capture is live: removing one of two leaves it (R48)."""
    own_source(bench)
    bench.wait_state("media", "own")
    add_capture(bench, "first", "default")
    add_capture(bench, "second", "default")
    bench.wait_state("media", "own_blocked")
    named = conflict(bench)["source"]
    assert named in ("first", "second")
    other = "second" if named == "first" else "first"

    bench.ws.remove_input(named)
    # the banner names the remaining capture only after the removal was handled
    wait_until(lambda: conflict(bench)["source"] == other, what="the removal handled")
    assert bench.source_state("media") == "own_blocked"
    assert_blocked(bench)

    bench.ws.remove_input(other)
    bench.wait_state("media", "own")
    assert_playing(bench)


def test_conflict_ignores_tracks(bench):
    """The loopback lands on the capture's tracks whatever the source's are, so track masks decide nothing: a capture
    on track 2 only blocks a source on track 1 only, and a source on no track. Then the same layout with the bench
    override, which lets the twin play: track 2 holds the twin's loopback, the leak the block prevents."""
    own_source(bench)
    bench.wait_state("media", "own")
    bench.ws.set_input_audio_tracks("media", ONE_TRACK)
    add_capture(bench, "feedback", "default")
    bench.ws.set_input_audio_tracks("feedback", SECOND_TRACK)
    bench.wait_state("media", "own_blocked")
    mon, (track1, track2) = measure_tracks(bench, tracks=(0, 1))
    assert mon < SILENT and track2 < SILENT, f"monitor {mon:.2f} dB, track 2 {track2:.2f} dB while blocked"
    assert abs(track1 - REF_DB) <= TOL

    bench.ws.set_input_audio_tracks("media", NO_TRACK)  # no track is no reason to play: still blocked
    bench.resync()  # a reconcile, so that a decision that looked at the tracks would show
    assert bench.source_state("media") == "own_blocked"
    mon, _ = measure_tracks(bench)
    assert mon < SILENT, f"monitor {mon:.2f} dB with the source on no track"
    bench.ws.set_input_audio_tracks("media", ONE_TRACK)

    bench.restart_obs(env={"JEETBOT_BENCH_IGNORE_CONFLICT": "1"})
    bench.wait_state("media", "own")
    assert conflict(bench)["active"] is False
    mon, (track1, track2) = measure_tracks(bench, tracks=(0, 1))
    print(f"leak: monitor {mon:.2f} dB, track 1 {track1:.2f} dB, track 2 {track2:.2f} dB (own {OWN_DB} dB)")
    assert abs(mon - (REF_DB + OWN_DB)) <= TOL
    assert abs(track1 - REF_DB) <= TOL
    assert abs(track2 - (REF_DB + OWN_DB)) <= 0.5, f"track 2 holds the loopback at {track2:.2f} dB"


def test_conflict_capture_activates(bench, slow_tick):
    """A capture that is an item of the other scene only is not live until that scene is on air: switching scenes must
    block and unblock at once, by the activate and deactivate signals (also on 31.1, which has no dedup signal)."""
    bench.ws.create_scene("B")
    own_source(bench)
    bench.ws.create_scene_item("B", "media")  # the click source is in both scenes
    add_capture(bench, "feedback", "default", scene="B")
    bench.wait_state("media", "own")
    assert_playing(bench)

    bench.ws.set_current_program_scene("B")
    bench.wait_state("media", "own_blocked")
    bench.warm = True  # the scene change is a re-activation, and the fade is still running
    assert_blocked(bench)

    bench.ws.set_current_program_scene("bench")
    bench.wait_state("media", "own")
    bench.warm = True
    assert_playing(bench)


def test_conflict_capture_repointed(bench, slow_tick):
    """Pointing the capture at another device ends the conflict and pointing it back restores it, both by the update
    signal (R14)."""
    bench.set_monitoring_device("Monitor", "mon")
    own_source(bench)
    add_capture(bench, "feedback", "mon.monitor")
    bench.wait_state("media", "own_blocked")

    bench.ws.set_input_settings("feedback", {"device_id": "mon2.monitor"}, True)
    bench.wait_state("media", "own")
    assert_playing(bench)

    bench.ws.set_input_settings("feedback", {"device_id": "mon.monitor"}, True)
    bench.wait_state("media", "own_blocked")
    assert_blocked(bench)


def test_conflict_new_capture(bench):
    """A matching capture created while OWN plays must silence it. The creation has no trigger of its own that reaches
    the plugin before the capture is active, so the tick is the expected path (polled)."""
    own_source(bench)
    bench.wait_state("media", "own")
    assert_playing(bench)
    add_capture(bench, "feedback", "default")
    bench.wait_state("media", "own_blocked")
    assert_blocked(bench)


def test_monitoring_device_change(bench):
    """Moving the monitoring device off the captured one ends the conflict at once, the playback follows to the new
    device, and the capture, hidden while it matched, becomes a listed row (R25, R14)."""
    bench.set_monitoring_device("Monitor", "mon")
    own_source(bench)
    add_capture(bench, "feedback", "mon.monitor")
    bench.wait_state("media", "own_blocked")
    assert "feedback" not in source_names(bench)

    assert bench.set_monitoring_device("Monitor2", "mon2") == {"ok": True}
    bench.wait_state("media", "own")
    assert bench.state()["device"]["id"] == "mon2"
    assert_playing(bench, sink="mon2")
    mon, _ = measure_tracks(bench, sink="mon")
    assert mon < SILENT, f"the old device still gets {mon:.2f} dB"
    wait_until(lambda: "feedback" in source_names(bench), what="the capture listed")


def test_unrouted_unheard(bench):
    """A browser source without "Control audio via OBS" is silent in OBS; the dock warns about it only while no capture
    would record it (R53): a live capture of anything hides the warning, a muted one brings it back, and routing the
    source ends the problem."""
    bench.set_monitoring_device("Monitor", "mon")  # explicit, so that a capture of mon2 is no conflict
    bench.ws.create_input("bench", "page", "browser_source",
                          {"is_local_file": True, "local_file": f"{obsbench.ASSETS}/browser.html",
                           "reroute_audio": False, "width": 320, "height": 240}, True)
    bench.wait_state("page", "needs_setup")
    wait_until(lambda: bench.state()["unrouted_unheard"], what="the warning with no capture at all")
    add_capture(bench, "desktop", "mon2.monitor")  # live, and not the monitoring device: no conflict
    wait_until(lambda: bench.state()["unrouted_unheard"] is False, what="no warning with a live capture")
    assert conflict(bench)["active"] is False

    bench.ws.set_input_mute("desktop", True)
    wait_until(lambda: bench.state()["unrouted_unheard"], what="the warning with the capture muted")

    bench.ws.set_input_settings("page", {"reroute_audio": True}, True)
    wait_until(lambda: bench.state()["unrouted_unheard"] is False, what="no warning once the source is routed")
    assert bench.source_state("page") != "needs_setup"


def test_arm_during_conflict(bench, slow_tick):
    """Switching the ear on while the conflict lasts is accepted and plays nothing; when the conflict ends the level
    appears without another request (R31)."""
    bench.add_media()
    bench.wait_state("media", "off")
    add_capture(bench, "feedback", "default")
    wait_until(lambda: conflict(bench)["active"], what="the conflict")

    set_own(bench)
    assert bench.source_state("media") == "own_blocked"
    assert_blocked(bench)

    bench.ws.set_input_mute("feedback", True)
    bench.wait_state("media", "own")
    assert_playing(bench)
