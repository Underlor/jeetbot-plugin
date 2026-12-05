"""The dock's level sliders under the wheel and the keys: the wheel scrolls the list unless the slider has focus, and
the arrow keys move the level from any position, 0 dB included."""
import time

import pytest

from lib.obsbench import wait_until
from saved import play_own
from test_dock_screenshot import dock_geometry, dock_window, xdo


def open_dock(bench):
    """The dock window sized and focused; -> (x, y, w, h)."""
    wait_until(dock_window, ceiling=20, what="the dock window")
    wid = dock_window()[0]
    xdo("windowsize", wid, "360", "760")  # no window manager here: the window is ours to size
    time.sleep(1.5)
    xdo("windowfocus", wid)
    time.sleep(0.5)
    return wait_until(dock_geometry, ceiling=20, what="the dock window")


def sweep(geometry, button):
    """Wheel notches over the rows' slider column, from the top of the list down: every slider is passed, also below
    a routing line of several lines (on 31 the seeded Desktop Audio is an unchecked input)."""
    x, y, _w, _h = geometry
    for dy in range(40, 360, 6):
        xdo("mousemove", str(x + 70), str(y + dy), "click", button)
    time.sleep(0.5)


def level(bench, name="media"):
    return bench.row(name)["db"]


def focus_level_slider(bench, geometry):
    """Tab until the slider of "media" has focus: Page Down lowers its level by 1 dB, and no button does anything with
    it. -> the level it was left at."""
    x, y, _w, _h = geometry
    xdo("mousemove", str(x + 20), str(y + 600))  # away from the rows
    start = level(bench)
    for _ in range(16):
        xdo("key", "Tab")
        time.sleep(0.3)
        xdo("key", "Next")  # Page Down
        time.sleep(0.5)
        if level(bench) != start:
            return level(bench)
    pytest.fail("no Tab stop of the dock moves the level with Page Down")


def test_wheel_needs_focus_and_keys_step_in_db(bench):
    """The wheel over a slider without focus leaves the level and the state alone (the list scrolls instead), also
    over a source that follows the fader; with focus it changes the level. The arrows step by 0.1 dB at 0 dB and at
    -10 dB, where a step of the slider position rounds back to the same value."""
    play_own(bench, db=-10)
    bench.add_media("follower")
    bench.ws.set_input_audio_monitor_type("follower", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
    bench.wait_state("follower", "stock")
    geometry = open_dock(bench)

    # keys, from about -10 dB (the Tab stop found here leaves the slider focused)
    assert focus_level_slider(bench, geometry) == pytest.approx(-11.0, abs=0.05)
    xdo("key", "Right")
    wait_until(lambda: level(bench) == pytest.approx(-10.9, abs=0.05), ceiling=10, what="Right raises the level")
    xdo("key", "Prior")  # Page Up
    wait_until(lambda: level(bench) == pytest.approx(-9.9, abs=0.05), ceiling=10, what="Page Up raises by 1 dB")

    # keys, at 0 dB: Left lowers it
    assert bench.set_own("media", 0.0)["ok"]
    wait_until(lambda: level(bench) == pytest.approx(0.0, abs=0.05), ceiling=10, what="0 dB")
    xdo("key", "Left")
    wait_until(lambda: level(bench) == pytest.approx(-0.1, abs=0.05), ceiling=10, what="Left at 0 dB lowers it")

    # the wheel over the focused slider changes it ...
    before = level(bench)
    sweep(geometry, "5")
    assert level(bench) != before, "the sweep never reached the slider, so the next check proves nothing"

    # ... and over an unfocused one it does not, whichever state the row is in
    xdo("key", "Tab")  # focus leaves the slider
    time.sleep(0.5)
    before = level(bench)
    sweep(geometry, "5")
    sweep(geometry, "4")
    assert level(bench) == before
    assert bench.source_state("media") == "own"
    assert bench.source_state("follower") == "stock"
