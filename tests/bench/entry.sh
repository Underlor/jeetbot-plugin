#!/bin/bash
# Container entrypoint (user obs): Xvfb, PulseAudio with the null sinks "mon" (default, the monitoring device) and
# "mon2", then a supervisor that starts, stops and kills OBS on command so that tests can restart it with the config kept.
# Commands are lines written to /tmp/obsctl:
#   start [VAR=value ...]   start OBS with these variables added for this start only (no-op while OBS runs);
#                           JBB_NO_PLUGIN=1 loads none of our modules, JBB_ONLY=<module> only that one
#   stop                    SIGINT, the clean quit (SIGTERM kills OBS without a leak report)
#   kill                    SIGKILL
# State: /tmp/obs.log (log of the current start, earlier ones are /tmp/obs.log.<n>), /tmp/obs.exit (exit status of the
# last start, removed while OBS runs), /tmp/obs.crash (the stack libcrashstack.so writes when OBS dies from a signal,
# numbered like the log).
# BENCH_OBS_LD_PRELOAD, when set, is preloaded into OBS only: /opt/bench/libcrashstack.so in a plain run, the
# AddressSanitizer runtime in the sanitizer job.
set -u
mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR"
CONFIG="$HOME/.config/obs-studio"; mkdir -p "$CONFIG"
cp -r /opt/bench-config/. "$CONFIG/"
bash /opt/bench/mkprofile.sh "$CONFIG"
# seeded collection without Desktop Audio (it would loop the monitoring device into OBS); OBS 30/31 re-add it, so there the
# seed has it muted: a muted capture is not live, an unmuted one would match the monitoring device
mkdir -p "$CONFIG/basic/scenes"
case "${BENCH_OBS_SERIES:-}" in
  30|31) cp "$CONFIG/scenes/bench-desktop-muted.json" "$CONFIG/basic/scenes/bench.json" ;;
  *) cp "$CONFIG/scenes/bench.json" "$CONFIG/basic/scenes/bench.json" ;;
esac
cp "$CONFIG/basic/scenes/bench.json" /tmp/bench-seed.json
rm -rf "$CONFIG/scenes"
python3 /opt/bench/select_collection.py "$CONFIG" bench
sed -i "s/__OBS_WS_PASSWORD__/${OBS_WS_PASSWORD:-bench}/" "$CONFIG/plugin_config/obs-websocket/config.json"
Xvfb :99 -screen 0 1920x1080x24 -nolisten tcp &
until [ -S /tmp/.X11-unix/X99 ]; do sleep 0.2; done
# no shared memory or memfd: audio blocks are copied over the socket, which avoids the block-import assertion that aborts
# the server when a client tears streams down (https://gitlab.freedesktop.org/pulseaudio/pulseaudio/issues/824)
pulseaudio --daemonize=yes --disable-shm=yes --exit-idle-time=-1 --log-level=info --log-target=file:/tmp/pulse.log \
  --load="module-null-sink sink_name=mon rate=48000 channels=2 sink_properties=device.description=Monitor" \
  --load="module-null-sink sink_name=mon2 rate=48000 channels=2 sink_properties=device.description=Monitor2" \
  --load="module-native-protocol-unix"
pactl set-default-sink mon

CTL=/tmp/obsctl; rm -f "$CTL"; mkfifo "$CTL"
exec 3<> "$CTL"
GEN=0

start_obs() {
  pgrep -x obs > /dev/null && return
  GEN=$((GEN + 1))
  rm -f /tmp/obs.exit
  mkdir -p "$CONFIG/plugins"
  rm -f "$CONFIG/plugins/jeetbot" "$CONFIG/plugins/jeetbot-link"
  # plugins mounted at /plugins/<name>/{bin/64bit,data} are linked into the per-user plugin dir; JBB_NO_PLUGIN=1 starts a
  # run without ours (the leak baseline), JBB_ONLY=<name> with that one alone
  if ! printf '%s\n' "$@" | grep -qx 'JBB_NO_PLUGIN=1'; then
    only=$(printf '%s\n' "$@" | sed -n 's/^JBB_ONLY=//p')
    for p in /plugins/*; do
      name=$(basename "$p")
      [ -e "$p" ] && [ "${only:-$name}" = "$name" ] && ln -sfn "$p" "$CONFIG/plugins/$name"
    done
  fi
  [ -e /tmp/obs.log ] && mv /tmp/obs.log "/tmp/obs.log.$((GEN - 1))"
  [ -e /tmp/obs.crash ] && mv /tmp/obs.crash "/tmp/obs.crash.$((GEN - 1))"
  (
    env ${BENCH_OBS_LD_PRELOAD:+LD_PRELOAD=$BENCH_OBS_LD_PRELOAD} BENCH_CRASH_FILE=/tmp/obs.crash "$@" obs --disable-shutdown-check --disable-missing-files-check --multi --minimize-to-tray \
      --websocket_port 4455 --websocket_password "${OBS_WS_PASSWORD:-bench}" > /tmp/obs.log 2>&1
    echo $? > /tmp/obs.exit
  ) &
}

start_obs
while read -r -u 3 cmd args; do
  case "$cmd" in
    start) start_obs $args ;;
    stop) pkill -INT -x obs ;;
    kill) pkill -KILL -x obs ;;
  esac
done
