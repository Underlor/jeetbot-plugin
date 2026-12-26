#!/bin/bash
# usage: scan_hooks.sh <binary>...
# A release binary, of either module, must not carry the test interface: prints each string of the list that the binary
# contains and exits 1 when there is one. Silent otherwise. grep -a, so it runs wherever bash does.
set -u
strings=(
  jeetbot_bench
  monitor_get_state
  monitor_set_source
  monitor_resync
  test_set_monitoring_device
  test_pause
  test_set_tick
  monitor_check
  monitor_route
  monitor_route_undo
  monitor_recheck
  test_answer
  JEETBOT_BENCH_IGNORE_CONFLICT
  obs_websocket_api_get_ph
  vendor_request_register
  'bench hooks compiled in'
  jeetbot_link_bench
  link_state
  link_ring
  link_mode
  link_output
  link_action
  link_advance
  JBL_BENCH_SERVER
)
bad=0
for f in "$@"; do
  [ -f "$f" ] || { echo "$f: no such file"; bad=1; continue; }
  for s in "${strings[@]}"; do
    if grep -aqF -- "$s" "$f"; then echo "$f contains: $s"; bad=1; fi
  done
done
exit $bad
