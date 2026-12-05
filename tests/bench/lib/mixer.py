"""A mixer setup emulated with PulseAudio modules, for the routing check and "Enable" (R56-R69). Loaded for one test
and unloaded after it:

- null sink `virt` ("the mixer's input", where the tests point OBS monitoring), `hw` ("the headset"), `streammix`
  ("the mixer's stream bus");
- a loopback virt.monitor -> hw (what the streamer hears) and one virt.monitor -> streammix (what the stream gets);
- the source `streammic`, a remap of streammix.monitor, which an ordinary pulse_input_capture takes like Mic/Aux set to
  a mixer's stream device.

Variants: "bleed" (the stream-bus loopback at -40 dB, and a -70 dBFS noise floor on the stream bus as any real
microphone path has; without it the bled marker would be quieter than what counts as a silent input), "no_ears" (no loopback to hw, so nothing proves the streamer
hears another device), "named" (descriptions that share a product name in parentheses, for the ask step)."""
import contextlib
import math
import os
import random
import struct
import subprocess
import wave

LATENCY_MS = "60"
NAMES = {
    "plain": {"virt": "Virt", "hw": "Headset", "streammix": "Streammix"},
    "named": {"virt": "Speakers (Bench Nova)", "hw": "Headset (Bench Nova Chat)", "streammix": "Streammix"},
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
        self.names = NAMES["named" if kind == "named" else "plain"]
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
        path = f"/tmp/noise{int(db)}.wav"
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
def mixer(kind="plain"):
    m = Mixer(kind).setup()
    try:
        yield m
    finally:
        m.teardown()


def modules():
    """The loaded modules with their arguments (no indices: the idle-suspend module comes back under a new one), for
    the check that a test leaves none behind."""
    return sorted("\t".join(line.split("\t")[1:3]).rstrip() for line in pactl("list", "modules", "short").splitlines())
