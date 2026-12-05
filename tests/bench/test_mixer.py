"""The emulated mixer itself (lib/mixer.py): what the routing tests rely on before they test the plugin. Every variant
loads and unloads without leaving a module behind, and the two things the check reads off the bench hold: an ordinary
pulse_input_capture takes the remapped stream bus `streammic`, and a listener on an input that is in no program scene
as well as a private pulse_output_capture (an ears probe) get audio."""
import pytest

from lib.mixer import MIXER_KINDS
from lib.obsbench import log_lines
from routing import ears, monitor_on, route


@pytest.mark.parametrize("mixer", MIXER_KINDS, indirect=True)
def test_mixer_loads_and_unloads(mixer):
    """The fixture asserts at its end that `pactl list modules` equals what it was before."""
    assert mixer.modules


def test_mixer_reads_off_program(bench, mixer):
    """R58, R62: Mic/Aux on `streammic` in a scene that is not on program hears the monitoring device (its listener
    gets audio), and the ears probe on `hw` hears it too."""
    bench.ws.create_scene("offair")
    monitor_on(bench, "Virt", "virt")
    bench.ws.create_input("offair", "streammic", "pulse_input_capture", {"device_id": "streammic"}, True)
    bench.ws.set_input_mute("streammic", False)
    mixer.inputs.append("streammic")
    assert route(bench) == "routed"
    # the first check's line (the check on the headset afterwards finds it silent)
    assert log_lines(r'check input "streammic" \(pulse_input_capture\) dev=streammic -> hears')
    assert ears()["Headset"][0] == "yes"
