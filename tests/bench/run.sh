#!/bin/bash
# usage: tests/bench/run.sh <31|32|33|30> [--local] [pytest args]
# Builds the images and the two module binaries, runs the bench tests of that OBS version in a container and copies junit.xml,
# the OBS logs and the screenshots to tests/bench/out/<ver>/. Without --local only tests not marked `local` run (what CI
# runs); with it, only the `local` ones (timing tests, for a host with nothing else running).
# Environment: BENCH_PREFIX (container name prefix, default jbb), JBM_BENCH_HOOKS (ON|OFF, default ON), JBM_SANITIZE
# (ON: the plugin is built with AddressSanitizer and OBS runs with its runtime preloaded; findings land in
# out/<ver>/asan.*. Anything else, unset included, is a plain run, with libcrashstack.so preloaded into OBS: the stack of
# a crash lands in out/<ver>/obs.crash*. The ASan runtime would abort a plain run at the first browser source, because
# libcef frees memory with the libc free), BENCH_BUILD_ONLY=1 (build the plugin binary, run no tests),
# BENCH_PREBUILT=1 (use the binary already in out/plugin instead of building one), BENCH_DEST (folder under out/ for the
# results, default the series), BENCH_CMD (a shell command run in /bench in place of pytest: longrun.py uses it).
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
. "$HERE/versions.sh"

SEL=${1:?usage: run.sh <31|32|33|30> [--local] [pytest args]}; shift
OBS_VERSION=${OBS_VERSION_OF[$SEL]:?unknown OBS series $SEL}
MARK="not local"; ARGS=()
for a in "$@"; do
  if [ "$a" = --local ]; then MARK=local; else ARGS+=("$a"); fi
done
PREFIX=${BENCH_PREFIX:-jbb}
OUT="$HERE/out"; DEST="$OUT/${BENCH_DEST:-$SEL}"
mkdir -p "$OUT/build" "$OUT/plugin" "$DEST"
rm -rf "${DEST:?}"/*

# docker build, quiet when it works; when it fails, its whole log (apt output included) goes to stderr
docker_build() { # <docker build args>
  local log rc=0
  log=$(mktemp)
  docker build --progress=plain "$@" > "$log" 2>&1 || rc=$?
  [ "$rc" -eq 0 ] || cat "$log" >&2
  rm -f "$log"
  return "$rc"
}

build_image() { # <series>
  local s=$1 v=${OBS_VERSION_OF[$1]}
  docker_build -f "$HERE/Dockerfile" -t "jeetbot-bench:$v" --build-arg UBUNTU="${UBUNTU_OF[$s]}" \
    --build-arg OBS_DEB_URL="$OBS_RELEASES/$v/OBS-Studio-$v-Ubuntu-${UBUNTU_OF[$s]}-x86_64.deb" \
    --build-arg OBS_DEB_SHA256="${OBS_DEB_SHA256_OF[$s]}" "$HERE"
}
build_image "$SEL"

# one binary for every version, built once in the 31.1.2 based image
[ -n "${BENCH_PREBUILT:-}" ] || (
  flock 9
  build_image 31
  docker_build -f "$HERE/Dockerfile.build" -t jeetbot-bench-build "$HERE"
  docker run --rm --name "$PREFIX-build-$$" --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -e JBM_BENCH_HOOKS="${JBM_BENCH_HOOKS:-ON}" ${JBM_SANITIZE:+-e JBM_SANITIZE="$JBM_SANITIZE"} \
    -v "$REPO:/src" -v "$OUT/build:/build" -v "$OUT/plugin:/out" \
    jeetbot-bench-build bash /src/tests/bench/build-plugin.sh
) 9> "$OUT/build.lock"

[ -z "${BENCH_BUILD_ONLY:-}" ] || exit 0

# A plain run preloads the crash report (crashstack.c). The ASan run does not: ASan handles SIGSEGV, SIGBUS and SIGFPE
# itself, before any constructor runs, and with handle_abort and handle_sigill also SIGABRT and SIGILL; its report, with
# the stack of the faulting thread, lands in asan.*.
IMAGE="jeetbot-bench:$OBS_VERSION"; RUN_ENV=(-e BENCH_OBS_LD_PRELOAD=/opt/bench/libcrashstack.so)
if [ "${JBM_SANITIZE:-OFF}" = ON ]; then
  # the ASan runtime (gcc-13 builds against libasan8) goes into a derived image, and is preloaded into OBS only.
  # LeakSanitizer stays off: OBS leaks by itself, and leaks are covered by the baseline comparison of the fixture. The run
  # goes on past a report (OBS has bugs of its own); tools/scan_asan.sh tells the plugin's reports from the rest.
  printf 'FROM jeetbot-bench:%s\nUSER root\nRUN apt-install.sh libasan8 && rm -rf /var/lib/apt/lists/*\nUSER obs\n' \
    "$OBS_VERSION" | docker_build -t "jeetbot-bench-asan:$OBS_VERSION" -
  IMAGE="jeetbot-bench-asan:$OBS_VERSION"
  RUN_ENV=(-e BENCH_OBS_LD_PRELOAD=/usr/lib/x86_64-linux-gnu/libasan.so.8 -e ASAN_OPTIONS=detect_leaks=0:halt_on_error=0:fast_unwind_on_malloc=0:fast_unwind_on_fatal=0:handle_abort=1:handle_sigill=1:log_path=/tmp/asan)
fi

NAME="$PREFIX-$SEL-$$"
cleanup() { docker rm -f "$NAME" > /dev/null 2>&1 || true; }
trap cleanup EXIT
docker run -d --name "$NAME" --shm-size 512m --cap-add SYS_PTRACE -e BENCH_OBS_SERIES="$SEL" ${RUN_ENV[@]+"${RUN_ENV[@]}"} \
  -v "$OUT/plugin/jeetbot:/plugins/jeetbot:ro" -v "$OUT/plugin/jeetbot-link:/plugins/jeetbot-link:ro" \
  -v "$OUT/plugin/link-probe:/probe:ro" \
  -v "$HERE:/bench:ro" "$IMAGE" > /dev/null

rc=0
if [ -n "${BENCH_CMD:-}" ]; then
  docker exec -w /bench -e BENCH_OBS_SERIES="$SEL" -e PYTHONDONTWRITEBYTECODE=1 "$NAME" bash -c "$BENCH_CMD" || rc=$?
else
  docker exec -w /bench -e BENCH_OBS_SERIES="$SEL" -e PYTHONDONTWRITEBYTECODE=1 "$NAME" \
    python3 -m pytest -p no:cacheprovider --junitxml=/tmp/junit.xml -m "$MARK" "${ARGS[@]}" || rc=$?
fi

docker exec "$NAME" bash -c 'echo stop > /tmp/obsctl' > /dev/null 2>&1 || true
docker cp "$NAME:/tmp/junit.xml" "$DEST/" 2> /dev/null || true
docker exec "$NAME" bash -c 'mkdir -p /tmp/shots; cp /tmp/obs.log* /tmp/obs.crash* /tmp/asan.* /tmp/pulse.log /tmp/shots/ 2>/dev/null; true' > /dev/null 2>&1 || true
docker cp "$NAME:/tmp/shots/." "$DEST/" 2> /dev/null || true
exit $rc
