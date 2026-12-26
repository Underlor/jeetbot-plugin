"""The dock in each state, saved as PNGs under /tmp/shots for a person to look at (no pixel assert): the status band in
every routing state (R56, R57, R59-R66) and the list at the sizes the dock is drawn for (340x280 as OBS first shows it,
340x600, and 240x400 and 235x400 where every slider goes to a second line). The band's buttons are clicked with the mouse here, so
these tests also show that a click reaches the router. Needs the bench interface for the states that only the dock
can set: the own level, the pause, the hint."""
import configparser
import json
import os
import subprocess
import time

import pytest

from lib.mixer import mixer_setup
from lib.obsbench import ASSETS, CONFIG, PLUGIN_CONFIG, wait_until
from routing import add_capture as add_mixer_capture
from routing import monitor_on, route, route_ends, run_check

SHOTS = "/tmp/shots"
TITLE_H = 22  # the floating dock's own title bar (no window manager here)
BUTTONS_Y = 4 + 20 + 4 + 12  # the middle of the band's button row, under its padding and first row


def set_ini(name, section, key, value):
    """One setting of OBS's own file `name`. Only while OBS is closed: it writes the file on exit."""
    path = f"{CONFIG}/{name}"
    cp = configparser.ConfigParser(interpolation=None)
    cp.optionxform = str
    cp.read(path)
    if not cp.has_section(section):
        cp.add_section(section)
    cp.set(section, key, value)
    with open(path, "w") as f:
        cp.write(f, space_around_delimiters=False)


def set_language(lang):
    """OBS 31 and newer read the language from global.ini, older ones from user.ini; both are set."""
    for name in ("global.ini", "user.ini"):
        set_ini(name, "General", "Language", lang)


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


def size_dock(w=340, h=280):
    """The dock's area w x h, its title bar on top; no window manager here: the window is ours to size."""
    wait_until(dock_window, ceiling=20, what="the dock window")
    xdo("windowsize", dock_window()[0], str(w), str(h + TITLE_H))
    time.sleep(1.5)  # the redraw is posted to the UI thread
    return wait_until(dock_geometry, ceiling=20, what="the dock window")


def grab_window(wid, name, region=None):
    """PNG of one window (or of `region`, x y w h, of the screen) as it is now -> its path."""
    if region is None:
        g = dict(kv.split("=") for kv in xdo("getwindowgeometry", "--shell", wid).split())
        region = int(g["X"]), int(g["Y"]), int(g["WIDTH"]), int(g["HEIGHT"])
    x, y, w, h = region
    path = f"{SHOTS}/{name}.png"
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "x11grab", "-draw_mouse", "0", "-i", os.environ.get("DISPLAY", ":99"),
                    "-vf", f"crop={w}:{h}:{x}:{y}", "-frames:v", "1", path], check=True)
    return path


def grab(name, lang):
    """PNG of the dock window as it is now, not resized (for the states that last a second or two)."""
    wait_until(dock_geometry, ceiling=20, what="the dock window")
    return grab_window(dock_window()[0], f"dock-{lang}-{name}")


def shot(bench, name, lang, w=340, h=280):
    size_dock(w, h)
    return grab(name, lang)


def click_band(x_in_band):
    """A click on the band's button row, x_in_band px from the dock's left edge."""
    x, y, _w, _h = wait_until(dock_geometry, ceiling=20, what="the dock window")
    xdo("mousemove", str(x + x_in_band), str(y + TITLE_H + BUTTONS_Y), "click", "1")


def click_more():
    """The band's "⋯", at the right end of its first row."""
    x, y, w, _h = wait_until(dock_geometry, ceiling=20, what="the dock window")
    xdo("mousemove", str(x + w - 7 - 11), str(y + TITLE_H + 4 + 10), "click", "1")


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
    """Stock, Off, own, own muted, monitor only (31 and 32), the Audio Monitor sign where the filter exists (R50), a
    long name, and two browser sources without "Control audio via OBS" at the end of the list (R52)."""
    ws = bench.ws
    for name in ("Music", "Intro", "Voice", "Alerts", "Solo", "Сцена «Общение»: музыка на фоне без слов"):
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
    set_source(bench, "Intro", state="own", db=-12.0)
    try:  # the filter of Audio Monitor, when that plugin is installed in the image
        ws.create_source_filter("Music", "am", "audio_monitor", {})
    except Exception:  # noqa: BLE001 - no such filter kind here: the sign is not shot
        pass


def restart_in(bench, lang):
    bench.stop_obs()  # OBS writes global.ini on exit: the language is set while it is not running
    set_language(lang)
    bench.restart_obs()


@pytest.mark.parametrize("lang", ["ru-RU", "en-US"])
def test_dock_screenshot(bench, lang):
    """The list: rows in every state, the sources not connected at the end (R52; amber while no capture is live, R53),
    a leak with its paused rows and the doubled stock row (R31, R61, R65), the narrow layout."""
    restart_in(bench, lang)
    bench.set_monitoring_device("Monitor", "mon")  # explicit, so that only a capture of "mon" matches it
    time.sleep(2)
    shot(bench, "empty", lang)
    build_sources(bench)
    time.sleep(3)
    shot(bench, "first", lang)  # no capture is live: the head of the not connected sources is amber (R53)
    shot(bench, "first-tall", lang, 340, 600)
    shot(bench, "first-narrow", lang, 240, 400)
    add_capture(bench, "Other output", "mon2.monitor")  # a live capture of another device: no conflict
    time.sleep(3)
    shot(bench, "plain", lang)
    add_capture(bench, "Desktop Audio", "mon.monitor")
    wait_until(lambda: bench.state()["conflict"]["active"], what="the conflict")
    time.sleep(3)
    shot(bench, "leak", lang)  # the band of R61; own rows paused, the stock row warns (R65)
    shot(bench, "leak-narrow", lang, 240, 400)
    shot(bench, "leak-tall", lang, 340, 600)
    bench.ws.set_input_mute("Desktop Audio", True)  # the conflict ends: own rows play again
    time.sleep(3)
    shot(bench, "after-conflict", lang)


def routing_shot(bench, line, lang, name=None, w=340, h=280):
    wait_until(lambda: bench.state()["routing"] == line, what=f"the routing line {line}")
    shot(bench, f"band-{name or line}", lang, w, h)


@pytest.mark.parametrize("lang", ["ru-RU", "en-US"])  # en-US last: later tests read OBS's English dialog titles
def test_dock_band_screenshot(bench, lang):
    """The band in its states on the emulated mixer: not checked (R56), live and not checked (R57), the check that
    "Check and set up" starts by a click on the band, moved (R62) with the "⋯" menu open, device gone (R66), the leak
    that "Fix" fixes (R61), also while recording (at 340 and 235 px), a clean setup, "Check again" (R56) and the hint
    (R60)."""
    restart_in(bench, lang)
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_mixer_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.add_media("Music")
        assert bench.set_own("Music", -10) == {"ok": True}
        routing_shot(bench, "unchecked", lang, "unchecked-narrow", 240, 400)
        routing_shot(bench, "unchecked", lang)
        bench.ws.start_record()
        routing_shot(bench, "blocked", lang)
        os.remove(bench.stop_record())
        wait_until(lambda: bench.state()["blocked_by"] == "", what="no output")

        n = len(route_ends())
        click_band(7 + 20)  # "Check and set up": a check, then "Enable" when it finds a leak
        wait_until(lambda: bench.state()["routing"] == "checking", ceiling=10, what="the check from the click")
        time.sleep(1)
        grab("band-checking", lang)
        wait_until(lambda: len(route_ends()) > n, ceiling=60, what="the end of Enable")
        assert route_ends()[-1] == "routed"
        routing_shot(bench, "routed", lang)
        click_more()
        time.sleep(1)
        grab("band-menu", lang)
        xdo("key", "Escape")
        m.unload_sink("hw")
        routing_shot(bench, "missing", lang)
        m.reload_sink("hw")
        assert bench.bench_req("monitor_route_undo") == {"ok": True}
        routing_shot(bench, "leak_fix", lang)
        bench.ws.start_record()
        wait_until(lambda: bench.state()["blocked_by"] == "recording", what="recording")
        routing_shot(bench, "leak_fix", lang, "leak_fix-live")  # "Why?" is "?" while live: room for the hint
        routing_shot(bench, "leak_fix", lang, "leak_fix-live-narrow", 235, 400)
        os.remove(bench.stop_record())
        bench.ws.set_input_mute("streammic", True)  # the leak is no longer live: back on a device "Enable" measured
        routing_shot(bench, "clean", lang)
        assert bench.bench_req("monitor_recheck", {"on": True}) == {"ok": True}
        routing_shot(bench, "recheck", lang)
        assert bench.bench_req("monitor_recheck", {"on": False}) == {"ok": True}
        add_mixer_capture(bench, m, "other", "pulse_output_capture", "hw.monitor")  # an input no check covers
        routing_shot(bench, "hint", lang)


@pytest.mark.parametrize("lang", ["ru-RU", "en-US"])
def test_dock_band_untested_screenshot(bench, lang):
    """The line of an input the last check could not hear because of its filters (R59), at 340 and 235 px; the
    reason and what to do are in the head's tooltip."""
    restart_in(bench, lang)
    with mixer_setup(bench) as m:
        monitor_on(bench, "Virt", "virt")
        add_mixer_capture(bench, m, "Mic/Aux", "pulse_input_capture", "streammic")
        bench.ws.create_source_filter("Mic/Aux", "gate", "noise_gate_filter", {})
        assert bench.pause("check_copy_unheard", 1) == {"ok": True}  # a copy that never sends
        try:
            run_check(bench)
        finally:
            bench.pause("check_copy_unheard", 0)
        wait_until(lambda: bench.state()["untested_input"] == "Mic/Aux", what="the reason on the line")
        routing_shot(bench, "unchecked", lang, "untested-filter")
        routing_shot(bench, "unchecked", lang, "untested-filter-narrow", 235, 400)


@pytest.mark.parametrize("lang", ["ru-RU", "en-US"])
def test_dock_band_more_screenshot(bench, lang):
    """The band where "Enable" has nowhere to go (R61) and an input too loud to check (R59), at 340 and 235 px, and
    the question about a device with no measured proof (R63): "Play signal", then "Yes" and "No" disabled while it
    plays, then waiting for the answer with the line of the 30 s running down, and "Again" in the slot of "Play
    signal"."""
    restart_in(bench, lang)
    with mixer_setup(bench, "no_ears") as m:
        monitor_on(bench, "Virt", "virt")
        add_mixer_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        bench.add_media("Music")
        assert bench.set_own("Music", -10) == {"ok": True}
        run_check(bench)
        routing_shot(bench, "leak_fix", lang)
        n = len(route_ends())
        assert bench.bench_req("monitor_route") == {"ok": True}
        wait_until(lambda: len(route_ends()) > n, ceiling=60, what="the end of Enable")
        routing_shot(bench, "leak_only", lang)
        routing_shot(bench, "leak_only", lang, "leak_only-narrow", 235, 400)  # every sound button keeps its warning
    with mixer_setup(bench, "noise") as m:
        monitor_on(bench, "Virt", "virt")
        add_mixer_capture(bench, m, "loud", "pulse_output_capture", "noisy.monitor")
        run_check(bench)
        routing_shot(bench, "noisy", lang)
        routing_shot(bench, "noisy", lang, "noisy-narrow", 235, 400)
    with mixer_setup(bench, "named") as m:
        monitor_on(bench, "Speakers (Bench Nova)", "virt")
        add_mixer_capture(bench, m, "streammic", "pulse_input_capture", "streammic")
        size_dock()
        n = len(route_ends())
        assert bench.bench_req("monitor_route") == {"ok": True}
        wait_until(lambda: bench.state()["ask"] == "play", ceiling=40, what="the question")
        time.sleep(1)
        grab("band-ask-play", lang)
        click_band(7 + 53)  # "Play signal", in its 106 px slot
        wait_until(lambda: bench.state()["ask_playing"], ceiling=5, what="the signal from the click")
        grab("band-ask-playing", lang)
        wait_until(lambda: (s := bench.state())["ask"] == "answer" and not s["ask_playing"], ceiling=10,
                   what="the answer step")
        time.sleep(4)
        grab("band-ask-answer", lang)
        click_band(7 + 53)  # "Again", in the same slot: the signal plays once more
        wait_until(lambda: bench.state()["ask_playing"], ceiling=5, what="the signal again")
        assert bench.bench_req("test_answer", {"heard": False}) == {"ok": True}
        wait_until(lambda: len(route_ends()) > n, ceiling=60, what="the end of Enable")


# what a streamer's collection holds: browser sources added for alerts, chat, TTS, never connected to OBS's audio
NOT_CONNECTED = ["fhd modalerts", "ModAlerts - Widget", "SR", "sr", "Браузер", "Викторина", "Медиа Алерт", "модалерт",
                 "субтитры", "Чатик", "TTS", "Голосование", "Цель доната"]
FIT_SIZES = {"235": (235, 400), "340": (340, 280), "340-tall": (340, 600)}


def needs_open():
    """Whether the plugin's config file keeps the not connected section open; False when there is no file at all. OBS
    saves the file by renaming the old one to .bak and only then the new one, written as .tmp, into place: no file but
    a .tmp is a save in between, and the read waits for the new file."""

    def read():
        try:
            with open(PLUGIN_CONFIG) as f:
                return (json.load(f).get("needs_open", False),)
        except FileNotFoundError:
            return None if os.path.exists(f"{PLUGIN_CONFIG}.tmp") or os.path.exists(PLUGIN_CONFIG) else (False,)
        except json.JSONDecodeError:
            return None

    return wait_until(read, ceiling=5, what="a readable plugin config")[0]


def click_needs(bench):
    """The line of the not connected sources, under the rows of a dock tall enough for all of them, then the pointer
    off the dock."""
    rows = sum(1 for s in bench.state()["sources"] if s["state"] not in ("needs_setup", "hidden"))
    x, y, w, _h = size_dock(340, 600)
    xdo("mousemove", str(x + w // 2), str(y + TITLE_H + 58 + rows * 28 + 12), "click", "1")
    time.sleep(1)
    xdo("mousemove", str(x + w + 100), str(y + 10))


def fit_shots(bench, name, lang, sizes=FIT_SIZES):
    for suffix, (w, h) in sizes.items():
        shot(bench, f"fit-{name}-{suffix}", lang, w, h)


@pytest.mark.parametrize("lang", ["ru-RU", "en-US"])
def test_dock_fit_screenshot(bench, lang):
    """A dock as narrow as 235 px with the long names of a real setup: the headline gives way to its short form, the
    buttons "Check and set up" and "Why?" to theirs where the full ones would cut the sound hint, the
    device is named by its product, the 13 not connected browser sources fold into one line at the end of the list
    (R52) that a click opens and closes, and the dock remembers which. The band not checked (R56), moved (R62) and the
    leak (R61), each at 235x400, 340x280 and 340x600."""
    restart_in(bench, lang)
    with mixer_setup(bench, "real") as m:
        monitor_on(bench, m.names["virt"], "virt")
        add_mixer_capture(bench, m, "Микрофон", "pulse_input_capture", "streammic")
        for name in ("Музыка", "Звуки игры", "Discord", "Сцена «Общение»: музыка на фоне без слов"):
            bench.add_media(name)
        for name in NOT_CONNECTED:
            bench.ws.create_input("bench", name, "browser_source",  # silent: a check needs a quiet stream bus
                                  {"url": "about:blank", "reroute_audio": False, "width": 64, "height": 64}, True)
        for name in NOT_CONNECTED:
            bench.wait_state(name, "needs_setup")
        assert bench.set_own("Музыка", -10) == {"ok": True}
        set_source(bench, "Discord", state="own", db=-18.0)
        wait_until(lambda: bench.state()["routing"] == "unchecked", what="the routing line unchecked")
        time.sleep(2)
        assert not needs_open()
        fit_shots(bench, "unchecked", lang)  # folded: one line at the end

        click_needs(bench)
        wait_until(needs_open, ceiling=10, what="the open section saved in config.json")
        fit_shots(bench, "open", lang)

        assert route(bench) == "routed"
        wait_until(lambda: bench.state()["routing"] == "routed", what="the routing line routed")
        # a row "as in stream" only now: OBS's own monitoring would have made the stream bus too loud to check
        bench.ws.set_input_audio_monitor_type("Звуки игры", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
        bench.wait_state("Звуки игры", "stock")
        fit_shots(bench, "routed", lang)  # "Heard in: Arctis Nova Pro Wireless"

        assert bench.bench_req("monitor_route_undo") == {"ok": True}
        wait_until(lambda: bench.state()["routing"] == "leak_fix", what="the routing line leak_fix")
        fit_shots(bench, "leak", lang)

        click_needs(bench)
        wait_until(lambda: not needs_open(), ceiling=10, what="the folded section saved in config.json")
        fit_shots(bench, "folded", lang, {"340-tall": FIT_SIZES["340-tall"]})
