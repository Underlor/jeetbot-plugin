"""Removal of a source that plays in own, three routes, twenty rounds each (R17, R45). Each round ends with the twin
released exactly once and the row gone; the shared log asserts of the fixture close every test."""
import pytest

from lib.obsbench import REF_DB, log_count, sink_inputs, wait_until

ROUNDS = 20
LEVEL = -10


def twin_stream(name):
    return f"{name} (Jeetbot)" in [s["name"] for s in sink_inputs()]


def play_in_own(bench, name, check_level):
    """Puts the source in own and waits until its twin plays (`check_level`: at the own level, measured). The row is
    listed after the creation has been reconciled, so the request is repeated until the product accepts it."""
    wait_until(lambda: bench.set_own(name, LEVEL)["ok"], interval=0.05, what=f"{name} listed")
    bench.wait_state(name, "own")
    wait_until(lambda: twin_stream(name), interval=0.05, what=f"the twin of {name} playing")
    if check_level:
        bench.wait_monitor(REF_DB + LEVEL)


def assert_gone(bench, name):
    """The twin was created and released once, the row is gone and nothing reaches the monitor any more."""
    twin = f'"{name} (Jeetbot)"'
    wait_until(lambda: log_count(f"twin released {twin}") == 1, interval=0.05, what=f"twin released {twin}")
    assert log_count(f"twin created {twin}") == 1
    wait_until(lambda: bench.row(name) is None, interval=0.05, what=f"the row of {name} gone")
    bench.wait_silent()


def remove_input(bench, i):
    name = f"rm{i}"
    bench.add_media(name)
    play_in_own(bench, name, i == 0)
    bench.ws.remove_input(name)
    return name


def remove_scene_item(bench, i):
    name = f"rm{i}"
    item = bench.add_media(name).scene_item_id
    play_in_own(bench, name, i == 0)
    bench.ws.remove_scene_item("bench", item)
    return name


def remove_scene(bench, i):
    name, scene = f"rm{i}", f"scene{i}"
    bench.ws.create_scene(scene)
    bench.add_media(name, scene)
    bench.ws.set_current_program_scene(scene)
    play_in_own(bench, name, i == 0)
    bench.ws.remove_scene(scene)  # OBS goes back to the first scene and the source dies with its scene
    return name


ROUTES = {"RemoveInput": remove_input, "RemoveSceneItem": remove_scene_item, "RemoveScene": remove_scene}


@pytest.mark.parametrize("route", list(ROUTES))
def test_remove_while_playing_x20(bench, request, route):
    """R17, R45: a source removed while it plays in own releases its twin once and goes from the list, whichever way
    OBS removes it. RemoveInput: only the remove handler (which clears the forward flag) and the posted reconcile or the
    destroy can release the twin, so under a stretched tick it must still happen and the monitor must go silent.
    RemoveSceneItem: no remove signal, the twin goes in the destroy. RemoveScene: the source dies with its scene."""
    if route == "RemoveInput":
        request.getfixturevalue("slow_tick")
    bench.mute_others("")
    for i in range(ROUNDS):
        name = ROUTES[route](bench, i)
        assert_gone(bench, name)
    assert bench.ws.get_version().obs_version  # OBS answers
    assert [s["name"] for s in bench.state()["sources"] if s["name"].startswith("rm")] == []
