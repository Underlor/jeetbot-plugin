#!/usr/bin/env python3
"""Command line over the bench interface of a bench build (obs-websocket vendor jeetbot_bench).

    bench_ctl.py state
    bench_ctl.py set <source> [--state own|stock|off] [--db X] [--muted 0|1]
    bench_ctl.py resync
    bench_ctl.py check | route | undo        the routing line's buttons "Check", "Enable", "Undo"
    bench_ctl.py answer yes|no               the ask step of "Enable": [Play], then [Yes] or [No]
    bench_ctl.py recheck on|off              the header's "Check again" on a checked, clean setup
    bench_ctl.py ramp <source> --rate 10 --seconds 60 [--kill]

Connection: --host, --port, --password, or OBS_WS_HOST / OBS_WS_PORT / OBS_WS_PASSWORD.
"""
import argparse
import json
import os
import signal
import subprocess
import sys
import time

import obsws_python as obsws

VENDOR = "jeetbot_bench"


def request(ws, name, data=None):
    try:
        r = ws.send("CallVendorRequest", {"vendorName": VENDOR, "requestType": name, "requestData": data or {}},
                    raw=True)
    except obsws.error.OBSSDKRequestError as e:
        sys.exit(f"OBS answered {e.code}: {e.message} (is this a bench build?)")
    if "responseData" not in r or r["responseData"] is None:
        sys.exit(f"OBS has no vendor {VENDOR}: this is not a bench build")
    return r["responseData"]


def cmd_state(ws, args):
    print(json.dumps(request(ws, "monitor_get_state"), indent=2))


def set_data(args):
    data = {"source": args.source}
    if args.state:
        data["state"] = args.state
    if args.db is not None:
        data["db"] = args.db
    if args.muted is not None:
        data["muted"] = bool(args.muted)
    return data


def cmd_set(ws, args):
    r = request(ws, "monitor_set_source", set_data(args))
    print(json.dumps(r))
    return 0 if r.get("ok") else 1


def cmd_resync(ws, args):
    print(json.dumps(request(ws, "monitor_resync")))


def button(name, data=None):
    def run(ws, args):
        r = request(ws, name, data(args) if data else None)
        print(json.dumps(r))
        return 0 if r.get("ok") else 1
    return run


def cmd_ramp(ws, args):
    """A rising db at --rate changes per second for --seconds, printing each value with its time."""
    start = time.monotonic()
    n = int(args.rate * args.seconds)
    for i in range(n):
        db = -60.0 + 60.0 * i / max(n - 1, 1)
        r = request(ws, "monitor_set_source", {"source": args.source, "db": db})
        print(f"{time.monotonic() - start:.3f} {db:.2f} {json.dumps(r)}", flush=True)
        time.sleep(max(0.0, start + (i + 1) / args.rate - time.monotonic()))
    if args.kill:
        pid = subprocess.run(["pgrep", "-x", "obs"], capture_output=True, text=True).stdout.split()
        if not pid:
            pid = subprocess.run(["pgrep", "-x", "obs64.exe"], capture_output=True, text=True).stdout.split()
        for p in pid:
            os.kill(int(p), signal.SIGKILL)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=os.environ.get("OBS_WS_HOST", "127.0.0.1"))
    ap.add_argument("--port", type=int, default=int(os.environ.get("OBS_WS_PORT", "4455")))
    ap.add_argument("--password", default=os.environ.get("OBS_WS_PASSWORD", "bench"))
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("state").set_defaults(fn=cmd_state)
    p = sub.add_parser("set")
    p.add_argument("source")
    p.add_argument("--state", choices=["own", "stock", "off"])
    p.add_argument("--db", type=float)
    p.add_argument("--muted", type=int, choices=[0, 1])
    p.set_defaults(fn=cmd_set)
    sub.add_parser("resync").set_defaults(fn=cmd_resync)
    sub.add_parser("check").set_defaults(fn=button("monitor_check"))
    sub.add_parser("route").set_defaults(fn=button("monitor_route"))
    sub.add_parser("undo").set_defaults(fn=button("monitor_route_undo"))
    p = sub.add_parser("answer")
    p.add_argument("heard", choices=["yes", "no"])
    p.set_defaults(fn=button("test_answer", lambda a: {"heard": a.heard == "yes"}))
    p = sub.add_parser("recheck")
    p.add_argument("on", choices=["on", "off"])
    p.set_defaults(fn=button("monitor_recheck", lambda a: {"on": a.on == "on"}))
    p = sub.add_parser("ramp")
    p.add_argument("source")
    p.add_argument("--rate", type=float, default=10)
    p.add_argument("--seconds", type=float, default=60)
    p.add_argument("--kill", action="store_true")
    p.set_defaults(fn=cmd_ramp)
    args = ap.parse_args()
    ws = obsws.ReqClient(host=args.host, port=args.port, password=args.password, timeout=10)
    sys.exit(args.fn(ws, args) or 0)


if __name__ == "__main__":
    main()
