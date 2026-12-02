"""Writes the bench test signals into argv[1].

sine1k.wav: 1 kHz, -12 dBFS peak, 48 kHz mono 16 bit, 10 s, whole cycles so that it loops seamlessly.
clicks_marked.wav: one 5 ms 1 kHz burst per second, 10 s loop; the burst at second 0 is strong (-6 dBFS), the other nine
are weak (-15 dBFS), so that the analyzer can number clicks across a delay of more than a second.
"""
import math
import struct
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


def click_amp(sec):
    return 10 ** ((-6 if sec == 0 else -15) / 20)


clicks = []
for n in range(SR * 10):
    sec, off = divmod(n, SR)
    clicks.append(click_amp(sec) * math.sin(2 * math.pi * 1000 * off / SR) if off < SR * 0.005 else 0.0)
write("clicks_marked.wav", clicks)
