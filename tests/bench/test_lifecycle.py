"""Lifecycle: OBS exit, scene collection switches and reloads, the monitoring sink going away (R20, R23, R27, R55)."""
import json
import subprocess
import threading
import time

import pytest
from obsws_python.error import OBSSDKRequestError

from lib import obsbench
from lib.obsbench import REF_DB, SEED, leak_count, log, log_count, wait_until
from saved import assert_level, play_own, wait_saved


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
            assert bench.row("media") is None and bench.row("other_media")["db"] == pytest.approx(-20, abs=0.05), i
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


def _xdo(*args):
    return subprocess.run(["xdotool", *args], capture_output=True, text=True).stdout.strip()


COLLECTION_DIALOGS = {1: "Add Scene Collection", 2: "Rename Scene Collection"}  # the bench runs OBS in en-US


def _open_collection_dialog(item, name):
    """Scene Collection > Duplicate... (item 1) or Rename... (item 2) in OBS's main window, through the keyboard, with
    `name` typed into the dialog and not yet confirmed. obs-websocket has no request for either."""
    main = wait_until(lambda: _xdo("search", "--onlyvisible", "--name", "^OBS "), what="OBS's main window").split()[0]
    _xdo("windowfocus", "--sync", main)
    _xdo("key", "alt+s")  # the menu opens with its first item, New..., highlighted
    time.sleep(0.5)
    _xdo("key", *["Down"] * item, "Return")
    title = COLLECTION_DIALOGS[item]
    dialog = wait_until(lambda: _xdo("search", "--onlyvisible", "--name", f"^{title}$"), what=title).split()[0]
    _xdo("windowfocus", "--sync", dialog)
    _xdo("key", "ctrl+a")  # Rename... fills in the current name
    _xdo("type", "--delay", "20", name)


HOLD_MS = 60_000  # a pause point held until the test sets it back to 0
KEEP_RELEASED = 'twin released "keep (Jeetbot)"'
WINDOW = ("bench pause destroy_detach begin", "bench pause source_remove end", KEEP_RELEASED,
          "bench pause destroy_detach end")


def _window_order(first_line):
    """The lines of WINDOW in the order of their first occurrence in the log after line `first_line`."""
    seen = []
    for ln in log().splitlines()[first_line:]:
        for mark in WINDOW:
            if mark in ln and mark not in seen:
                seen.append(mark)
    return seen


def _hold(bench, point, ms=HOLD_MS):
    assert bench.pause(point, ms) == {"ok": True}


def _begun(point, before):
    wait_until(lambda: log_count(f"bench pause {point} begin") > before, interval=0.01, what=f"the pause {point}")


def _assert_answers(bench, collection):
    try:  # GetInputList enumerates the sources under the lock that OBS holds while it removes them
        bench.new_client(timeout=10).get_input_list()
    except Exception as e:  # noqa: BLE001 - a timeout or a dropped connection: OBS does not answer
        raise AssertionError(f"GetInputList unanswered during the reload into {collection}: {e!r}") from None


def _item_id(bench, scene, source):
    """The id of `source`'s item in `scene`, once a reload has brought the scene back."""
    def find():
        try:
            return bench.ws.get_scene_item_id(scene, source).scene_item_id
        except OBSSDKRequestError:  # the collection is still loading
            return None
    return wait_until(find, what=f"{source} in {scene}")


def _reload_while_destroying(bench, item, collection, gone):
    """Confirms Duplicate... (item 1) or Rename... (item 2) into `collection` while the destroy of `gone`, a source in
    own, is in our handler at the worst moment. OBS removes the scene (the only one) and then the inputs, the inputs
    under its sources lock. Our hooks hold the destroy at the entry of our handler, then OBS's UI thread right after
    our remove handler of the scene, then let the destroy go on until it sleeps before the twin release, which needs
    that lock, and only then let OBS remove the inputs. OBS must get to its cleanup (the twin of keep released)
    while the destroy still sleeps, answer, and bring keep back in own."""
    begins = {p: log_count(f"bench pause {p} begin") for p in ("source_destroy", "source_remove", "destroy_detach")}
    keep_released = log_count(KEEP_RELEASED)
    first_line = len(log().splitlines())
    scene = bench.ws.get_current_program_scene().scene_name
    _hold(bench, "source_destroy")
    # removing the only scene item drops the last reference without a remove signal, so no reconcile of ours
    # releases the twin first: the destroy finds it
    bench.ws.remove_scene_item(scene, _item_id(bench, scene, gone))
    _begun("source_destroy", begins["source_destroy"])
    _open_collection_dialog(item, collection)
    _hold(bench, "source_remove")
    _hold(bench, "destroy_detach")
    _xdo("key", "Return")
    _begun("source_remove", begins["source_remove"])  # OBS's UI thread, between its scene loop and its input loop
    _hold(bench, "source_destroy", 0)
    _begun("destroy_detach", begins["destroy_detach"])
    _hold(bench, "source_remove", 0)
    try:
        wait_until(lambda: log_count(KEEP_RELEASED) > keep_released, ceiling=10,
                   what="OBS's cleanup (the twin of keep released) while the destroy sleeps")
    finally:
        _hold(bench, "destroy_detach", 0)
        _assert_answers(bench, collection)
    wait_until(lambda: "bench pause destroy_detach end" in _window_order(first_line), what="the destroy going on")
    assert _window_order(first_line) == list(WINDOW), _window_order(first_line)
    wait_until(lambda: _current_collection(bench) == collection, what=f"collection {collection}")
    bench.wait_state("keep", "own")
    assert bench.row(gone) is None


def _start_with_aux(bench, env=None):
    """OBS on the seeded collection plus a global audio device as Mic/Aux: "aux", a capture of the idle sink mon2.
    No other collection is left, so the names the reloads use are free."""
    if obsbench.obs_running():
        bench.stop_obs()
    bench.reset_config()
    with open(SEED) as f:
        collection = json.load(f)
    collection["AuxAudioDevice1"] = {"id": "pulse_input_capture", "versioned_id": "pulse_input_capture",
                                     "name": "aux", "settings": {"device_id": "mon2.monitor"}}
    bench.seed_collection(collection, name="bench", env=env)


def _monitoring_on_while_ui_asleep(bench, name):
    """Turns OBS's own monitoring on for `name` while OBS's UI thread sleeps in a pass of ours. libobs emits
    audio_monitoring before it stores the new type, so the pass our handler posts then runs after the store."""
    assert bench.pause("reconcile_apply", 500) == {"ok": True}
    begins = log_count("bench pause reconcile_apply begin")
    other = bench.new_client()
    sender = threading.Thread(target=lambda: bench.bench_req(
        "monitor_set_source", {"source": "keep", "db": -10}, client=other))  # a pass that changes nothing
    sender.start()
    try:
        wait_until(lambda: log_count("bench pause reconcile_apply begin") > begins, interval=0.01,
                   what="a pass of ours asleep on the UI thread")
        ends = log_count("bench pause reconcile_apply end")
        bench.ws.set_input_audio_monitor_type(name, "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
        assert log_count("bench pause reconcile_apply end") == ends, "the UI thread woke before the type was stored"
    finally:
        bench.pause("reconcile_apply", 0)
        sender.join()


def _reload_scenario(bench, own):
    """Sources keep (shown), gone1 and gone2 (hidden: no mixer entry keeps them alive), all in own with `own`, and
    aux in own too; the collection is duplicated into "dup" while gone1 is destroyed, then renamed to "renamed"
    while gone2 is."""
    bench.mute_others("")
    if own:
        bench.set_tick(600_000)  # no reconcile by the tick releases a twin first, or connects a handler late
        wait_until(lambda: bench.set_own("aux", -10)["ok"], interval=0.05, what="aux listed")
        bench.wait_state("aux", "own")
    scene = bench.ws.get_current_program_scene().scene_name
    for name in ("keep", "gone1", "gone2"):
        item = bench.add_media(name).scene_item_id
        if name != "keep":
            bench.ws.set_scene_item_enabled(scene, item, False)
        if own:
            wait_until(lambda: bench.set_own(name, -10)["ok"], interval=0.05, what=f"{name} listed")
            bench.wait_state(name, "own")
    for item, collection, gone in ((1, "dup", "gone1"), (2, "renamed", "gone2")):
        if own:
            _reload_while_destroying(bench, item, collection, gone)
            continue
        bench.ws.remove_scene_item(scene, _item_id(bench, scene, gone))
        _open_collection_dialog(item, collection)
        _xdo("key", "Return")
        wait_until(lambda: _current_collection(bench) == collection, what=f"collection {collection}")


def test_collection_duplicate_and_rename_while_destroying(bench):
    """R55: a scene collection duplicated, then renamed, through OBS's menu while sources are in own. OBS reloads the
    collection without telling plugins first, so the twins are still attached when it removes every scene and then
    every input, the inputs inside an enumeration that holds its sources lock. Each time a source in own is destroyed
    on libobs's destruction thread, and our destroy handler is held so that it sleeps before the twin release (which
    needs that lock) exactly while OBS removes the inputs: a handler of ours that waited there for another one would
    hang OBS. OBS must finish each reload and answer, keep comes back in own and plays at its level, no source
    outlives the clearing, and the leak count at exit equals that of the same reloads without the plugin."""
    _start_with_aux(bench, env={"JBB_NO_PLUGIN": "1"})
    _reload_scenario(bench, own=False)
    assert bench.stop_obs() == 0
    expected = leak_count(log())
    assert expected is not None

    _start_with_aux(bench)
    try:
        _reload_scenario(bench, own=True)
    finally:
        for point in ("source_destroy", "source_remove", "destroy_detach"):
            bench.pause(point, 0)
    # aux died when OBS let go of the global devices, and its destroy reached us after the cleanup, so the
    # renamed collection brought it back under the uuid of an entry we still had: OBS's own monitoring turned
    # on for the new object must still take the row to stock at once, not at the next tick
    bench.wait_state("aux", "own")
    _monitoring_on_while_ui_asleep(bench, "aux")
    bench.wait_state("aux", "stock")
    bench.set_tick(2000)
    bench.wait_monitor(REF_DB - 10)
    assert bench.stop_obs() == 0
    text = log()
    assert "Not all sources were cleared" not in text
    assert text.count("twin created") == text.count("twin released")
    assert leak_count(text) == expected, "more leaks than OBS has by itself with the same reloads"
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
        assert bench.row("media")["state"] == "own"
    finally:
        subprocess.run(["pactl", "load-module", "module-null-sink", "sink_name=mon", "rate=48000", "channels=2",
                        "sink_properties=device.description=Monitor"], check=True)
        subprocess.run(["pactl", "set-default-sink", "mon"], check=True)

    assert bench.resync()["ok"]
    bench.wait_state("media", "own")
    bench.warm = True
    wait_until(lambda: abs(bench.measure()[0] - (obsbench.REF_DB - 10)) <= obsbench.TOL, ceiling=60,
               what="the level back after the sink returned")
