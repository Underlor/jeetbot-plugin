#!/usr/bin/env python3
"""The long run (R35): the click source in OWN and in stock monitoring, each in a container of its own, for hours; the
delay L(t) and the stream's buffer are logged and judged. Local only: it is a timing measurement, never part of CI.

usage (on the host):   tests/bench/longrun.py <31|32|33> (--hours H | --minutes M) [--sequential]
Starts one container per mode through run.sh (BENCH_PREFIX names them), copies the results to
tests/bench/out/longrun-<ver>/ and prints the summary: longrun.csv (mode, series, t_s, value), summary.txt, and the
OBS logs of each mode in a folder of its own. `--sequential` runs stock and then OWN instead of both at once, for a
host that allows one container at a time; the verdict is the same, the two runs just do not share the load.
Inside the container run.sh calls this file with `--drive <stock|own> --seconds N`.

Pass (3 h): |slope of L(twin)| <= 15 ms/h; max L(twin) <= 150 ms; median L(twin) - median L(stock) <= 30 ms; twin buffer
median <= 60 ms with at most one sample above 100 ms. A run shorter than one hour does not judge the slope: a fit
over minutes says nothing about ms per hour. A run that is latched at its start is restarted and not counted."""
import argparse
import csv
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
SEGMENT_S = 600  # one recording per segment: a 3 h decode in one piece would not fit in memory
MODES = ("stock", "own")
SLOPE_MAX_MS_H = 15
MAX_L_MS = 150
MEDIAN_DIFF_MS = 30
BUFFER_MEDIAN_MS = 60
BUFFER_LATCH_MS = 100


# ---- inside the container ------------------------------------------------------------------------------------------
def drive(mode, seconds):
    from lib import tracks
    from lib.latency import restart_fn, start_run, stream_name
    from lib.obsbench import Bench, ensure_not_latched, monitor_buffer_ms

    out = "/tmp/shots"
    os.makedirs(out, exist_ok=True)
    bench = Bench()
    stream = stream_name(mode)
    run = {"mode": mode, "seconds": seconds}
    paths, samples = [], []
    bench.ensure_obs()  # the container's own first start of OBS is over before this run starts it again
    start_run(bench, mode)
    run["obs"] = bench.ws.get_version().obs_version
    run["restarts_to_start_clean"] = ensure_not_latched(stream, restart_fn(bench, mode))
    origin = time.monotonic()
    while time.monotonic() - origin < seconds:
        seg_start = time.monotonic()
        bench.ws.start_record()
        while time.monotonic() - seg_start < min(SEGMENT_S, seconds - (seg_start - origin)):
            b = monitor_buffer_ms(stream)
            if b is not None:
                samples.append((time.monotonic() - origin, b))
            time.sleep(0.5)
        paths.append((seg_start - origin, bench.stop_record()))
        print(f"{mode}: {time.monotonic() - origin:.0f} s of {seconds:.0f} s", flush=True)
    bench.stop_obs()
    rows = []
    for offset, path in paths:
        _, seg = tracks.analyze(path)
        rows += [(offset + r[1], r[2]) for r in seg if r[1] > 5.0]  # the first 5 s of a recording are dropped
        os.remove(path)
    with open(f"{out}/L.csv", "w", newline="") as f:
        csv.writer(f).writerows([("t_s", "L_ms")] + [(f"{t:.3f}", f"{v:.3f}") for t, v in rows])
    with open(f"{out}/buffer.csv", "w", newline="") as f:
        csv.writer(f).writerows([("t_s", "buffer_ms")] + [(f"{t:.1f}", b) for t, b in samples])
    with open(f"{out}/run.json", "w") as f:
        json.dump(run, f)
    print(f"{mode}: {len(rows)} clicks, {len(samples)} buffer samples", flush=True)


# ---- on the host ---------------------------------------------------------------------------------------------------
def start_container_run(ver, mode, seconds):
    env = dict(os.environ, BENCH_DEST=f"longrun-{ver}/{mode}",
               BENCH_CMD=f"python3 longrun.py --drive {mode} --seconds {int(seconds)}")
    return subprocess.Popen([os.path.join(HERE, "run.sh"), ver], env=env)


def read_series(ver, mode):
    base = os.path.join(OUT, f"longrun-{ver}", mode)
    with open(os.path.join(base, "L.csv")) as f:
        ls = [(float(r["t_s"]), float(r["L_ms"])) for r in csv.DictReader(f)]
    with open(os.path.join(base, "buffer.csv")) as f:
        bufs = [(float(r["t_s"]), float(r["buffer_ms"])) for r in csv.DictReader(f)]
    with open(os.path.join(base, "run.json")) as f:
        run = json.load(f)
    return ls, bufs, run


def judge(series, seconds):
    """-> (list of text lines, True when everything judged passes)."""
    lines, ok = [], True
    stats = {}
    for mode in MODES:
        ls, bufs, run = series[mode]
        values = [v for _, v in ls]
        stats[mode] = {"median": statistics.median(values), "max": max(values), "n": len(values),
                       "buf_median": statistics.median(b for _, b in bufs),
                       "buf_over": sum(1 for _, b in bufs if b > BUFFER_LATCH_MS)}
        s = stats[mode]
        lines.append(f"{mode}: {s['n']} clicks, L median {s['median']:.1f} ms, max {s['max']:.1f} ms; buffer median "
                     f"{s['buf_median']:.1f} ms, {s['buf_over']} samples above {BUFFER_LATCH_MS} ms; restarts to "
                     f"start clean: {run['restarts_to_start_clean']}")
    ts, vs = zip(*series["own"][0])
    slope = statistics.linear_regression(ts, vs).slope * 3600
    lines.append(f"slope of L(twin): {slope:+.1f} ms/h")
    checks = [("max L(twin)", stats["own"]["max"] <= MAX_L_MS, f"<= {MAX_L_MS} ms"),
              ("median L(twin) - median L(stock)",
               stats["own"]["median"] - stats["stock"]["median"] <= MEDIAN_DIFF_MS,
               f"<= {MEDIAN_DIFF_MS} ms ({stats['own']['median'] - stats['stock']['median']:+.1f})"),
              ("twin buffer median", stats["own"]["buf_median"] <= BUFFER_MEDIAN_MS, f"<= {BUFFER_MEDIAN_MS} ms"),
              ("twin buffer samples above 100 ms", stats["own"]["buf_over"] <= 1, "at most one")]
    if seconds >= 3600:
        checks.append(("|slope of L(twin)|", abs(slope) <= SLOPE_MAX_MS_H, f"<= {SLOPE_MAX_MS_H} ms/h"))
    else:
        lines.append("slope not judged: the run is shorter than one hour")
    for name, passed, rule in checks:
        lines.append(f"{'PASS' if passed else 'FAIL'}  {name} {rule}")
        ok = ok and passed
    return lines, ok


def host(ver, seconds, sequential):
    dest = os.path.join(OUT, f"longrun-{ver}")
    os.makedirs(dest, exist_ok=True)
    codes = []
    if sequential:
        for mode in MODES:
            codes.append(start_container_run(ver, mode, seconds).wait())
    else:
        procs = [start_container_run(ver, mode, seconds) for mode in MODES]
        codes = [p.wait() for p in procs]
    if any(codes):
        sys.exit(f"a container run failed: exit codes {codes}")
    series = {mode: read_series(ver, mode) for mode in MODES}
    with open(os.path.join(dest, "longrun.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(("mode", "series", "t_s", "value"))
        for mode in MODES:
            w.writerows((mode, "L_ms", t, v) for t, v in series[mode][0])
            w.writerows((mode, "buffer_ms", t, v) for t, v in series[mode][1])
    lines, ok = judge(series, seconds)
    text = f"long run, OBS series {ver}, {seconds / 3600:.2f} h per mode\n" + "\n".join(lines) + "\n"
    with open(os.path.join(dest, "summary.txt"), "w") as f:
        f.write(text)
    print(text)
    sys.exit(0 if ok else 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ver", nargs="?")
    ap.add_argument("--hours", type=float)
    ap.add_argument("--minutes", type=float)
    ap.add_argument("--sequential", action="store_true")
    ap.add_argument("--drive", choices=MODES)
    ap.add_argument("--seconds", type=float)
    a = ap.parse_args()
    if a.drive:
        drive(a.drive, a.seconds)
        return
    seconds = (a.hours or 0) * 3600 + (a.minutes or 0) * 60
    if not a.ver or seconds <= 0:
        ap.error("give the OBS series and --hours or --minutes")
    host(a.ver, seconds, a.sequential)


if __name__ == "__main__":
    main()
