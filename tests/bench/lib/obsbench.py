"""Helpers of the bench: control of the OBS in the container, obs-websocket and bench-interface requests, level
measurement, delay helpers. Runs inside the container, as user obs."""
import array
import json
import math
import os
import re
import shutil
import stat
import subprocess
import time

import obsws_python as obsws

from . import tracks

PASSWORD = os.environ.get("OBS_WS_PASSWORD", "bench")
CONFIG = os.path.expanduser("~/.config/obs-studio")
ASSETS = "/opt/bench-assets"
OBS_LOG = "/tmp/obs.log"
OBS_EXIT = "/tmp/obs.exit"
OBS_CRASH = "/tmp/obs.crash"  # the stack libcrashstack.so writes when OBS dies from a signal (entry.sh)
CTL = "/tmp/obsctl"
EVIDENCE_DIR = "/tmp/shots"  # copied next to the OBS logs by run.sh
SEED = "/tmp/bench-seed.json"
PROFILE = f"{CONFIG}/basic/profiles/bench/basic.ini"
PROFILE_SEED = "/tmp/bench-profile-seed.ini"
PLUGIN_CONFIG = f"{CONFIG}/plugin_config/jeetbot/config.json"
LINK_CONFIG = f"{CONFIG}/plugin_config/jeetbot-link"  # the account and the settings of the «JeetBot» module
MONITOR_SINK = "mon"
SR = 48000
REF_DB = -15.01  # monitor and recording level of the sine at fader 0 dB with stock monitoring
TOL = 0.3
LEAKS_RE = re.compile(r"Number of memory leaks: (\d+)")


def db(x):
    return 20 * math.log10(x) if x > 1e-9 else -200.0


def rms_db(samples):
    if len(samples) == 0:
        return -200.0
    return db(math.sqrt(sum(s * s for s in samples) / len(samples)))


def wait_until(fn, ceiling=30, interval=0.25, what="condition"):
    """Polls fn() until it returns something truthy and returns that. The ceiling only ends a test in which the thing
    never happens; it is not a time limit the product has to meet."""
    end = time.monotonic() + ceiling
    while True:
        v = fn()
        if v:
            return v
        if time.monotonic() > end:
            raise AssertionError(f"{what} did not happen within {ceiling} s")
        time.sleep(interval)


def obs_running():
    return subprocess.run(["pgrep", "-x", "obs"], capture_output=True).returncode == 0


def ctl(line):
    """Sends a command to the container's supervisor. Waits for its fifo first: a command sent while the container is
    still starting was written to a plain file that the supervisor then deleted, and the start with its environment
    was lost."""
    wait_until(lambda: os.path.exists(CTL) and stat.S_ISFIFO(os.stat(CTL).st_mode), ceiling=30,
               what="the OBS supervisor")
    with open(CTL, "w") as f:
        f.write(line + "\n")


def pkill(sig, name):
    subprocess.run(["pkill", f"-{sig}", "-x", name], capture_output=True)


def read_raw_s16(path):
    a = array.array("h")
    with open(path, "rb") as f:
        a.frombytes(f.read())
    return [s / 32768 for s in a[0::2]]  # left channel


def decode_rec(path, stream=0):
    out = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", f"0:a:{stream}", "-ac", "2", "-ar", str(SR),
                          "-f", "f32le", "-"], capture_output=True, check=True).stdout
    a = array.array("f")
    a.frombytes(out)
    return list(a[0::2])


def sink_inputs():
    """pactl list sink-inputs as [{id, name, buf_ms, sink_ms, corked}]."""
    out = subprocess.run(["pactl", "list", "sink-inputs"], capture_output=True, text=True, timeout=10).stdout
    res = []
    for blk in out.split("Sink Input #")[1:]:
        d = {"id": int(blk.split("\n", 1)[0])}
        for key, rx in (("buf_ms", r"Buffer Latency: (\d+) usec"), ("sink_ms", r"Sink Latency: (\d+) usec")):
            m = re.search(rx, blk)
            d[key] = int(m.group(1)) / 1000 if m else None
        m = re.search(r'media.name = "([^"]*)"', blk)
        d["name"] = m.group(1) if m else None
        m = re.search(r"Corked: (\w+)", blk)
        d["corked"] = m.group(1) == "yes" if m else None
        res.append(d)
    return res


def monitor_buffer_ms(stream_name):
    """Buffer latency of the sink-input whose media.name is stream_name (a twin's is "<source> (Jeetbot)", stock
    monitoring's is the source name); None while there is no such stream."""
    for s in sink_inputs():
        if s["name"] == stream_name:
            return s["buf_ms"]
    return None


def capture_exit_hang():
    """Writes what a hung OBS is doing to EVIDENCE_DIR (gdb backtraces of all threads, then wchan and stat of every
    thread) before it is killed. -> the path of the file."""
    os.makedirs(EVIDENCE_DIR, exist_ok=True)
    test = re.sub(r"[^A-Za-z0-9_.-]+", "_", os.environ.get("PYTEST_CURRENT_TEST", "unknown"))
    path = f"{EVIDENCE_DIR}/exit-hang-{test}.txt"
    pids = subprocess.run(["pgrep", "-x", "obs"], capture_output=True, text=True).stdout.split()
    with open(path, "w") as f:
        f.write(f"OBS pids: {pids}\n")
        for pid in pids:
            f.write(f"\n===== gdb -p {pid} thread apply all bt =====\n")
            f.flush()
            try:
                r = subprocess.run(["gdb", "-p", pid, "-batch", "-ex", "thread apply all bt"],
                                   capture_output=True, text=True, timeout=180)
                f.write(r.stdout + r.stderr)
            except (OSError, subprocess.TimeoutExpired) as e:
                f.write(f"gdb failed: {e!r}\n")
            f.write(f"\n===== /proc/{pid}/task/*/{{comm,wchan,stat}} =====\n")
            for tid in sorted(os.listdir(f"/proc/{pid}/task")):
                row = []
                for name in ("comm", "wchan", "stat"):
                    try:
                        with open(f"/proc/{pid}/task/{tid}/{name}") as t:
                            row.append(t.read().strip())
                    except OSError as e:
                        row.append(f"<{e.strerror}>")
                f.write(f"{tid}: " + " | ".join(row) + "\n")
    return path


def freeze_obs(ms):
    pkill("STOP", "obs")
    time.sleep(ms / 1000)
    pkill("CONT", "obs")


def freeze_pulse(ms):
    pkill("STOP", "pulseaudio")
    time.sleep(ms / 1000)
    pkill("CONT", "pulseaudio")


def pulse_problem():
    """None when the PulseAudio server answers and has the monitoring sink, else the text that says what is wrong: the
    server is never restarted here, whoever killed it has to show."""
    try:
        info = subprocess.run(["pactl", "info"], capture_output=True, text=True, timeout=5)
        ok = info.returncode == 0
        why = info.stderr.strip()
    except subprocess.TimeoutExpired:
        ok, why = False, "pactl info timed out after 5 s (server hung?)"
    if ok:
        try:
            sinks = subprocess.run(["pactl", "list", "short", "sinks"], capture_output=True, text=True, timeout=5)
        except subprocess.TimeoutExpired:
            ok, why = False, "pactl list sinks timed out after 5 s (server hung?)"
        else:
            if MONITOR_SINK in [ln.split("\t")[1] for ln in sinks.stdout.splitlines() if "\t" in ln]:
                return None
            why = f"sink {MONITOR_SINK} is missing: {sinks.stdout.strip()!r}"
    procs = subprocess.run(["pgrep", "-a", "pulseaudio"], capture_output=True, text=True).stdout.strip()
    try:
        with open("/tmp/pulse.log", errors="replace") as f:
            tail = "".join(f.readlines()[-30:])
    except OSError:
        tail = "(no /tmp/pulse.log)"
    return (f"PulseAudio server not answering: {why}\npgrep -a pulseaudio: {procs or '(no process)'}\n"
            f"tail of pulse.log:\n{tail}")


def log():
    try:
        with open(OBS_LOG, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def crash_report():
    """What libcrashstack.so wrote when the current OBS start died from a signal (signal, fault address, the faulting
    thread's stack), "" when it wrote nothing."""
    try:
        with open(OBS_CRASH, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def log_count(text):
    """How many log lines contain `text`."""
    return sum(1 for ln in log().splitlines() if text in ln)


def log_lines(pattern):
    rx = re.compile(pattern)
    return [ln for ln in log().splitlines() if rx.search(ln)]


def screenshot(path):
    """PNG of the whole X display (the dock is not a source, so obs-websocket cannot capture it)."""
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "x11grab", "-i", os.environ.get("DISPLAY", ":99"),
                    "-frames:v", "1", path], check=True)


def leak_count(text):
    m = LEAKS_RE.search(text)
    return int(m.group(1)) if m else None


class Bench:
    """One per container. `ws` is the obs-websocket request client of the current OBS start."""

    def __init__(self):
        self.ws = None
        self.warm = False  # the next level measurement is a warm-up and is discarded
        self.killed = False  # OBS was killed, not quit: there is no leak report to compare
        self._baseline_leaks = None
        if not os.path.exists(PROFILE_SEED):  # the profile as mkprofile.sh wrote it, before any test changed it
            shutil.copy(PROFILE, PROFILE_SEED)

    # ---- OBS process -------------------------------------------------------------------------------------------
    def connect(self, ceiling=90):
        def attempt():
            try:
                c = obsws.ReqClient(host="127.0.0.1", port=4455, password=PASSWORD, timeout=5)
                c.get_scene_list()
                return c
            except Exception:  # noqa: BLE001 - obs-websocket is not up yet, whatever the reason
                return None
        self.ws = wait_until(attempt, ceiling=ceiling, interval=1, what="obs-websocket")
        self.warm = True
        return self.ws

    def new_client(self, timeout=30):
        """A second obs-websocket request client, for a thread of its own (one client is not thread-safe)."""
        return obsws.ReqClient(host="127.0.0.1", port=4455, password=PASSWORD, timeout=timeout)

    def ensure_obs(self):
        if not obs_running():
            ctl("start")
        self.killed = False
        return self.connect()

    def stop_obs(self, ceiling=60):
        """Clean quit: SIGINT (SIGTERM kills OBS without a leak report). Returns the exit status. When OBS does not
        exit within `ceiling`, its thread stacks are saved before it is killed and the failure names the file."""
        if self.ws is None:  # a SIGINT during startup can be lost: quit only an OBS that has finished loading
            self.connect()
        ctl("stop")
        try:
            self._wait_exit_resending(ceiling)
        except AssertionError:
            path = capture_exit_hang()
            self.kill_obs()
            raise AssertionError(f"OBS did not exit within {ceiling} s after SIGINT; stacks and thread states are in "
                                 f"{path}") from None
        self.ws = None
        with open(OBS_EXIT) as f:
            return int(f.read().strip())

    def _wait_exit_resending(self, ceiling, resend_every=10):
        """Waits for OBS to exit and sends the SIGINT again every `resend_every` s: on 33 a quit right after the start
        sometimes loses the signal. Each resend is printed, so a lost signal stays visible in the test output."""
        end = time.monotonic() + ceiling
        while True:
            try:
                self._wait_exit(min(resend_every, max(1, end - time.monotonic())))
                return
            except AssertionError:
                if time.monotonic() >= end:
                    raise
                print(f"OBS still running after the SIGINT: sending it again ({int(end - time.monotonic())} s left)")
                ctl("stop")

    def kill_obs(self):
        ctl("kill")
        self._wait_exit(30)
        self.ws = None
        self.killed = True

    def _wait_exit(self, ceiling):
        wait_until(lambda: not obs_running() and os.path.exists(OBS_EXIT), ceiling=ceiling, what="OBS exit")

    def restart_obs(self, env=None, quit=True):
        """Quits OBS (SIGINT; kill with quit=False) and starts it again with the config kept. `env` adds variables for
        that start only; {"JBB_ONLY": <module>} loads one of the two modules alone (entry.sh)."""
        if obs_running():
            if quit:
                self.stop_obs()
            else:
                self.kill_obs()
        ctl(" ".join(["start"] + [f"{k}={v}" for k, v in (env or {}).items()]))
        wait_until(obs_running, ceiling=10, what="OBS start")
        self.killed = False
        return self.connect()

    def reset_config(self):
        """Puts the pristine seeded collection and profile back and selects the collection, so that the next test
        starts from them."""
        shutil.copy(PROFILE_SEED, PROFILE)
        shutil.rmtree(LINK_CONFIG, ignore_errors=True)  # no test starts with the account or the switch of another
        os.makedirs(LINK_CONFIG)  # and no test starts with the «JeetBot» dock on the screen (it is shown once)
        with open(f"{LINK_CONFIG}/config.json", "w") as f:
            json.dump({"v": 1, "dock_shown_once": True}, f)
        # the routing-check results the plugin keeps go too, and the dock's not connected sources fold again; its
        # other settings stay
        if os.path.exists(PLUGIN_CONFIG):
            with open(PLUGIN_CONFIG) as f:
                cfg = json.load(f)
            cfg.pop("results", None)
            cfg.pop("needs_open", None)
            with open(PLUGIN_CONFIG, "w") as f:
                json.dump(cfg, f)
        for f in os.listdir(f"{CONFIG}/basic/scenes"):
            os.remove(f"{CONFIG}/basic/scenes/{f}")
        shutil.copy(SEED, f"{CONFIG}/basic/scenes/bench.json")
        subprocess.run(["python3", "/opt/bench/select_collection.py", CONFIG, "bench"], check=True)

    def close_link_dock(self):
        """The container's first OBS shows the «JeetBot» dock, as after an installation: it is closed, so that it does
        not lie over the other dock in the tests that look at that one. Nothing to do where the module or its bench
        interface is missing (OBS 30, a build without the hooks)."""
        self.ensure_obs()
        try:
            self.ws.send("CallVendorRequest", {"vendorName": "jeetbot_link_bench", "requestType": "link_dock_show",
                                               "requestData": {"show": False}}, raw=True)
        except obsws.error.OBSSDKRequestError:
            pass

    def seed_collection(self, collection, name="seeded", env=None):
        """Writes `collection` (the scene collection JSON as a dict) and starts OBS on it."""
        if obs_running():
            self.stop_obs()
        collection = dict(collection, name=name)
        with open(f"{CONFIG}/basic/scenes/{name}.json", "w") as f:
            json.dump(collection, f)
        subprocess.run(["python3", "/opt/bench/select_collection.py", CONFIG, name], check=True)
        return self.restart_obs(env=env)

    # ---- bench interface ---------------------------------------------------------------------------------------
    def bench_req(self, request, data=None, client=None):
        """A request of the vendor jeetbot_bench (bench builds only) -> its responseData."""
        r = (client or self.ws).send("CallVendorRequest", {"vendorName": "jeetbot_bench", "requestType": request,
                                               "requestData": data or {}}, raw=True)
        return r.get("responseData", r)

    def state(self):
        return self.bench_req("monitor_get_state")

    def source_state(self, source):
        for s in self.state()["sources"]:
            if source in (s["name"], s["uuid"]):
                return s["state"]
        return None

    def wait_state(self, source, state, ceiling=30):
        return wait_until(lambda: self.source_state(source) == state, ceiling=ceiling,
                          what=f"{source} in state {state}")

    def set_profile(self, name):
        """Switches to profile `name`, created first when it does not exist (OBS switches to a profile it creates), and
        waits for the switch."""
        if name in self.ws.get_profile_list().profiles:
            self.ws.set_current_profile(name)
        else:
            self.ws.create_profile(name)
        wait_until(lambda: self.ws.get_profile_list().current_profile_name == name, what=f"profile {name}")

    def set_monitoring_device(self, name, device_id):
        return self.bench_req("test_set_monitoring_device", {"name": name, "id": device_id})

    def pause(self, point, ms):
        return self.bench_req("test_pause", {"point": point, "ms": ms})

    def set_tick(self, ms):
        return self.bench_req("test_set_tick", {"ms": ms})

    def resync(self):
        return self.bench_req("monitor_resync")

    # ---- scene helpers -----------------------------------------------------------------------------------------
    def add_media(self, name="media", scene="bench", client=None, file="sine1k.wav"):
        """Looped sine source (1 kHz, -12 dBFS), monitoring off, fader 0 dB. -> the create_input response."""
        ws = client or self.ws
        r = ws.create_input(scene, name, "ffmpeg_source",
                            {"local_file": f"{ASSETS}/{file}", "looping": True, "close_when_inactive": False,
                             "is_local_file": True}, True)
        ws.set_input_audio_monitor_type(name, "OBS_MONITORING_TYPE_NONE")
        self.warm = True
        return r

    def add_browser(self, name="browser", scene="bench", page="browser.html"):
        self.ws.create_input(scene, name, "browser_source",
                             {"is_local_file": True, "local_file": f"{ASSETS}/{page}", "reroute_audio": True,
                              "width": 320, "height": 240, "restart_when_active": False, "shutdown": False}, True)
        self.ws.set_input_audio_monitor_type(name, "OBS_MONITORING_TYPE_NONE")
        self.warm = True

    def mute_others(self, keep):
        """A muted source is still monitored (OBS 32), so the others are silenced by monitor type NONE too."""
        for i in self.ws.get_input_list().inputs:
            if i["inputName"] != keep:
                self.ws.set_input_mute(i["inputName"], True)
                self.ws.set_input_audio_monitor_type(i["inputName"], "OBS_MONITORING_TYPE_NONE")

    # ---- measurement -------------------------------------------------------------------------------------------
    def _record(self, seconds):
        """Records `seconds` of the profile's output while parec reads the monitoring sink; -> (monitor samples,
        mkv path)."""
        raw = f"/tmp/mon_{os.getpid()}.raw"
        p = subprocess.Popen(["parec", "-d", f"{MONITOR_SINK}.monitor", "--format=s16le", "--rate=48000",
                              "--channels=2", "--latency-msec=20", "--raw", raw])
        time.sleep(0.3)
        self.ws.start_record()
        time.sleep(seconds)
        p.terminate()
        p.wait()
        path = self.stop_record()
        mon = read_raw_s16(raw)
        os.remove(raw)
        return mon, path

    def record(self, seconds):
        """Records `seconds` of the profile's output while the monitoring sink is read; -> (monitor samples, mkv path)
        for a test that looks at several tracks. The caller removes the file."""
        return self._record(seconds)

    def stop_record(self):
        path = self.ws.stop_record().output_path
        wait_until(lambda: subprocess.run(["ffprobe", "-v", "error", path], capture_output=True).returncode == 0,
                   ceiling=20, interval=0.5, what="recording readable")
        # the next StartRecord answers 500 while the output is still shutting down
        wait_until(lambda: not self.ws.get_record_status().output_active, ceiling=20, what="record output stopped")
        return path

    def measure(self, seconds=4):
        """-> (monitor dBFS RMS, recording dBFS RMS), left channel, 1 s skipped at the start. The first measurement
        after an OBS start or a source re-activation is a warm-up (reads 0.1-0.5 dB low, in stock too): it is taken
        and thrown away here."""
        if self.warm:
            self.warm = False
            self.measure(seconds=2)
        mon, path = self._record(seconds + 1.5)
        rec = decode_rec(path)
        os.remove(path)
        return rms_db(mon[SR:SR * (1 + seconds)]), rms_db(rec[int(SR * 1.5):int(SR * (1.5 + seconds))])

    def monitor_db(self, seconds=1.0):
        """Level on the monitoring sink alone (no recording), dBFS RMS of the left channel; the first 0.5 s are skipped.
        -200 when nothing plays."""
        raw = f"/tmp/mon_{os.getpid()}_level.raw"
        p = subprocess.Popen(["parec", "-d", f"{MONITOR_SINK}.monitor", "--format=s16le", "--rate=48000",
                              "--channels=2", "--latency-msec=20", "--raw", raw])
        time.sleep(seconds + 0.5)
        p.terminate()
        p.wait()
        mon = read_raw_s16(raw)
        os.remove(raw)
        return rms_db(mon[SR // 2:])

    def wait_monitor(self, target_db, tol=TOL, ceiling=40):
        """Polls the monitor level until it is within `tol` of `target_db`; -> the level. The first reading after a
        (re)start reads low, so a poll is what makes the check stable."""
        seen = []

        def at_level():
            seen.append(self.monitor_db())
            return abs(seen[-1] - target_db) <= tol
        try:
            wait_until(at_level, ceiling=ceiling, interval=0.05, what=f"monitor level {target_db:.2f} dB")
        except AssertionError as e:
            raise AssertionError(f"{e}; last readings {[round(x, 2) for x in seen[-4:]]}") from None
        return seen[-1]

    def wait_silent(self, ceiling=40):
        """Polls until nothing reaches the monitoring sink."""
        wait_until(lambda: self.monitor_db() < -100, ceiling=ceiling, interval=0.05, what="a silent monitor")

    def set_own(self, source, db, client=None):
        """The bench request that puts `source` in OWN at `db`; -> its answer."""
        return self.bench_req("monitor_set_source", {"source": source, "state": "own", "db": db}, client)

    def row(self, source):
        """The monitor_get_state entry of `source` (name or uuid), None while it is not listed."""
        return next((s for s in self.state()["sources"] if source in (s["name"], s["uuid"])), None)

    def clicks(self, seconds=12, stream=0):
        """Click onsets in the recording's audio track `stream` (0 = track 1) -> [(time s, peak dBFS)]."""
        _, path = self._record(seconds)
        ons, peaks = tracks.onsets(tracks.decode(path, stream))
        os.remove(path)
        return [(float(t), db(float(p))) for t, p in zip(ons, peaks)]

    # ---- leak baseline -----------------------------------------------------------------------------------------
    def baseline_leaks(self):
        """Leak count in the OBS log of a run of this image without our modules (11 in some images, not 0), cached for
        the session. Leaves OBS stopped."""
        if self._baseline_leaks is None:
            self.restart_obs(env={"JBB_NO_PLUGIN": "1"})
            self.add_media()
            self.ws.set_input_audio_monitor_type("media", "OBS_MONITORING_TYPE_MONITOR_AND_OUTPUT")
            time.sleep(3)
            self.stop_obs()
            self._baseline_leaks = leak_count(log())
            assert self._baseline_leaks is not None, "no leak report in the no-plugin run"
        return self._baseline_leaks


def profile_ini():
    """The raw text of the bench profile's basic.ini."""
    with open(PROFILE, errors="replace") as f:
        return f.read()


def profile_ini_section(name):
    """The raw text of section [name] of the bench profile's basic.ini, header line included; "" when absent."""
    text = profile_ini()
    m = re.search(r"^\[" + re.escape(name) + r"\]\n(?:(?!\[).*\n?)*", text, re.M)
    return m.group(0) if m else ""


def record_marker_energy(mkv, track=0):
    """How much of a check's test sound a recording carries -> (milliseconds of audio track `track` above -70 dBFS RMS
    in 10 ms frames, peak dBFS). A recording made with nothing else playing has (0, -200)."""
    x = tracks.decode(mkv, track)
    frame = SR // 100
    n = len(x) // frame * frame
    rms = (x[:n].reshape(-1, frame) ** 2).mean(axis=1) ** 0.5 if n else []
    loud = sum(1 for v in rms if db(float(v)) > -70)
    return loud * 10, db(float(abs(x).max())) if len(x) else -200.0


# ---- latency helpers (the tests that use them are marked local) ----------------------------------------------
def ensure_not_latched(stream, restart, limit=3):
    """On Pulse a monitor stream comes up latched (a constant extra delay) in 5-13 % of starts, and a resync is a new
    start. 2 s after monitoring starts, if the stream's buffer is above 100 ms call `restart()`, wait 2 s, look again;
    fail after `limit` restarts. -> the number of restarts."""
    time.sleep(2)
    for n in range(limit + 1):
        buf = monitor_buffer_ms(stream)
        if buf is not None and buf <= 100:
            return n
        if n == limit:
            break
        restart()
        time.sleep(2)
    raise AssertionError(f"{stream} still latched after {limit} restarts")


def resync_until_clean(bench, stream, max=3):
    """monitor_resync, wait 2 s, pass when the buffer is at most 60 ms, else again; fail after `max`. -> the count."""
    for n in range(1, max + 1):
        bench.resync()
        time.sleep(2)
        buf = monitor_buffer_ms(stream)
        if buf is not None and buf <= 60:
            return n
    raise AssertionError(f"{stream} not clean after {max} resyncs")
