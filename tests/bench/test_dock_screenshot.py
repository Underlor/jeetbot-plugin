"""The dock in each state, saved as PNGs under /tmp/shots for a person to look at (no pixel assert). Needs the
bench interface for the states that only the dock can set: the own level, the pause, the hint."""
import configparser
import os
import subprocess
import time

import pytest

from lib.obsbench import ASSETS, CONFIG, SEED, wait_until

SHOTS = "/tmp/shots"
LANGS = ["en-US", "ru-RU"]


def set_language(lang):
    """OBS 31 and newer read the language from global.ini, older ones from user.ini; both are set."""
    for name in ("global.ini", "user.ini"):
        path = f"{CONFIG}/{name}"
        cp = configparser.ConfigParser(interpolation=None)
        cp.optionxform = str
        cp.read(path)
        if not cp.has_section("General"):
            cp.add_section("General")
        cp.set("General", "Language", lang)
        with open(path, "w") as f:
            cp.write(f, space_around_delimiters=False)


def xdo(*args):
    return subprocess.run(["xdotool", *args], capture_output=True, text=True).stdout.strip()


def dock_window():
    for wid in xdo("search", "--onlyvisible", "--name", "^(Volume for me|Громкость для меня)$").split():
        g = dict(kv.split("=") for kv in xdo("getwindowgeometry", "--shell", wid).split())
        if int(g["WIDTH"]) > 100:
            return wid, g
    return None


def dock_geometry():
    """(x, y, w, h) of the floating dock window, None while it is not on the screen."""
    found = dock_window()
    if not found:
        return None
    g = found[1]
    return int(g["X"]), int(g["Y"]), int(g["WIDTH"]), int(g["HEIGHT"])


def shot(bench, name, lang):
    """PNG of the dock window alone."""
    wait_until(dock_window, ceiling=20, what="the dock window")
    xdo("windowsize", dock_window()[0], "360", "520")  # no window manager here: the window is ours to size
    time.sleep(1.5)  # the redraw is posted to the UI thread
    wait_until(dock_geometry, ceiling=20, what="the dock window")
    x, y, w, h = dock_geometry()
    path = f"{SHOTS}/dock-{lang}-{name}.png"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "x11grab", "-i", os.environ.get("DISPLAY", ":99"),
                    "-vf", f"crop={w}:{h}:{x}:{y}", "-frames:v", "1", path], check=True)
    return path


def have_bench_interface(bench):
    try:
        bench.state()
        return True
    except Exception:  # noqa: BLE001 - the vendor is not registered: a build without the test interface
        return False


def add_capture(bench, name="Desktop Audio"):
    """Output capture of the monitoring device: the default OBS setup, which is a conflict."""
    bench.ws.create_input("bench", name, "pulse_output_capture", {"device_id": "mon.monitor"}, True)
    bench.ws.set_input_mute(name, False)


@pytest.mark.parametrize("lang", LANGS)
def test_dock_screenshot(bench, lang):
    bench.stop_obs()  # OBS writes global.ini on exit: the language is set while it is not running
    set_language(lang)
    bench.restart_obs()
    ws = bench.ws
    interface = have_bench_interface(bench)

    bench.add_media("Music")
    bench.add_media("Intro")
    bench.add_media("Alerts")
    ws.set_input_audio_monitor_type("Music", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    ws.set_input_volume("Music", vol_db=-6.0)
    for name in ("Chat", "Subscription alerts"):
        ws.create_input("bench", name, "browser_source",
                        {"is_local_file": True, "local_file": f"{ASSETS}/browser.html", "reroute_audio": False,
                         "width": 320, "height": 240}, True)
    time.sleep(3)
    shot(bench, "stock-off-needs", lang)

    add_capture(bench)
    time.sleep(4)  # the conflict is found by a trigger at once; the tick is the backstop
    shot(bench, "banner", lang)

    if interface:
        bench.bench_req("monitor_set_source", {"source": "Intro", "state": "own", "db": -18.0})
        bench.bench_req("monitor_set_source", {"source": "Alerts", "state": "own", "db": -30.0, "muted": True})
        time.sleep(2)
        shot(bench, "banner-own-blocked", lang)
    ws.set_input_mute("Desktop Audio", True)  # no live capture: the conflict ends, the summary line warns
    time.sleep(3)
    shot(bench, "own-and-warning", lang)

    click_summary()
    shot(bench, "needs-expanded", lang)


def click_summary():
    """Click the summary line of the block: the bottom edge of the dock when the block is collapsed."""
    x, y, w, h = wait_until(dock_geometry, ceiling=20, what="the dock window")
    xdo("mousemove", str(x + 40), str(y + h - 14), "click", "1")
    time.sleep(1)
