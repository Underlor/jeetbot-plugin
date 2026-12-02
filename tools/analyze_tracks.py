#!/usr/bin/env python3
"""Click delay of a recording with two audio tracks: track 1 holds a source playing clicks_marked.wav, track 2 a
capture of the monitoring device. The same analyzer as the bench's (tests/bench/lib/tracks.py), runnable on any machine
with Python, numpy and ffmpeg; the Windows scripts use it on the newest recording.

usage: analyze_tracks.py file.mkv [--csv out.csv] [--json out.json] [--stalls t1,t2,...]
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "bench", "lib"))

import tracks  # noqa: E402

if __name__ == "__main__":
    tracks.main()
