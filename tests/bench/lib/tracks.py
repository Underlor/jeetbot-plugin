#!/usr/bin/env python3
"""Click-delay analyzer for recordings with two audio tracks.

Track 1 holds a source playing clicks_marked.wav, track 2 a capture of the monitoring device. The analyzer decodes both
with ffmpeg, finds the click onsets (1 click/s; a strong marker click at second 0 of every 10 s loop), numbers the clicks
through the marker, pairs them and reports L = onset2 - onset1 per click in ms. Needs numpy.

usage: tracks.py file.mkv [--csv out.csv] [--json out.json] [--stalls t1,t2,...]
"""
import argparse
import json
import subprocess

import numpy as np

SR = 48000


def decode(path, idx):
    out = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", f"0:a:{idx}", "-ac", "1", "-ar", str(SR),
                          "-f", "s16le", "-"], capture_output=True, check=True).stdout
    return np.frombuffer(out, dtype="<i2").astype(np.float32) / 32768


def onsets(x):
    """-> (onset time s array, peak array). Events = runs of 1 ms blocks above 0.004 separated by > 100 ms."""
    n = len(x) // 48 * 48
    blk = np.abs(x[:n]).reshape(-1, 48).max(axis=1)
    idx = np.flatnonzero(blk > 0.004)
    if len(idx) == 0:
        return np.array([]), np.array([])
    starts = np.concatenate([[0], np.flatnonzero(np.diff(idx) > 100) + 1])
    ons, peaks = [], []
    for k, s in enumerate(starts):
        e = starts[k + 1] if k + 1 < len(starts) else len(idx)
        a, b = idx[s] * 48, (idx[e - 1] + 1) * 48
        seg = np.abs(x[a:b + 48])
        pk = seg.max()
        ons.append((a + int(np.argmax(seg > 0.2 * pk))) / SR)
        peaks.append(pk)
    return np.array(ons), np.array(peaks)


def number(ons, peaks, ref_first=None):
    """Click numbers n; strong clicks (marker) have n % 10 == 0. Within a 10 s cycle clicks are numbered by order when the
    cycle holds exactly 10 detected clicks, else by round(dt) from the marker (robust to a 0.5 s timeline shift after a stall).
    The first strong click gets n = 10*m, m from ref_first (the other track's first strong click) so a delay up to +-5 s pairs."""
    if len(ons) == 0:
        return np.array([], dtype=int), None
    strong = peaks > 1.6 * np.median(peaks)
    s_idx = np.flatnonzero(strong)
    if len(s_idx) == 0:
        return np.array([], dtype=int), None
    t0 = ons[s_idx[0]]
    base = 0 if ref_first is None else int(round((t0 - ref_first) / 10.0)) * 10
    nums = np.full(len(ons), -10**9, dtype=int)
    bounds = list(s_idx) + [len(ons)]
    c_prev = t_prev = None
    for a_, b_ in zip(bounds[:-1], bounds[1:]):
        cyc = range(a_, b_)
        if c_prev is not None:  # cycle index from the gap to the previous marker: robust to a missed marker and to timeline stretch
            c_prev += max(1, int(round((ons[a_] - t_prev) / 10.0)))
        else:
            c_prev = 0
        t_prev = ons[a_]; c = c_prev
        if len(cyc) == 10:
            for k, i in enumerate(cyc):
                nums[i] = base + 10 * c + k
        else:
            for i in cyc:
                nums[i] = base + 10 * c + min(9, max(0, int(round(ons[i] - ons[a_]))))
    return nums, t0


def stats(v):
    v = np.asarray(v)
    if len(v) == 0:
        return {}
    return {"n": int(len(v)), "median": float(np.median(v)), "p95": float(np.percentile(v, 95)), "min": float(v.min()),
            "max": float(v.max()), "mean": float(v.mean())}


def analyze(path, stalls=()):
    t1, p1 = onsets(decode(path, 0))
    t2, p2 = onsets(decode(path, 1))
    n1, f1 = number(t1, p1)
    n2, f2 = number(t2, p2, f1)
    m1, m2 = n1 > -10**8, n2 > -10**8
    t1, p1, n1, t2, p2, n2 = t1[m1], p1[m1], n1[m1], t2[m2], p2[m2], n2[m2]
    d2 = {int(n): (t, p) for n, t, p in zip(n2, t2, p2)}
    rows = []
    for n, t, p in zip(n1, t1, p1):
        if int(n) in d2:
            rows.append((int(n), float(t), (d2[int(n)][0] - float(t)) * 1000, float(p), float(d2[int(n)][1])))
    # drop pairs that disagree with their neighbours by > 250 ms (marker-numbering slips after stalls), count them
    if len(rows) > 9:
        Lr = np.array([r[2] for r in rows]); med = np.array([np.median(Lr[max(0, i - 4): i + 5]) for i in range(len(Lr))])
        bad = np.abs(Lr - med) > 250
        n_bad = int(bad.sum()); rows = [r for r, b in zip(rows, bad) if not b]
    else:
        n_bad = 0
    R = {"inconsistent_pairs_dropped": n_bad, "clicks_track1": int(len(t1)), "clicks_track2": int(len(t2)), "paired": len(rows),
         "unpaired_track1": int(len(t1)) - len(rows), "unpaired_track2": int(len(t2)) - len(rows),
         "dup_numbers_t1": int(len(n1) - len(set(n1.tolist()))), "dup_numbers_t2": int(len(n2) - len(set(n2.tolist())))}
    if not rows:
        return R, rows
    L = np.array([r[2] for r in rows]); T = np.array([r[1] for r in rows])
    # drop the first 5 s of the recording (warm-up of the pipeline) for the stats; keep all in the CSV
    sel = T > 5.0
    R["L_ms"] = stats(L[sel])
    R["track2_peak_ratio_vs_track1"] = float(np.median(np.array([r[4] / r[3] for r in rows])))
    span = T.max()
    for name, m in (("first5min", T <= 300), ("last5min", T >= span - 300)):
        if (m & sel).sum():
            R["L_" + name] = stats(L[m & sel])
    if span > 1800:
        R["growth_median_last5_minus_first5_ms"] = R["L_last5min"]["median"] - R["L_first5min"]["median"]
        # linear fit slope over the whole run (ms per hour)
        R["slope_ms_per_hour"] = float(np.polyfit(T[sel], L[sel], 1)[0] * 3600)
    # missing numbers in track 1 (clicks that should exist but were not detected)
    full = set(range(int(n1.min()), int(n1.max()) + 1)); R["missing_numbers_t1"] = len(full - set(n1.tolist()))
    if stalls:
        st = sorted(stalls)
        base = L[(T > 5) & (T < st[0] - 1)]
        R["pre_first_stall"] = stats(base)
        post = L[T > st[-1] + 5]
        R["post_last_stall"] = stats(post)
        # per stall: max |L - baseline median| in the 60 s window after it, and first time L is within 30 ms of baseline
        bm = float(np.median(base)) if len(base) else float(np.median(L))
        rec = []
        for s in st:
            w = (T > s) & (T <= s + 60)
            dev = np.abs(L[w] - bm)
            R_ok = None
            for tt, dd in zip(T[w], dev):
                if dd <= 30:
                    R_ok = float(tt - s); break
            rec.append({"stall_t": s, "max_dev_ms_60s": float(dev.max()) if len(dev) else None, "first_within_30ms_s": R_ok,
                        "end_dev_ms": float(dev[-1]) if len(dev) else None})
        R["baseline_median_ms"] = bm
        R["stall_recovery"] = {"worst_max_dev_ms": max(r["max_dev_ms_60s"] or 0 for r in rec),
                               "worst_end_dev_ms": max(abs(r["end_dev_ms"] or 0) for r in rec),
                               "stalls_not_back_within_30ms": sum(1 for r in rec if r["end_dev_ms"] is None or r["end_dev_ms"] > 30),
                               "n_stalls": len(rec), "per_stall": rec[:3] + rec[-2:]}
        R["L_drift_pre_to_post_median_ms"] = float(np.median(post) - np.median(base)) if len(post) and len(base) else None
    return R, rows


def click_offsets(mkv):
    """L in ms for every paired click of the recording, in click order."""
    _, rows = analyze(mkv)
    return [r[2] for r in rows]


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("mkv"); ap.add_argument("--csv"); ap.add_argument("--json"); ap.add_argument("--stalls", default="")
    a = ap.parse_args(argv)
    st = [float(x) for x in a.stalls.split(",") if x]
    R, rows = analyze(a.mkv, st)
    if a.csv:
        with open(a.csv, "w") as f:
            f.write("n,t1_s,L_ms,peak1,peak2\n")
            for r in rows:
                f.write(f"{r[0]},{r[1]:.5f},{r[2]:.3f},{r[3]:.4f},{r[4]:.4f}\n")
    print(json.dumps(R, indent=1))
    if a.json:
        with open(a.json, "w") as f:
            json.dump(R, f, indent=1)


if __name__ == "__main__":
    main()
