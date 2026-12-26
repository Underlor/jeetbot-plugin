"""The «JeetBot» module's dock. test_dock_screenshot puts every state on it (the bench interface names them) and saves
a PNG of each under /tmp/shots, in a dark and a light theme, at the width OBS first shows it and at 230 px, for a person
to compare with the volume dock; what a machine can see is asserted: nothing is cut, no key stands in place of words,
and «Check», the status line and the level stay where they are from state to state. The other tests press the real
buttons with the mouse against the fake server, and read what the dock then says."""
import json
import os
import re
import time

import pytest

from fake_link_server import CHANNEL, CONTRACT
from lib.obsbench import LINK_CONFIG, wait_until
from test_dock_screenshot import TITLE_H, grab_window, set_ini, set_language, xdo
from test_link_live import add_mic, req, rtmp, sine, start_stream, state, stop_stream, wait_link
from test_link_session import add_devices, listening, start_obs

__all__ = ["rtmp", "sine"]  # fixtures of test_link_live.py

DEFAULT_W, NARROW_W, HEIGHT = 340, 230, 440
THEMES = {"dark": "com.obsproject.Yami.Original", "light": "com.obsproject.Yami.Light"}
SITE = "https://jeetbot.cc"
KEY = re.compile(r"\b(Dock|Link|Account|Mic|Listen|Status|Refused|Page|Check|Note)\.[A-Z]\w+")
LONG_PHRASE = ("ну что, всем привет, сегодня мы наконец проходим тот самый уровень, на котором я вчера застрял на "
               "полтора часа, и если получится с первого раза, то обещаю сыграть ещё одну катку в конце стрима")
PHRASE = "всем привет, начинаем"


# ---- the dock ---------------------------------------------------------------------------------------------------
def dock(bench):
    return req(bench, "link_dock")


def widgets(bench):
    return {w["name"]: w for w in dock(bench).get("widgets", [])}


def dock_wid():
    for wid in xdo("search", "--onlyvisible", "--name", ".+").split():
        if xdo("getwindowname", wid) == "JeetBot":
            return wid
    return None


def size_dock(bench, width=DEFAULT_W, height=HEIGHT):
    """The dock on the screen, its area width x height, its title bar on top."""
    req(bench, "link_dock_show", {"show": True})
    wid = wait_until(dock_wid, ceiling=20, what="the dock window")
    xdo("windowmove", wid, "600", "200")
    xdo("windowsize", wid, str(width), str(height + TITLE_H))
    wait_until(lambda: dock(bench)["width"] <= width and dock(bench)["width"] > width - 10, what="the dock's width")
    time.sleep(0.5)


def grab(name):
    time.sleep(0.3)  # the screen is painted
    grab_window(wait_until(dock_wid, ceiling=20, what="the dock window"), f"link-{name}")


def grab_screen(name):
    """The screen around the dock, menus included."""
    time.sleep(0.3)
    grab_window(None, f"link-{name}", region=(560, 180, 760, 520))


def click_at(x, y):
    xdo("mousemove", str(int(x)), str(int(y)), "click", "1")


def press(bench, name):
    """A click in the middle of a widget of the dock."""
    w = wait_until(lambda: widgets(bench).get(name), what=f"{name} on the dock")
    click_at(w["x"] + w["w"] / 2, w["y"] + w["h"] / 2)


def menu_entry(bench, text):
    return next((e for e in dock(bench).get("menu", []) if e["text"] == text), None)


def press_entry(bench, text):
    e = wait_until(lambda: menu_entry(bench, text), what=f"the menu entry {text}")
    click_at(e["x"] + e["w"] / 2, e["y"] + e["h"] / 2)


def says(bench, name, part):
    """Waits until the widget's text has `part` in it."""
    wait_until(lambda: part in widgets(bench).get(name, {}).get("text", ""), what=f"{name} saying {part!r}")


def opened(bench):
    return [o["url"] for o in dock(bench).get("opened", [])]


def plain(text):
    return re.sub(r"<[^>]+>", "", text)


def follow_link(bench, name):
    """Clicks over the label's text until the link in it is hit -> the address the dock asked to open."""
    have = len(opened(bench))
    label = widgets(bench)[name]
    for y in range(label["y"] + label["h"] - 6, label["y"], -10):
        for x in range(label["x"] + 10, label["x"] + label["w"], 30):
            click_at(x, y)
            if len(opened(bench)) > have:
                return opened(bench)[-1]
    raise AssertionError(f"no link found in {name}: {label}")


# ---- every state ------------------------------------------------------------------------------------------------
def linked(**fields):
    return dict(dict(linked=True, channel="streamer_with_a_long_name", mic_name="Микрофон (Realtek High Definition Audio)",
                     status="waiting"), **fields)


def refused(code, **fields):
    return linked(status="refused", refusal=code, **fields)


STATES = [
    ("not-linked", dict()),
    ("linking-wait", dict(linking=True)),
    ("linking-code", dict(linking=True, user_code="AB12CD34", link_page=f"{SITE}/oauth/device?user_code=AB12CD34")),
    ("denied", dict(link_failed="denied")),
    ("expired", dict(link_failed="expired")),
    ("no-channel", dict(link_failed="no_channel")),
    ("no-answer", dict(link_failed="no_answer")),
    ("link-insecure", dict(link_failed="no_answer", link_tls=True)),
    ("disconnected", dict(disconnected=True)),
    ("waiting", linked()),
    ("off", linked(status="off", listen=False)),
    ("connecting", linked(status="no_connection")),
    ("no-connection", linked(status="no_connection", unreachable=True)),
    ("insecure", linked(status="no_connection", unreachable=True, insecure=True)),
    ("checking", linked(status="checking", check_left_ms=280_000, phrase=PHRASE)),
    ("checking-long-phrase", linked(status="checking", check_left_ms=30_000, phrase=LONG_PHRASE)),
    ("listening", linked(status="listening", live=True, phrase=PHRASE)),
    ("listening-long-phrase", linked(status="listening", live=True, phrase=LONG_PHRASE)),
    ("muted", linked(status="muted", live=True)),
    ("no-microphone", linked(status="no_microphone", mic_found=False)),
    ("lost-microphone", linked(status="no_microphone", mic_found=False, mic_lost=True)),
    ("choose-microphone", linked(status="choose_microphone", mic_found=False)),
    ("subscription", refused("subscription_required")),
    ("disabled", refused("disabled")),
    ("busy", refused("busy")),
    ("update-required", refused("update_required")),
    ("forbidden", refused("forbidden")),
    ("invalid", refused("invalid")),
    ("unavailable", refused("asr_unavailable")),
    ("newer-version", linked(newer_version="1.10.0")),
    ("not-saved", linked(saved_link=False)),
    ("everything", refused("update_required", newer_version="1.10.0", saved_link=False)),
]


def put(bench, fields):
    req(bench, "link_show", fields)
    time.sleep(0.3)  # the dock draws after the request, and lays itself out after that


def restart_looking(bench, lang, theme):
    """OBS in this language and theme. Both are set while it is closed: it writes its settings on exit."""
    bench.stop_obs()
    set_language(lang)
    set_ini("user.ini", "Appearance", "Theme", THEMES[theme])
    bench.restart_obs()


@pytest.fixture
def looks(bench):
    """restart_looking, and English and the dark theme again afterwards: other tests read OBS's English titles. The
    dock is closed, so that the next start does not put it over the other one."""
    yield lambda lang, theme: restart_looking(bench, lang, theme)
    req(bench, "link_dock_show", {"show": False})
    restart_looking(bench, "en-US", "dark")


def check_state(bench, name, places):
    d = dock(bench)
    shown = {w["name"]: w for w in d["widgets"]}
    cut = [n for n, w in shown.items() if w["cut"]]
    assert not cut, f"{name} at {d['width']} px: cut {cut}: {[shown[n] for n in cut]}"
    keys = [w["text"] for w in shown.values() if KEY.search(w["text"])]
    assert not keys, f"{name}: a key in place of words: {keys}"
    for part in ("account", "mic", "listen", "status", "level", "check"):
        if part in shown:
            w = shown[part]
            places.setdefault(part, {})[name] = (w["x"], w["y"], w["w"], w["h"])


@pytest.mark.parametrize("lang,theme", [("ru-RU", "dark"), ("ru-RU", "light"), ("en-US", "dark")])
def test_dock_screenshot(bench, looks, lang, theme):
    looks(lang, theme)
    for width in (DEFAULT_W, NARROW_W):
        size_dock(bench, width)
        places = {}
        for name, fields in STATES:
            put(bench, fields)
            grab(f"{lang}-{theme}-{width}-{name}")
            check_state(bench, name, places)
        for part, by_state in places.items():  # nothing jumps
            assert len(set(by_state.values())) == 1, f"{part} moves at {width} px: {by_state}"


def test_the_links_and_the_button_in_a_live_stream(bench):
    """R83, R96, R98, R99: the links of the dock open pages of the site; during a stream the phrase takes the place of
    «Check»."""
    size_dock(bench)
    put(bench, refused("subscription_required"))
    assert follow_link(bench, "status") == f"{SITE}/dashboard/subscription"
    put(bench, refused("update_required"))
    assert follow_link(bench, "status") == f"{SITE}/dashboard/widgets/subtitles"
    put(bench, linked(newer_version="1.10.0"))
    assert "1.10.0" in widgets(bench)["newer"]["text"]
    assert follow_link(bench, "newer") == f"{SITE}/dashboard/widgets/subtitles"

    put(bench, linked(status="checking", check_left_ms=280_000, phrase=PHRASE))
    button = widgets(bench)["check"]
    put(bench, linked(status="listening", live=True, phrase=PHRASE))
    shown = widgets(bench)
    assert "check" not in shown and shown["phrase"]["y"] == button["y"], (button, shown)
    put(bench, linked(status="listening", live=True, phrase=LONG_PHRASE))
    phrase = widgets(bench)["phrase"]["text"]
    assert phrase.startswith("…") and phrase.endswith("в конце стрима"), phrase
    req(bench, "link_dock_show", {"show": False})


def test_a_hidden_dock_fits_the_phrase_when_it_is_shown(bench):
    """A long phrase takes many measurements to cut to its place: none are made for a dock that nobody sees."""
    size_dock(bench)
    put(bench, linked(status="listening", live=True, phrase=PHRASE))
    assert widgets(bench)["phrase"]["text"] == PHRASE
    req(bench, "link_dock_show", {"show": False})
    put(bench, linked(status="listening", live=True, phrase=LONG_PHRASE))
    assert widgets(bench)["phrase"]["text"] == PHRASE
    req(bench, "link_dock_show", {"show": True})
    phrase = wait_until(lambda: (text := widgets(bench)["phrase"]["text"]) != PHRASE and text, what="the new phrase")
    assert phrase.startswith("…") and phrase.endswith("в конце стрима"), phrase
    req(bench, "link_dock_show", {"show": False})


# ---- the buttons ------------------------------------------------------------------------------------------------
def test_connect_cancel_and_the_code(bench, link_server, sine):
    """R71, R108: «Connect» asks for a code and opens the page to check it; «Open again» opens it again, «Cancel» gives
    up; a refusal on the site is said; an approval links."""
    link_server.interval = 1
    start_obs(bench, link_server.port)
    add_devices(bench, sine())
    size_dock(bench)
    press(bench, "connect")
    code = wait_until(lambda: state(bench)["user_code"], what="the code")
    says(bench, "code", code)
    page = state(bench)["link_page"]
    wait_until(lambda: opened(bench) == [page], what="the page opened by itself")
    grab("live-linking")
    press(bench, "reopen")
    wait_until(lambda: opened(bench) == [page, page], what="the page opened again")
    press(bench, "cancel")
    wait_link(bench, "cancelled", linking=False, linked=False)
    wait_until(lambda: "connect" in widgets(bench), what="«Connect» again")

    press(bench, "connect")
    wait_until(lambda: state(bench)["user_code"], what="a new code")
    link_server.deny()
    says(bench, "result", "Access was not allowed")
    press(bench, "connect")
    wait_until(lambda: state(bench)["user_code"], what="a code")
    link_server.approve()
    says(bench, "account", CHANNEL["name"])
    says(bench, "status", "Waiting for the stream")
    assert len(opened(bench)) == 4
    req(bench, "link_dock_show", {"show": False})


@pytest.fixture
def linked_obs(bench, link_server, sine):
    """OBS with a linked account, the microphone "mic" and the dock on the screen. -> the fake server"""
    link_server.interval = 1
    start_obs(bench, link_server.port)
    add_devices(bench, sine())
    size_dock(bench)
    press(bench, "connect")
    wait_until(lambda: state(bench)["user_code"], what="the code")
    link_server.approve()
    wait_link(bench, "linked and waiting", linked=True, status="waiting")
    yield link_server
    req(bench, "link_dock_show", {"show": False})


def level(bench):
    return widgets(bench)["level"]["level"]


def test_switch_check_and_level(bench, linked_obs, rtmp):
    """R79, R81, R83: the switch and «Check» work from the dock; the level shows what leaves the computer, so a muted
    microphone shows nothing, and it is read only while the dock is on the screen."""
    server = linked_obs
    press(bench, "listen")
    wait_link(bench, "switched off", listen=False, status="off")
    wait_until(lambda: not widgets(bench)["check"]["enabled"], what="«Check» disabled")
    press(bench, "listen_label")
    wait_link(bench, "switched on", listen=True, status="waiting")
    wait_until(lambda: widgets(bench)["check"]["enabled"], what="«Check» enabled")
    assert not dock(bench)["meter_running"] and level(bench) == 0

    press(bench, "check")
    wait_link(bench, "checking", status="checking")
    says(bench, "status", "Check: listening, 5\u00a0min left")
    says(bench, "check", "Stop")
    listening(bench, server)
    wait_until(lambda: dock(bench)["meter_running"] and level(bench) > 0.3, what="the level of the sound")
    server.emit("asr_partial", CONTRACT["server_events"]["asr_partial"])
    says(bench, "phrase", CONTRACT["server_events"]["asr_partial"]["text"])
    grab("live-checking")

    req(bench, "link_dock_show", {"show": False})
    wait_until(lambda: not dock(bench)["visible"], what="the dock closed")
    assert not dock(bench)["meter_running"]
    size_dock(bench)
    wait_until(lambda: dock(bench)["meter_running"] and level(bench) > 0.3, what="the level again")

    bench.ws.set_input_mute("mic", True)
    says(bench, "status", "muted in OBS")
    wait_until(lambda: level(bench) == 0, what="nothing of a muted microphone")
    says(bench, "check", "Stop")  # the check goes on
    bench.ws.set_input_mute("mic", False)
    says(bench, "status", "Check: listening")
    wait_until(lambda: level(bench) > 0.3, what="the sound again")

    press(bench, "check")
    wait_link(bench, "the check ended", status="waiting", check_left_ms=0)
    wait_until(lambda: not dock(bench)["meter_running"] and level(bench) == 0, what="the meter at rest")

    start_stream(bench)
    wait_link(bench, "listening", status="listening")
    says(bench, "status", "Listening")
    listening(bench, server)
    wait_until(lambda: "check" not in widgets(bench) and level(bench) > 0.3, what="no «Check», a level")
    server.emit("asr_segment", CONTRACT["server_events"]["asr_segment"])
    says(bench, "phrase", CONTRACT["server_events"]["asr_segment"]["text"])
    grab("live-listening")
    stop_stream(bench)
    wait_until(lambda: "check" in widgets(bench), what="«Check» back")


def test_menus(bench, linked_obs, sine):
    """R89, R114: the microphone is chosen from the list under it, every source with sound under «Other source…», and
    «Disconnect account» is one click, after which the dock offers «Connect»."""
    add_mic(bench, sine(), name="second mic")
    bench.add_media("Music")
    press(bench, "mic")
    entries = wait_until(lambda: dock(bench).get("menu"), what="the list")
    assert [e["text"] for e in entries] == ["mic", "second mic", "Other source…"], entries
    assert [e["checked"] for e in entries[:2]] == [True, False]
    grab_screen("live-mic-menu")
    other = menu_entry(bench, "Other source…")
    click_at(other["x"] + 20, other["y"] + other["h"] / 2)
    time.sleep(1)
    grab_screen("live-mic-other")
    everything = [e["text"] for e in dock(bench)["menu"]]
    assert "Music" in everything and "mic" in everything, everything
    xdo("key", "Escape")
    xdo("key", "Escape")
    wait_until(lambda: not dock(bench).get("menu"), what="the menus closed")

    press(bench, "mic")
    press_entry(bench, "second mic")
    wait_link(bench, "chosen", name="second mic")
    says(bench, "mic", "second mic")

    press(bench, "more")
    wait_until(lambda: menu_entry(bench, "Disconnect account"), what="the account menu")
    grab_screen("live-account-menu")
    press_entry(bench, "Disconnect account")
    wait_link(bench, "disconnected", linked=False)
    wait_until(lambda: "connect" in widgets(bench), what="«Connect» at once")
    assert not os.path.exists(f"{LINK_CONFIG}/link.json")


# ---- the first start --------------------------------------------------------------------------------------------
def config():
    with open(f"{LINK_CONFIG}/config.json") as f:
        return json.load(f)


def test_shown_once_after_the_installation(bench):
    """The dock is in OBS's Docks menu; only the first start after the installation puts it on the screen."""
    bench.stop_obs()
    os.remove(f"{LINK_CONFIG}/config.json")
    bench.restart_obs()
    wait_until(lambda: dock(bench)["visible"], what="the dock shown by itself")
    wait_until(lambda: config()["dock_shown_once"], what="that kept")
    req(bench, "link_dock_show", {"show": False})
    wait_until(lambda: not dock(bench)["visible"], what="the dock closed")
    bench.restart_obs()
    time.sleep(3)  # long past the event that would show it
    assert not dock(bench)["visible"] and config()["dock_shown_once"]
