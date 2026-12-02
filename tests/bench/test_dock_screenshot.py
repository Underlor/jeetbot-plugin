"""The dock in each state, saved as PNGs under /tmp/shots for a person to look at (no pixel assert). Needs the
bench interface for the states that only the dock can set: the own level, the pause, the hint."""
import configparser
import os
import subprocess
import time

import pytest

from lib.obsbench import ASSETS, CONFIG, wait_until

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
    for wid in xdo("search", "--onlyvisible", "--name", ".+").split():
        if xdo("getwindowname", wid) not in ("Volume for me", "Громкость для меня"):
            continue  # the pattern is matched in a C locale, so the title itself is compared here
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
    xdo("windowsize", dock_window()[0], "360", "760")  # no window manager here: the window is ours to size
    time.sleep(1.5)  # the redraw is posted to the UI thread
    wait_until(dock_geometry, ceiling=20, what="the dock window")
    x, y, w, h = dock_geometry()
    path = f"{SHOTS}/dock-{lang}-{name}.png"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "x11grab", "-i", os.environ.get("DISPLAY", ":99"),
                    "-vf", f"crop={w}:{h}:{x}:{y}", "-frames:v", "1", path], check=True)
    return path


def add_capture(bench, name, device):
    """Unmuted output capture of `device` (the monitoring device itself is the default OBS setup: a conflict)."""
    if any(i["inputName"] == name for i in bench.ws.get_input_list().inputs):
        # OBS 31 re-adds its own "Desktop Audio" (the seed has it muted): point that one at `device`
        bench.ws.set_input_settings(name, {"device_id": device}, True)
    else:
        bench.ws.create_input("bench", name, "pulse_output_capture", {"device_id": device}, True)
    bench.ws.set_input_mute(name, False)


def set_source(bench, source, **fields):
    r = bench.bench_req("monitor_set_source", dict(source=source, **fields))
    assert r["ok"], r


def build_sources(bench):
    """Stock, Off, own, own muted, monitor only (31 and 32), the Audio Monitor hint where the filter exists, and two
    browser sources without "Control audio via OBS"."""
    ws = bench.ws
    for name in ("Music", "Intro", "Voice", "Alerts", "Solo"):
        bench.add_media(name)
    ws.set_input_audio_monitor_type("Music", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    ws.set_input_volume("Music", vol_db=-6.0)
    if os.environ.get("BENCH_OBS_SERIES") in ("31", "32"):
        ws.set_input_audio_monitor_type("Solo", "OBS_MONITORING_TYPE_MONITOR_ONLY")
    for name in ("Chat", "Subscription alerts"):
        ws.create_input("bench", name, "browser_source",
                        {"is_local_file": True, "local_file": f"{ASSETS}/browser.html", "reroute_audio": False,
                         "width": 320, "height": 240}, True)
    wait_until(lambda: bench.source_state("Chat") == "needs_setup", what="Chat needs setup")
    set_source(bench, "Voice", state="own", db=-18.0)
    set_source(bench, "Alerts", state="own", db=-30.0)
    set_source(bench, "Alerts", muted=True)
    try:  # the filter of Audio Monitor, when that plugin is installed in the image
        ws.create_source_filter("Music", "am", "audio_monitor", {})
    except Exception:  # noqa: BLE001 - no such filter kind here: the hint is not shot
        pass


@pytest.mark.parametrize("lang,full", [("ru-RU", True), ("en-US", False)])
def test_dock_screenshot(bench, lang, full):
    bench.stop_obs()  # OBS writes global.ini on exit: the language is set while it is not running
    set_language(lang)
    bench.restart_obs()
    ws = bench.ws
    bench.set_monitoring_device("Monitor", "mon")  # explicit, so that only a capture of "mon" matches it
    build_sources(bench)
    time.sleep(3)
    if full:
        shot(bench, "states-warning", lang)  # no capture is live: the summary line warns (R53)
        add_capture(bench, "Other output", "mon2.monitor")  # a live capture of another device: no conflict
        time.sleep(3)
        shot(bench, "states-plain", lang)
    add_capture(bench, "Desktop Audio", "mon.monitor")
    wait_until(lambda: bench.state()["conflict"]["active"], what="the conflict")
    time.sleep(3)
    shot(bench, "banner", lang)  # the block of browser sources without audio control, collapsed (R52)
    if full:
        click_summary()
        shot(bench, "banner-needs-expanded", lang)  # the same block expanded by the click, one row each (R52)
        ws.set_input_mute("Desktop Audio", True)  # the conflict ends: own rows play again
        time.sleep(3)
        shot(bench, "after-conflict", lang)


def click_summary():
    """Click the summary line of the block: the bottom edge of the dock when the block is collapsed."""
    x, y, w, h = wait_until(dock_geometry, ceiling=20, what="the dock window")
    xdo("mousemove", str(x + 40), str(y + h - 14), "click", "1")
    time.sleep(1)
