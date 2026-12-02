#!/bin/bash
# usage: check_rows.sh <test file> <ids...>   ids are numbers (4) or R-ids (R4)
#        check_rows.sh --all
# First form: prints each id that is not in the test file as a whole word, or not in docs/states.md.
# --all (tracked files only): prints each row marked unit or bench whose id appears nowhere under tests/, and each R<n> under tests/
# that docs/states.md does not have. Silent when everything matches.
set -eu
root="$(cd "$(dirname "$0")/.." && pwd)"
states="$root/docs/states.md"
in_states() { grep -qE "^\| $1 \|" "$states"; }
if [ "${1:-}" = "--all" ]; then
  while IFS='|' read -r _ id _ checked _; do
    id="$(echo "$id" | tr -d ' ')"
    case "$checked" in *unit*|*bench*) ;; *) continue ;; esac
    git -C "$root" grep -qE "\\b$id\\b" -- tests || echo "$id: marked unit or bench, cited by no test"
  done < <(grep -E '^\| R[0-9]+ \|' "$states")
  for id in $(git -C "$root" grep -hoE '\bR[0-9]+\b' -- tests | sort -u); do
    in_states "$id" || echo "$id: cited under tests/, not in docs/states.md"
  done
  exit 0
fi
file="${1:?usage: check_rows.sh <test file> <ids...>}"; shift
for n in "$@"; do
  id="R${n#R}"
  grep -qE "\\b$id\\b" "$file" || echo "$id: not in $file"
  in_states "$id" || echo "$id: not in docs/states.md"
done
