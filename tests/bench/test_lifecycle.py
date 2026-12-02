"""Lifecycle: OBS exit, scene collection switches, the monitoring sink going away (R20, R23, R27)."""
import subprocess

import pytest

from lib import obsbench
from lib.obsbench import leak_count, log, wait_until
from saved import assert_level, play_own, row, wait_saved


def test_clean_exit(bench):
    """R23: OBS quit during playback releases every twin exactly once, clears every source and leaks no more than
    OBS does without the plugin."""
    play_own(bench, "media", db=-10)
    assert_level(bench, -10)  # playing, not merely listed
    bench.add_media("second")
    assert bench.bench_req("monitor_set_source", {"source": "second", "state": "own", "db": -20})["ok"]
    bench.wait_state("second", "own")

    assert bench.stop_obs() == 0
    text = log()
    assert text.count("twin created") >= 2
    assert text.count("twin created") == text.count("twin released")
    assert "Not all sources were cleared" not in text
    assert "taps still registered" not in text
    assert "[jeetbot] unloaded" in text
    assert leak_count(text) == bench.baseline_leaks()
    bench.restart_obs()


def _current_collection(bench):
    return bench.ws.get_scene_collection_list().current_scene_collection_name


def _switch_to(bench, name, source=None):
    bench.ws.set_current_scene_collection(name)
    wait_until(lambda: _current_collection(bench) == name, what=f"collection {name}")
    if source:
        bench.wait_state(source, "own")


def _switch_scenario(bench, own):
    """Ten round trips between the collection `bench` and a new one, a looped source in each; with `own` both are in
    OWN and every switch waits for the row to come back from the new collection. Ends on `bench`."""
    bench.add_media("media")
    bench.mute_others("media")
    if own:
        play_own(bench, "media", db=-10, add=False)
    bench.ws.create_scene_collection("other")  # creates it and switches to it
    wait_until(lambda: _current_collection(bench) == "other", what="collection other")
    scene = bench.ws.get_scene_list().scenes[0]["sceneName"]
    bench.add_media("other_media", scene=scene)
    bench.mute_others("other_media")
    if own:
        assert bench.bench_req("monitor_set_source", {"source": "other_media", "state": "own", "db": -20})["ok"]
        bench.wait_state("other_media", "own")
    for i in range(10):
        _switch_to(bench, "bench", "media" if own else None)
        _switch_to(bench, "other", "other_media" if own else None)
        if own:
            assert row(bench, "media") is None and row(bench, "other_media")["db"] == pytest.approx(-20, abs=0.05), i
    _switch_to(bench, "bench", "media" if own else None)


def test_collection_switch_x10(bench):
    """R20: ten switches between two collections that each hold a source in OWN: every tap is torn down at the
    switch and rebuilt from the new collection, no reference to a source outlives it (OBS would disable saving, and
    the log would say sources were not cleared), saving still works at the end, and the leak count at exit equals
    that of the same switches without the plugin (OBS leaks a little on each switch by itself)."""
    bench.stop_obs()
    bench.reset_config()
    bench.restart_obs(env={"JBB_NO_PLUGIN": "1"})
    _switch_scenario(bench, own=False)
    assert bench.stop_obs() == 0
    expected = leak_count(log())
    assert expected is not None

    bench.reset_config()
    bench.restart_obs()
    _switch_scenario(bench, own=True)
    assert_level(bench, -10)
    assert bench.bench_req("monitor_set_source", {"source": "media", "db": -25})["ok"]
    wait_saved("media", lambda s: abs(s["db"] + 25) < 0.05, "a save after the switches (saving not disabled)")
    assert bench.stop_obs() == 0
    text = log()
    assert "Not all sources were cleared" not in text
    assert text.count("twin created") >= 20
    assert text.count("twin created") == text.count("twin released")
    assert leak_count(text) == expected, "more leaks than OBS has by itself with the same switches"
    bench.reset_config()
    bench.restart_obs()


def _null_sink_module(name):
    out = subprocess.run(["pactl", "list", "short", "modules"], capture_output=True, text=True, check=True).stdout
    for ln in out.splitlines():
        cols = ln.split("\t")
        if len(cols) > 2 and cols[1] == "module-null-sink" and f"sink_name={name} " in cols[2] + " ":
            return cols[0]
    raise AssertionError(f"no null sink {name}")


def test_sink_lost_and_back(bench):
    """R27 as far as Pulse shows it: the monitoring sink goes away and comes back; OBS and the row survive, and one
    resync after that plays the source again at its level."""
    play_own(bench, db=-10)
    assert_level(bench, -10)
    module = _null_sink_module("mon")
    subprocess.run(["pactl", "unload-module", module], check=True)
    try:
        wait_until(lambda: "mon" not in subprocess.run(["pactl", "list", "short", "sinks"], capture_output=True,
                                                       text=True).stdout.split(), what="the sink gone")
        assert bench.ws.get_version().obs_version  # OBS answers
        assert row(bench, "media")["state"] == "own"
    finally:
        subprocess.run(["pactl", "load-module", "module-null-sink", "sink_name=mon", "rate=48000", "channels=2",
                        "sink_properties=device.description=Monitor"], check=True)
        subprocess.run(["pactl", "set-default-sink", "mon"], check=True)

    assert bench.resync()["ok"]
    bench.wait_state("media", "own")
    bench.warm = True
    wait_until(lambda: abs(bench.measure()[0] - (obsbench.REF_DB - 10)) <= obsbench.TOL, ceiling=60,
               what="the level back after the sink returned")
