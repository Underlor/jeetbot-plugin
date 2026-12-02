"""The scene collection file on disk, as the lifecycle tests read and edit it, and the small setups they share."""
import json

from lib.obsbench import CONFIG, REF_DB, TOL, wait_until

COLLECTION = f"{CONFIG}/basic/scenes/bench.json"


def read_collection(path=COLLECTION):
    """The collection file as a dict; None while it is missing or being replaced."""
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def saved_source(name, path=COLLECTION):
    data = read_collection(path)
    if not data:
        return None
    return next((s for s in data["sources"] if s["name"] == name), None)


def saved_settings(name, path=COLLECTION):
    """The `jeetbot_monitor` object saved with the source `name`; None if there is none."""
    src = saved_source(name, path)
    return (src or {}).get("private_settings", {}).get("jeetbot_monitor")


def wait_saved(name, pred, what, ceiling=30):
    """Polls the collection file until pred(saved settings of `name`) holds -> those settings. Nothing is saved only
    on exit, so the file shows a change while OBS runs; the ceiling only ends a test in which it never does."""
    def check():
        s = saved_settings(name)
        return s if s is not None and pred(s) else None
    return wait_until(check, ceiling=ceiling, interval=0.25, what=what)


def edit_collection(fn, path=COLLECTION):
    """Edits the collection file while OBS is not running: fn(data) changes the dict in place."""
    with open(path) as f:
        data = json.load(f)
    fn(data)
    with open(path, "w") as f:
        json.dump(data, f)


def play_own(bench, name="media", db=-10.0, add=True):
    """A looped sine in OWN at `db`, the only source heard."""
    if add:
        bench.add_media(name)
    bench.mute_others(name)
    bench.wait_state(name, "off")
    r = bench.bench_req("monitor_set_source", {"source": name, "state": "own", "db": db})
    assert r["ok"], r
    bench.wait_state(name, "own")


def row(bench, name):
    return next((s for s in bench.state()["sources"] if s["name"] == name), None)


def assert_level(bench, own_db, fader_db=0.0):
    """Monitor at reference + own level, recording at reference + fader (R2, R4)."""
    mon, rec = bench.measure()
    assert abs(mon - (REF_DB + own_db)) <= TOL, f"monitor {mon:.2f} dB, expected {REF_DB + own_db:.2f}"
    assert abs(rec - (REF_DB + fader_db)) <= TOL, f"recording {rec:.2f} dB, expected {REF_DB + fader_db:.2f}"
