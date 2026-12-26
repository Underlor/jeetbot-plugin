# Bench

Integration tests that run the plugin in real OBS Studio, in Docker. Each container has Xvfb, a PulseAudio null sink
`mon` as the default (monitoring) device, a second null sink `mon2`, obs-websocket (shipped in the OBS `.deb`) and pytest.
The tests measure the monitor level (what reaches `mon`) and the recording level.

```
tests/bench/run.sh <31|32|33|30> [--local] [pytest args]
tests/bench/run.sh 32 -k passive
```

`run.sh` builds the image of that OBS version (`jeetbot-bench:<version>`), builds the two modules (`jeetbot-bench-build`), runs
the tests in a container and copies `junit.xml`, the OBS logs and the screenshots to `tests/bench/out/<series>/`.
Without `--local` it runs `-m "not local"`, which is the CI set; with `--local` the tests marked `local`. Environment:
`BENCH_PREFIX` (container name prefix, default `jbb`), `JBM_BENCH_HOOKS` (`ON` by default; `OFF` builds the plugin
without the test interface, which only the tests that need no vendor request can use), `JBM_SANITIZE`.

With `JBM_SANITIZE=ON` the run continues past AddressSanitizer reports of OBS itself; `tools/scan_asan.sh` fails the job only for a report with a `jeetbot` frame in any of its stacks and prints the others as warnings.

Run at most 6 containers at once. A latency test compares delays of tens of milliseconds, so the `local` tests want a
host with nothing else running.

## Images

| series | OBS | base | package |
|---|---|---|---|
| 31 | 31.1.2 | ubuntu:24.04 | `OBS-Studio-31.1.2-Ubuntu-24.04-x86_64.deb` |
| 32 | 32.2.2 | ubuntu:24.04 | `OBS-Studio-32.2.2-Ubuntu-24.04-x86_64.deb` |
| 33 | 33.0.3 | ubuntu:26.04 | `OBS-Studio-33.0.3-Ubuntu-26.04-x86_64.deb` |
| 30 | 30.2.3 | ubuntu:24.04 | `OBS-Studio-30.2.3-Ubuntu-24.04-x86_64.deb` (the refusal test: the plugin needs 31.1 or newer) |

The package URLs and sha256 digests are in `versions.sh`; the Dockerfile checks the digest. For 30.2.3 the release does not
publish digests, so the one pinned is that of the file downloaded from the release.

## Module binaries

The repository builds two OBS modules, `jeetbot` and `jeetbot-link`. Their Linux binaries are built once, in
`jeetbot-bench-build` (the 31.1.2 image plus a toolchain, `Dockerfile.build`), with the bench hooks, and mounted into every
image at `/plugins/<module>/{bin/64bit,data}`. `entry.sh` links both into `~/.config/obs-studio/plugins/`, or one of them
for a start with `JBB_ONLY=<module>` (`test_two_modules.py`, R119). The binaries are never released.

Qt: the plugin links Qt 6, built here against 6.4.2 (ubuntu 24.04) while the 33.0.3 image has 6.10.2. The binary has to
load there. Checked so far: until the dock exists the plugin does not use Qt, so a probe library linking `QWidget`,
`QPushButton`, `QString` and `QObject::connect` (built in the build image with `--no-as-needed`) was loaded with
`RTLD_NOW` in the 31.1.2 and in the 33.0.3 image and ran. The passive test loads the real binary in 33.0.3 on every run,
so the check repeats once the plugin uses Qt. If the binary stops loading there, build a second one in a build image based
on 33.0.3 and record it in this file; nothing else changes.

## OBS in the container

`entry.sh` supervises OBS so that tests can restart it with the config kept (`restart_obs(env=None)`, `kill_obs()` in
`lib/obsbench.py`). Commands go to `/tmp/obsctl`: `start [VAR=value ...]` (the variables apply to that start only),
`stop` (SIGINT, a clean quit; SIGTERM kills OBS without a leak report) and `kill`. `/tmp/obs.log` is the log of the current
start, `/tmp/obs.exit` the exit status of the last one.

The profile `bench` is created before OBS starts (Advanced output, MKV, tracks 1+2, x264 ultrafast, 320x180@10): OBS 32 and
newer ignore `SetProfileParameter(Output/Mode)` at runtime. The scene collection `bench` has one scene and no Desktop
Audio; OBS 31 re-adds it, so there the seed carries it muted (a muted capture is not live, an unmuted one matches the
monitoring device). Every test starts from this seed and ends with OBS quit by SIGINT; `conftest.py` then checks the log:
no `Not all sources were cleared`, the leak count equal to a run of the same image without the plugin, equal counts of
`twin created` and `twin released`, no audio-buffering line naming a `(Jeetbot)` source, no `[jeetbot]` or
`[jeetbot-link]` error line, exit code 0.

When OBS does not quit within 60 s of the SIGINT, the fixture saves the stacks of all its threads (`gdb`, hence
`--cap-add SYS_PTRACE` in `run.sh`) and `wchan`/`stat` of every thread to `exit-hang-<test>.txt` next to `obs.log`, then
kills it and fails with the name of that file.

When OBS dies from SIGSEGV, SIGFPE, SIGBUS, SIGILL or SIGABRT, `libcrashstack.so` (`crashstack.c`, built in the image and
preloaded into OBS by `run.sh` in a plain run) writes the signal, `si_code`, the fault address, the faulting thread and
its stack to `/tmp/obs.crash` and to the OBS log, then lets OBS die from the same signal, so the exit status stays
128 + signal. Each frame is `module+offset`, with the exported symbol when there is one; `addr2line -f -e <module>
<offset>` names a frame of the plugin, OBS's own modules need OBS's debug symbols. The file is numbered like the log
(`obs.crash.<n>` belongs to `obs.log.<n>`) and copied with it; the fixture's message for a nonzero exit carries it. The
handlers are installed before `main`, so a handler installed later for the same signal replaces them: OBS 32 and newer
install one for SIGABRT, OBS 31 none of the five (CEF none either). The ASan run does not preload it: ASan reports these
signals itself, in `asan.*`.

## Lifecycle tests

- `test_persistence.py`: what is saved with the collection and what a restart or a kill brings back.
- `test_lifecycle.py`: OBS exit, scene collection switches, the monitoring sink going away.
- `test_misc.py`: Audio Monitor hint, resync level, stall report; `test_old_obs.py`: refusal on OBS 30.2.3 (`run.sh 30 -k refuses`).
- `saved.py`: reading and editing the collection file on disk, and the shared setups of these tests.

## The «JeetBot» module

`test_link_live.py`: the microphone tap, the choice of the source and the live gate (R73-R76, R78, R85-R87, R89). A
microphone is the monitor of a null sink that plays a sine, taken by OBS's `pulse_input_capture` (which delivers only
about two seconds after it is created, so the tests read the ring until enough has arrived). Streams go to
`ffmpeg -listen 1` RTMP servers in the container: OBS's main output, and a second service output made through libobs.
With the bench hooks the module registers the vendor `jeetbot_link_bench`, which says what to listen for and reports what
the tap put into the ring and what the live gate says; `link_freeze` stops it looking at the world, so that what still
changes is done by a signal handler alone.

`test_link_dock.py`: the module's dock. It saves a PNG of every state (put on the dock by `link_show`, which also stops
the module looking at the world) in a dark and a light theme, at 340 and at 230 px, for a person to compare with the
volume dock, and asserts that nothing is cut or moves; then it presses the real buttons with the mouse against the fake
server. `link_dock` reports the widgets, the open menu and the addresses the dock asked to open (a bench build opens no
browser). The dock shows itself once after an installation, so `conftest.py` closes it before the other tests.

## Timing tests (local only)

- `test_latency.py`: the delay of the twin against stock monitoring, the start latch and the resync, the stall, the save
  bound. Every test is marked `local`: `run.sh <ver> --local`, on a host with nothing else running, never in a workflow.
  A click source plays on track 1, a capture of the monitoring device on track 2; the delay is the difference of the click
  onsets in the recording. `lib/latency.py` holds that setup. The capture is a conflict by design, so these tests start OBS
  with `JEETBOT_BENCH_IGNORE_CONFLICT=1`.
- `longrun.py <ver> --hours 3` (`--minutes` for a smoke run, `--sequential` for a host that allows one container): stock
  and OWN in containers of their own; writes `out/longrun-<ver>/longrun.csv`, `summary.txt` and the logs of each mode.
- `stall_latch.py <ver> [--trials N] [--kinds ...] [--ms 200,400,600]`: the stall reproducer (R34). Stock and OWN in
  containers of their own; one part is stopped for a while (the whole OBS, the PulseAudio server, a single OBS thread,
  the browser's audio service or renderer, the whole container, or its CPU quota) and the monitor stream's buffer is
  read before and 2 s after. Writes `out/stall-<ver>/trials.csv` and `summary.txt`; the kinds are listed in the file.
- `tools/analyze_tracks.py file.mkv` runs the same click analyzer on any recording.

## The socket of the «JeetBot» module

`test_link_socket.py` runs without OBS, in the 31 series only. `probe/link_probe.cpp` is the module's own network code
(`src/link/net`) as a program, built with the bench hooks and mounted at `/probe`; its "microphone" numbers every 100 ms of
sound. `fake_link_server.py` is the server (below). `lib/link_probe.py` drives the probe and has a TCP
proxy for the bad networks: refused, stalled (the client's sends block), slower than the audio and silently dead.
`probe/bad_net.c` is preloaded where a test needs a name look-up that hangs, a small send buffer (so that messages leave in
pieces; over TLS a frame still goes whole, so that test also runs without it) or a socket that takes nothing more.

The libcurl of Ubuntu 24.04 has no WebSocket, so `Dockerfile.build` builds curl 8.12.1 (the version OBS ships on Windows)
from its release tarball into `/opt/curl`, as a static library. It is linked into `jeetbot-link` with its symbols hidden:
OBS keeps the system's libcurl, the module cannot be bound to it (`test_two_modules.py`), and the bench images need no
curl of their own.

## The fake «JeetBot» server

`fake_link_server.py` is everything the «JeetBot» module talks to, on one port: linking by a code, the refresh that keeps
the refresh token, revocation, the profile, and the `/obs-microphone` namespace with the real server's audio rate guard
and one microphone per channel. A test can script an answer (also none at all), send the server's events, allow, deny or
expire a code, and disconnect the account; the server keeps the events, the audio and the HTTP requests it got.

`obs_link.json` lists the messages of the socket. It is a byte-for-byte copy of the file the server's own tests read: the
fake takes its answers from it and refuses to script or send anything else, and `test_fake_server.py` pins its SHA-256, so
a new copy is a change somebody looks at.

The bench image makes a test authority (`certificates.py`), puts it into the system's store and keeps the certificate of
the server in `/opt/bench/tls`, so OBS in the container accepts `wss://localhost` as it would accept a real server. The
`link_server` fixture of `conftest.py` starts the fake with that certificate. The socket tests run the probe with an
authority of their own, given by `SSL_CERT_FILE`.

## Rules for tests

- No wall-clock assert in a test that runs in CI: poll with `wait_until` / `wait_state`; "by a trigger, not by the tick" is
  shown with the `slow_tick` fixture. A test that has to measure time is marked `local`.
- The first level measurement after an OBS start or a source re-activation is a warm-up; `Bench.measure` throws it away.
- Tests that look at delay go through `ensure_not_latched` / `resync_until_clean`, never assume one start or one resync is clean.
- Tests that need the plugin's test interface (`bench_req`, vendor `jeetbot_bench`) need the bench hooks build.
- `test_conflict.py`: the conflict with an output capture of the monitoring device (R14, R25, R31-R33, R48, R53); the level, the block and the leak are measured on `mon`, `mon2` and recording tracks 1 and 2.
- `test_selftest.py`: the routing check (R56-R59, R69) on a mixer emulated with PulseAudio modules (`lib/mixer.py`:
  sinks `virt`, `hw`, `streammix`, loopbacks of `virt` into the other two, the source `streammic`; variants `bleed`,
  `noise`, `no_ears`, `named`). `mixer_setup(bench, kind)` (or the `mixer` fixture, its variant by indirect
  parametrisation) loads it for one test and checks that `pactl list modules` is the same afterwards; `routing.py`
  presses the buttons and reads the check's log lines. The mixer turns idle suspend off for the test and sets every
  loopback's volume, which PulseAudio would otherwise restore from the last one. `test_mixer.py` checks the mixer
  itself: every variant unloads cleanly, `streammic` works as a microphone, and an input off program and a private
  output capture both get audio. `reset_config` also drops the check results the plugin keeps in its `config.json`.
  `lib/obsbench.py` reads the profile (`profile_ini`, `profile_ini_section`), switches it (`Bench.set_profile`) and
  measures how much of the test sound a recording carries (`record_marker_energy`).
- `test_routing_line.py`: the dock's routing line as `monitor_get_state` reports it (`routing`, `blocked_by`,
  `can_route`, `ask`, `ask_playing`, `routed`, `route_device`, `noisy_input`, `stock_note`), the measured leak set and "Check again" of the "⋯" menu
  on a clean setup (`monitor_recheck`) (R14, R56, R57, R60, R61).
- `test_dock_screenshot.py`: the dock as PNGs for a person to compare with the design (no pixel assert): the status
  band in each routing state, clicked with the mouse where a click starts the state, and the list at 340x280, 340x600
  and 240x400, in Russian and English; `test_dock_fit_screenshot` the same at 235x400 with the long device names of a
  real mixer (mixer variant `real`) and 13 not connected browser sources, folded and opened by a click. `test_dock_input.py`: the sliders under the wheel and the keys.
- `test_router.py`: "Enable" and "Undo" (R62-R68) on the same mixer: the move, the ask step, the profile's `[Audio]` keys
  and `[Jeetbot]` record, restart, user and profile switches, a lost device, stock sources after the move.
