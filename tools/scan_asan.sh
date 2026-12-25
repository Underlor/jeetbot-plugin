#!/bin/bash
# usage: scan_asan.sh <asan log file>...
# A report is the block from one "==PID==ERROR" line to the next. A report with "jeetbot" in any of its stacks (access,
# freed by, allocated by), which covers both modules, jeetbot and jeetbot-link, fails (exit 1); any other report belongs
# to OBS or a library and is printed as a warning with its first 15 lines, once per distinct report. Silent when there are
# no reports.
set -u
bad=0
for f in "$@"; do
  [ -f "$f" ] || continue
  out=$(awk -v file="$f" '
    function flush(   n, key) {
      if (!have) return
      if (hit) { printf "FAIL %s: report with a jeetbot frame:\n%s", file, head; fail = 1 }
      else {
        key = head; gsub(/0x[0-9a-f]+|==[0-9]+==|\(BuildId: [0-9a-f]+\)| T[0-9]+ /, "", key)
        if (!(key in seen)) { seen[key] = 1; gsub(/\n/, "%0A", head); printf "::warning::AddressSanitizer report outside the plugin (%s)%%0A%s\n", file, head }
      }
    }
    /^==[0-9]+==ERROR/ { flush(); have = 1; hit = 0; head = ""; n = 0 }
    have { if (n < 15) { head = head $0 "\n"; n++ } if ($0 ~ /jeetbot/) hit = 1 }
    END { flush(); exit fail }
  ' "$f") || bad=1
  [ -z "$out" ] || echo "$out"
done
exit $bad
