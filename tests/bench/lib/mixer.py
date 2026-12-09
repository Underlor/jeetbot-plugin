"""A mixer setup emulated with PulseAudio modules, for the routing check and "Enable" (R56-R69). Loaded for one test
and unloaded after it:

- null sink `virt` ("the mixer's input", where the tests point OBS monitoring), `hw` ("the headset"), `streammix`
  ("the mixer's stream bus");
- a loopback virt.monitor -> hw (what the streamer hears) and one virt.monitor -> streammix (what the stream gets);
- the source `streammic`, a remap of streammix.monitor, which an ordinary pulse_input_capture takes like Mic/Aux set to
  a mixer's stream device.

Variants: "bleed" (the stream-bus loopback at -40 dB, and a -70 dBFS noise floor on the stream bus as any real
microphone path has; without it the bled marker would be quieter than what counts as a silent input), "noise" (one more
sink `noisy` that paplay feeds -15 dBFS of noise, for an output capture too loud to check), "no_ears" (no loopback to
hw, so nothing proves the streamer hears another device), "named" (descriptions that share a product name in
parentheses, for the ask step), "real" (the plain mixer with the long Windows names of a real one, for the dock's
screenshots)."""
import contextlib
import math
import os
import random
import struct
import subprocess
import wave

from . import obsbench

LATENCY_MS = "60"
MIXER_KINDS = ["plain", "bleed", "noise", "no_ears", "named"]
NAMES = {
    "plain": {"virt": "Virt", "hw": "Headset", "streammix": "Streammix"},
    "named": {"virt": "Speakers (Bench Nova)", "hw": "Headset (Bench Nova Chat)", "streammix": "Streammix"},
    "real": {"virt": "SteelSeries Sonar - Gaming (SteelSeries Sonar Virtual Audio Device)",
             "hw": "Наушники (Arctis Nova Pro Wireless)",
             "streammix": "SteelSeries Sonar - Stream (SteelSeries Sonar Virtual Audio Device)"},
}


def pactl(*args):
    return subprocess.run(["pactl", *args], capture_output=True, text=True, timeout=10, check=True).stdout.strip()


def load(*args):
    """Loads a module -> its index."""
    return int(pactl("load-module", *args))


def unload(index):
    subprocess.run(["pactl", "unload-module", str(index)], capture_output=True, timeout=10)


def null_sink(name, description):
    return load("module-null-sink", f"sink_name={name}", "rate=48000", "channels=2",
                f"sink_properties='device.description=\"{description}\"'")


def sink_input_of(module):
    """The sink-input a module (a loopback) owns -> its index."""
    out = pactl("list", "sink-inputs")
    for blk in out.split("Sink Input #")[1:]:
        if f"Owner Module: {module}\n" in blk + "\n":
            return int(blk.split("\n", 1)[0])
    raise AssertionError(f"no sink-input of module {module}")


class Mixer:
    def __init__(self, kind="plain"):
        self.kind = kind
        self.names = NAMES.get(kind, NAMES["plain"])
        self.modules = {}
        self.extra = []

    def setup(self):
        # a hardware mixer never sleeps; a suspended virt.monitor resumes its loopbacks about a second after the first
        # sound, past the delays the check looks at
        self.suspend = any(m.split("\t")[0] == "module-suspend-on-idle" for m in modules())
        if self.suspend:
            pactl("unload-module", "module-suspend-on-idle")
        for sink in ("virt", "hw", "streammix"):
            self.modules[sink] = null_sink(sink, self.names[sink])
        if self.kind not in ("no_ears", "named"):
            self.modules["ears"] = load("module-loopback", "source=virt.monitor", "sink=hw",
                                        f"latency_msec={LATENCY_MS}")
        self.modules["stream"] = load("module-loopback", "source=virt.monitor", "sink=streammix",
                                      f"latency_msec={LATENCY_MS}")
        # set every time: module-stream-restore gives a new loopback the volume the last one had (one entry for all of
        # them, media role "abstract")
        for name in ("ears", "stream"):
            if name in self.modules:
                db = "-40dB" if name == "stream" and self.kind == "bleed" else "0dB"
                pactl("set-sink-input-volume", str(sink_input_of(self.modules[name])), db)
        if self.kind == "bleed":
            self.play_noise("streammix", -70.0)
        if self.kind == "noise":
            self.play_noise("noisy", -15.0)
        self.modules["streammic"] = load("module-remap-source", "master=streammix.monitor", "source_name=streammic",
                                         "source_properties=device.description=Streammic")
        return self

    def unload_sink(self, sink):
        """Takes one sink away, as an unplugged device (R66) -> nothing; `reload_sink` brings it back."""
        unload(self.modules.pop(sink))

    def reload_sink(self, sink):
        self.modules[sink] = null_sink(sink, self.names[sink])

    def play_noise(self, sink, db, seconds=20):
        """Plays white noise at `db` dBFS RMS into `sink` for `seconds`; a sink that is not part of the mixer is created
        first (an output capture of <sink>.monitor then hears the noise)."""
        if sink not in self.modules:
            self.modules[sink] = null_sink(sink, sink.capitalize())
        path = f"/tmp/noise{int(db)}_{seconds}.wav"
        if not os.path.exists(path):
            amp = 10 ** (db / 20) * math.sqrt(3)  # uniform noise: RMS = amp / sqrt(3)
            rnd = random.Random(7)
            with wave.open(path, "wb") as w:
                w.setnchannels(2)
                w.setsampwidth(2)
                w.setframerate(48000)
                frames = bytearray()
                for _ in range(48000 * seconds):
                    v = int(rnd.uniform(-amp, amp) * 32767)
                    frames += struct.pack("<hh", v, v)
                w.writeframes(bytes(frames))
        self.extra.append(subprocess.Popen(["paplay", f"--device={sink}", path]))

    def teardown(self):
        for p in self.extra:
            p.terminate()
            p.wait()
        for index in reversed(list(self.modules.values())):
            unload(index)
        self.modules = {}
        if self.suspend:
            load("module-suspend-on-idle")


@contextlib.contextmanager
def mixer_setup(bench, kind="plain"):
    """The mixer for the length of a test -> the Mixer; `m.inputs` takes the names of inputs the test puts on mixer
    devices. At the end monitoring goes back to the default sink and those inputs are removed before the modules go,
    and no module is left behind."""
    before = modules()
    m = Mixer(kind)
    m.inputs = []
    m.setup()
    # OBS 30/31 re-add their own Desktop Audio on the default device (muted in the seed); the check tests muted inputs
    # too, so it would join every check of these tests
    if any(i["inputName"] == "Desktop Audio" for i in bench.ws.get_input_list().inputs):
        bench.ws.remove_input("Desktop Audio")
    try:
        yield m
    finally:
        if obsbench.obs_running() and bench.ws is not None:
            for name in m.inputs:
                with contextlib.suppress(Exception):
                    bench.ws.remove_input(name)
            with contextlib.suppress(Exception):
                bench.set_monitoring_device("Default", "default")
        m.teardown()
        after = modules()
        assert after == before, f"modules left behind: {sorted(set(after) - set(before))}, gone: " \
                                f"{sorted(set(before) - set(after))}"


def modules():
    """The loaded modules with their arguments (no indices: the idle-suspend module comes back under a new one), for
    the check that a test leaves none behind."""
    return sorted("\t".join(line.split("\t")[1:3]).rstrip() for line in pactl("list", "modules", "short").splitlines())
