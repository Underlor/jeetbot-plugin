#!/usr/bin/env python3
"""The stall reproducer (R34): a click source monitored in stock and in OWN, each in a container of its own; a stall of
one chosen part is injected again and again and the buffer latency of the monitor's Pulse stream is read before and
after. Local only: it is a timing measurement, never part of CI (pytest does not collect this file).

usage (on the host):   tests/bench/stall_latch.py <31|32|33> [--trials N] [--kinds k1,k2] [--ms 200,400,600]
                                                  [--modes stock,own] [--label L]
Kinds (what is stopped for `ms` milliseconds):
  obs       the whole OBS process (SIGSTOP / SIGCONT)
  pulse     the PulseAudio server
  aid       one OBS thread: the browser's AudioInputDevice thread, which runs the source's audio capture callbacks
  monml     one OBS thread: the Pulse mainloop thread of the monitoring stream
  audiosvc  the browser's audio service process
  renderer  the browser's renderer processes
  pause     every process of the container (docker pause, the cgroup freezer)
  cpu       the container's CPU quota cut to 50 ms per 500 ms period for `ms` milliseconds (docker update), then lifted
One thread is stopped with PTRACE_SEIZE + PTRACE_INTERRUPT: the other threads of the process keep running.
A trial: the stream is made clean first (buffer at most 45 ms, the stream restarted when it is not), then the stall,
then 2 s of rest and the median of four readings. A trial latches when the buffer grew by more than 60 ms.
Verdict: the run fails when an OWN trial of a kind in BURST_KINDS latches. Those stalls hold the browser's audio while
its audio service keeps queuing it, so the twin gets the whole stall back as one burst; the other kinds either lose
the audio (no latch in either mode) or hold it on the Pulse side (stock and OWN latch alike, R34).
Results: tests/bench/out/stall-<ver>[-label]/trials.csv and summary.txt; the OBS logs of each mode next to them.
Inside the container run.sh calls this file with --serve <mode>; the host calls --pre, --stall and --post through
docker exec."""
import argparse
import csv
import ctypes
import json
import os
import signal
import statistics
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
MODES = ("stock", "own")
KINDS = ("obs", "pulse", "aid", "monml", "audiosvc", "renderer", "pause", "cpu")
HOST_KINDS = ("pause", "cpu")
BURST_KINDS = ("obs", "aid")
CLEAN_MS = 45
LATCH_MS = 60
READY = "/tmp/stl-ready"
DONE = "/tmp/stl-done"


# ---- inside the container ------------------------------------------------------------------------------------------
def _bench():
    from lib.obsbench import Bench
    b = Bench()
    b.connect()
    return b


def _buf(mode, n=4, every=0.25):
    from lib.latency import stream_name
    from lib.obsbench import monitor_buffer_ms
    vals = []
    for _ in range(n):
        v = monitor_buffer_ms(stream_name(mode))
        if v is not None:
            vals.append(v)
        time.sleep(every)
    return statistics.median(vals) if vals else None


def serve(mode):
    """Sets the mode up and keeps OBS running until the host writes DONE."""
    from lib.latency import restart_fn, start_run, stream_name
    from lib.obsbench import Bench, ensure_not_latched
    bench = Bench()
    bench.ensure_obs()
    start_run(bench, mode)
    ensure_not_latched(stream_name(mode), restart_fn(bench, mode))
    open(READY, "w").close()
    while not os.path.exists(DONE):
        time.sleep(1)
    bench.stop_obs()


def pre(mode):
    """Makes the stream clean, prints {"before": ms, "restarts": n}."""
    from lib.latency import restart_fn
    bench = None
    restarts = 0
    before = _buf(mode)
    while before is None or before > CLEAN_MS:
        if restarts == 6:
            break
        bench = bench or _bench()
        restart_fn(bench, mode)()
        restarts += 1
        time.sleep(2.5)
        before = _buf(mode)
    print(json.dumps({"before": before, "restarts": restarts}))


def post(mode):
    time.sleep(2)
    print(json.dumps({"after": _buf(mode)}))


def _pids(*args):
    out = subprocess.run(["pgrep", *args], capture_output=True, text=True).stdout.split()
    return [int(p) for p in out]


def _obs_thread(comm, newest=True):
    pid = _pids("-x", "obs")[0]
    tids = []
    for t in os.listdir(f"/proc/{pid}/task"):
        try:
            with open(f"/proc/{pid}/task/{t}/comm") as f:
                if f.read().strip() == comm:
                    tids.append(int(t))
        except OSError:
            continue
    if not tids:
        sys.exit(f"no OBS thread named {comm}")
    return max(tids) if newest else min(tids)


def _stop_threads(tids, ms):
    libc = ctypes.CDLL(None, use_errno=True)
    libc.ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]
    seize, interrupt, detach, wall = 0x4206, 0x4207, 17, 0x40000000
    for t in tids:
        if libc.ptrace(seize, t, None, None) != 0:
            sys.exit(f"PTRACE_SEIZE {t}: {os.strerror(ctypes.get_errno())}")
    for t in tids:
        libc.ptrace(interrupt, t, None, None)
    for t in tids:
        os.waitpid(t, wall)
    time.sleep(ms / 1000)
    for t in tids:
        libc.ptrace(detach, t, None, None)


def _stop_processes(pids, ms):
    for p in pids:
        os.kill(p, signal.SIGSTOP)
    time.sleep(ms / 1000)
    for p in pids:
        os.kill(p, signal.SIGCONT)


def stall(kind, ms):
    if kind == "obs":
        _stop_processes(_pids("-x", "obs"), ms)
    elif kind == "pulse":
        _stop_processes(_pids("-x", "pulseaudio"), ms)
    elif kind == "audiosvc":
        _stop_processes(_pids("-f", "utility-sub-type=audio.mojom.AudioService"), ms)
    elif kind == "renderer":
        _stop_processes(_pids("-f", "obs-browser-page --type=renderer"), ms)
    elif kind == "aid":
        _stop_threads([_obs_thread("AudioInputDevic")], ms)
    elif kind == "monml":
        _stop_threads([_obs_thread("threaded-ml", newest=True)], ms)
    else:
        sys.exit(f"unknown kind {kind}")


# ---- on the host ---------------------------------------------------------------------------------------------------
def dexec(name, *args):
    r = subprocess.run(["docker", "exec", "-w", "/bench", "-e", "PYTHONDONTWRITEBYTECODE=1", name, *args],
                       capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        raise RuntimeError(f"{name} {args}: {r.stderr.strip()[-400:]}")
    return r.stdout


def me(name, *args):
    return json.loads(dexec(name, "python3", "stall_latch.py", *args).strip().splitlines()[-1])


def host_stall(name, kind, ms):
    if kind == "pause":
        subprocess.run(["docker", "pause", name], check=True, capture_output=True)
        time.sleep(ms / 1000)
        subprocess.run(["docker", "unpause", name], check=True, capture_output=True)
    elif kind == "cpu":
        subprocess.run(["docker", "update", "--cpu-period", "500000", "--cpu-quota", "50000", name], check=True,
                       capture_output=True)
        time.sleep(ms / 1000)
        subprocess.run(["docker", "update", "--cpu-quota", "-1", name], check=True, capture_output=True)
    else:
        dexec(name, "python3", "stall_latch.py", "--stall", kind, str(ms))


def run_mode(name, mode, plan, rows, lock):
    deadline = time.monotonic() + 600
    while subprocess.run(["docker", "exec", name, "test", "-f", READY], capture_output=True).returncode != 0:
        if time.monotonic() > deadline:
            raise RuntimeError(f"{name}: not ready after 600 s")
        time.sleep(2)
    for kind, ms, n in plan:
        p = me(name, "--pre", mode)
        t0 = time.monotonic()
        host_stall(name, kind, ms)
        took = (time.monotonic() - t0) * 1000
        a = me(name, "--post", mode)
        row = {"mode": mode, "kind": kind, "ms": ms, "trial": n, "before": p["before"], "after": a["after"],
               "restarts": p["restarts"], "stall_call_ms": round(took)}
        row["latched"] = (row["before"] is not None and row["after"] is not None
                          and row["after"] - row["before"] > LATCH_MS)
        print(f"{mode:5s} {kind:8s} {ms:4d} #{n}: {row['before']} -> {row['after']}"
              f"{'  LATCH' if row['latched'] else ''}", flush=True)
        with lock:
            rows.append(row)
    dexec(name, "touch", DONE)


def container_of(proc, ver):
    want = f"stl-{ver}-{proc.pid}"
    deadline = time.monotonic() + 900
    while time.monotonic() < deadline:
        names = subprocess.run(["docker", "ps", "--format", "{{.Names}}"], capture_output=True, text=True).stdout
        if want in names.split():
            return want
        if proc.poll() is not None:
            raise RuntimeError(f"run.sh exited with {proc.returncode} before {want} started")
        time.sleep(1)
    raise RuntimeError(f"{want} did not start")


def summarize(rows):
    lines = [f"{'kind':8s} {'ms':>4s} " + " ".join(f"{m + ' latched':>14s} {m + ' median +ms':>16s}" for m in MODES)]
    keys = sorted({(r["kind"], r["ms"]) for r in rows}, key=lambda k: (KINDS.index(k[0]), k[1]))
    for kind, ms in keys:
        cells = []
        for m in MODES:
            sel = [r for r in rows if r["mode"] == m and r["kind"] == kind and r["ms"] == ms
                   and r["before"] is not None and r["after"] is not None]
            if not sel:
                cells.append(f"{'-':>14s} {'-':>16s}")
                continue
            n = sum(r["latched"] for r in sel)
            d = statistics.median(r["after"] - r["before"] for r in sel)
            cells.append(f"{f'{n}/{len(sel)}':>14s} {d:16.0f}")
        lines.append(f"{kind:8s} {ms:4d} " + " ".join(cells))
    return lines


def host(ver, trials, kinds, mss, modes, label):
    dest = f"stall-{ver}" + (f"-{label}" if label else "")
    os.makedirs(os.path.join(OUT, dest), exist_ok=True)
    plan = [(k, ms, n) for n in range(1, trials + 1) for k in kinds for ms in mss]
    rows, lock, procs, threads = [], threading.Lock(), [], []
    for mode in modes:
        env = dict(os.environ, BENCH_PREFIX="stl", BENCH_PREBUILT="1", BENCH_DEST=f"{dest}/{mode}",
                   BENCH_CMD=f"python3 stall_latch.py --serve {mode}")
        env.pop("JBM_SANITIZE", None)
        procs.append(subprocess.Popen([os.path.join(HERE, "run.sh"), ver], env=env))
    try:
        for proc, mode in zip(procs, modes):
            name = container_of(proc, ver)
            t = threading.Thread(target=run_mode, args=(name, mode, plan, rows, lock), daemon=True)
            t.start()
            threads.append(t)
        for t in threads:
            t.join()
    finally:
        codes = [p.wait() for p in procs]
    with open(os.path.join(OUT, dest, "trials.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    text = f"stall reproducer, OBS series {ver}, {trials} trials per kind and duration\n" + "\n".join(summarize(rows))
    with open(os.path.join(OUT, dest, "summary.txt"), "w") as f:
        f.write(text + "\n")
    bad = [r for r in rows if r["mode"] == "own" and r["kind"] in BURST_KINDS and r["latched"]]
    checked = [r for r in rows if r["mode"] == "own" and r["kind"] in BURST_KINDS]
    verdict = f"{'FAIL' if bad else 'PASS'}: {len(bad)} of {len(checked)} OWN trials of {','.join(BURST_KINDS)} latched"
    print(text + "\n" + verdict)
    with open(os.path.join(OUT, dest, "summary.txt"), "a") as f:
        f.write(verdict + "\n")
    if any(codes):
        sys.exit(f"a container run failed: exit codes {codes}")
    if bad:
        sys.exit(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ver", nargs="?")
    ap.add_argument("--trials", type=int, default=10)
    ap.add_argument("--kinds", default=",".join(KINDS))
    ap.add_argument("--ms", default="200,400,600")
    ap.add_argument("--modes", default=",".join(MODES))
    ap.add_argument("--label", default="")
    ap.add_argument("--serve", choices=MODES)
    ap.add_argument("--pre", choices=MODES)
    ap.add_argument("--post", choices=MODES)
    ap.add_argument("--stall", nargs=2, metavar=("KIND", "MS"))
    a = ap.parse_args()
    if a.serve:
        serve(a.serve)
    elif a.pre:
        pre(a.pre)
    elif a.post:
        post(a.post)
    elif a.stall:
        stall(a.stall[0], int(a.stall[1]))
    else:
        if not a.ver:
            ap.error("give the OBS series")
        kinds = a.kinds.split(",")
        for k in kinds:
            if k not in KINDS:
                ap.error(f"unknown kind {k}")
        host(a.ver, a.trials, kinds, [int(x) for x in a.ms.split(",")], a.modes.split(","), a.label)


if __name__ == "__main__":
    main()
