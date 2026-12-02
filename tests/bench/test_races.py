"""Teardown against everything else that uses a tap (R45): sources are created and removed while the refresh button, level
changes and OBS's own monitoring hit them. Nothing may be used after its release, every twin is released exactly once,
and a source that stays in own plays at its level afterwards.

OBS does not serialise monitoring changes on one source: two threads setting it at once crash OBS itself. So the level
changes (which make the plugin switch the source's monitoring) go to the even race sources and OBS's own monitoring
requests to the odd ones; no source has two writers."""
import threading

from obsws_python.error import OBSSDKRequestError

from lib.obsbench import REF_DB, log_count, wait_until

ROUNDS = 200
LEVEL = -10


def test_teardown_races(bench):
    """R45: four threads against one OBS for 200 rounds. A creates a source in own and removes it (RemoveInput and
    RemoveSceneItem alternately); B refreshes (monitor_resync); C changes the level; D switches OBS's monitoring of the
    source on and off. The two pauses keep open the windows between "tap looked up" and "tap used" so that removals land
    inside them: in the apply step of a reconcile (the removal comes while a strong ref is held, so the late calls must
    meet a live twin and the posted reconcile must still release it) and in the refresh (the destruction runs under the
    sleeping refresh). A used-after-release shows as a crash or a hang of OBS; a leaked or doubly released twin as the
    log asserts. A second source that stays in own the whole time, and is hit by every refresh, plays at its level after
    the last round: a refresh must not leave the forward flag cleared."""
    bench.mute_others("")
    bench.add_media("keeper")
    assert bench.set_own("keeper", LEVEL)["ok"]
    bench.wait_state("keeper", "own")
    bench.wait_monitor(REF_DB + LEVEL)
    assert bench.pause("resync", 50) == {"ok": True}
    assert bench.pause("reconcile_apply", 20) == {"ok": True}

    done = threading.Event()
    current = {"name": None}
    errors = []

    def guarded(fn):
        def run():
            try:
                fn(bench.new_client())
            except Exception as e:  # noqa: BLE001 - whatever stops a thread is the test's failure
                errors.append(repr(e))
                done.set()
        return threading.Thread(target=run)

    def request(ws, name, data):
        try:
            bench.bench_req(name, data, client=ws)
        except OBSSDKRequestError:  # the source may be gone by now: that is the point
            pass

    def churn(ws):
        for i in range(ROUNDS):
            name = f"race{i}"
            item = bench.add_media(name, client=ws).scene_item_id
            wait_until(lambda: bench.set_own(name, LEVEL, client=ws)["ok"], interval=0.01, what=f"{name} listed")
            current["name"] = name
            if i % 2:
                ws.remove_scene_item("bench", item)
            else:
                ws.remove_input(name)
            current["name"] = None
        done.set()

    def resyncs(ws):
        while not done.is_set():
            request(ws, "monitor_resync", {})

    def levels(ws):
        n = 0
        while not done.is_set():
            n += 1
            name = current["name"]
            if name and int(name[4:]) % 2 == 0:
                request(ws, "monitor_set_source", {"source": name, "db": -30.0 + n % 25})

    def core_toggles(ws):
        while not done.is_set():
            name = current["name"]
            if not name or int(name[4:]) % 2 == 0:
                continue
            for kind in ("OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT", "OBS_MONITORING_TYPE_NONE"):
                try:
                    ws.set_input_audio_monitor_type(name, kind)
                except OBSSDKRequestError:
                    break

    threads = [guarded(f) for f in (churn, resyncs, levels, core_toggles)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    bench.pause("resync", 0)
    bench.pause("reconcile_apply", 0)
    assert not errors, errors

    assert bench.ws.get_version().obs_version  # OBS answers
    wait_until(lambda: [s["name"] for s in bench.state()["sources"] if s["name"].startswith("race")] == [],
               what="every race source gone")
    wait_until(lambda: log_count('twin released "race') == log_count('twin created "race'),
               what="every race twin released")
    bench.wait_state("keeper", "own")
    bench.wait_monitor(REF_DB + LEVEL)
