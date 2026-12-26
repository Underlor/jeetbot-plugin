#!/bin/bash
# Runs inside the jeetbot-bench-build image (run.sh starts it). Builds the two Linux modules from /src and lays each out
# as /out/<module>/{bin/64bit,data}, the layout the bench images load from /plugins/<module>. The binaries are built with
# the bench hooks (JBM_BENCH_HOOKS=ON) because the bench drives the plugin through them; they are never released.
set -eu
HOOKS=${JBM_BENCH_HOOKS:-ON}
cmake -S /src -B /build -G Ninja -DCMAKE_PREFIX_PATH="/usr/local;/opt/curl" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DJBM_BUILD_TESTS=OFF -DJBM_BENCH_HOOKS="$HOOKS" -DJBM_SANITIZE="${JBM_SANITIZE:-OFF}" > /build/configure.log
cmake --build /build
# Updated in place and a binary replaced only when it changed: containers of other runs have /out/<module> mounted.
lay_out() { # <module> <data folder in /src>
  mkdir -p "/out/$1/bin/64bit"
  cmp -s "/build/$1.so" "/out/$1/bin/64bit/$1.so" || install -m 755 "/build/$1.so" "/out/$1/bin/64bit/$1.so"
  cp -rT "/src/$2" "/out/$1/data"
}
lay_out jeetbot data
lay_out jeetbot-link data-link
# the socket and the account code of the «JeetBot» module as programs of their own, for test_link_socket.py and
# test_account.py
mkdir -p /out/link-probe
if [ "$HOOKS" = ON ]; then
  install -m 755 /build/tests/bench/probe/link_probe /build/tests/bench/probe/account_probe \
    /build/tests/bench/probe/bad_net.so /out/link-probe/
fi
