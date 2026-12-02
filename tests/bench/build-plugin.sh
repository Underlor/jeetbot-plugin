#!/bin/bash
# Runs inside the jeetbot-bench-build image (run.sh starts it). Builds the Linux plugin from /src and lays it out as
# /out/jeetbot/{bin/64bit,data}, the layout the bench images load from /plugins/jeetbot. The binary is built with the
# bench hooks (JBM_BENCH_HOOKS=ON) because the bench drives the plugin through them; it is never released.
set -eu
HOOKS=${JBM_BENCH_HOOKS:-ON}
cmake -S /src -B /build -G Ninja -DCMAKE_PREFIX_PATH=/usr/local -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DJBM_BUILD_TESTS=OFF -DJBM_BENCH_HOOKS="$HOOKS" ${JBM_SANITIZE:+-DJBM_SANITIZE=$JBM_SANITIZE} > /build/configure.log
cmake --build /build
# Updated in place and the binary replaced only when it changed: containers of other runs have /out/jeetbot mounted.
mkdir -p /out/jeetbot/bin/64bit
cmp -s /build/jeetbot.so /out/jeetbot/bin/64bit/jeetbot.so || install -m 755 /build/jeetbot.so /out/jeetbot/bin/64bit/jeetbot.so
cp -rT /src/data /out/jeetbot/data
