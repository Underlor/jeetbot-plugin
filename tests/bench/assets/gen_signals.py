"""Writes the bench test signals into argv[1].

sine1k.wav: 1 kHz, -12 dBFS peak, 48 kHz mono 16 bit, 10 s, whole cycles so that it loops seamlessly.
sine1k_tick.mkv: the same sine in packets of 1024 frames, one OBS audio tick each; OBS reads a WAV file in larger
packets.
clicks_marked.wav: one 5 ms 1 kHz burst per second, 10 s loop; the burst at second 0 is strong (-6 dBFS), the other nine
are weak (-15 dBFS), so that the analyzer can number clicks across a delay of more than a second.
"""
import math
import struct
import subprocess
import sys
import wave

SR = 48000
out = sys.argv[1]


def write(name, samples):
    with wave.open(f"{out}/{name}", "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, s)) * 32767)) for s in samples))


amp = 10 ** (-12 / 20)
write("sine1k.wav", [amp * math.sin(2 * math.pi * 1000 * n / SR) for n in range(SR * 10)])
subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-i", f"{out}/sine1k.wav", "-af", "asetnsamples=n=1024:p=0",
                "-c:a", "pcm_s16le", f"{out}/sine1k_tick.mkv"], check=True)


def click_amp(sec):
    return 10 ** ((-6 if sec == 0 else -15) / 20)


clicks = []
for n in range(SR * 10):
    sec, off = divmod(n, SR)
    clicks.append(click_amp(sec) * math.sin(2 * math.pi * 1000 * off / SR) if off < SR * 0.005 else 0.0)
write("clicks_marked.wav", clicks)
