#!/bin/bash
# Repository rules that a formatter cannot see. Silent when everything holds; prints each violation and exits 1 otherwise.
set -u
cd "$(dirname "$0")/.."
bad=0
fail() { echo "$*"; bad=1; }

# src/core is pure: no libobs, no Qt
out=$(grep -rn 'obs\.h\|<Q' src/core) && fail "src/core includes libobs or Qt:" && echo "$out"
# src/obs and src/core are Qt-free
out=$(grep -rn '#include <Q' src/obs src/core) && fail "Qt include in src/obs or src/core:" && echo "$out"
# ... also not through a ui/ header
out=$(grep -rnE '#include [<"]ui/' src/obs src/core) && fail "src/obs or src/core includes a ui/ header:" && echo "$out"

# the audio callback: no lock, no allocation, no logging, and exactly four libobs/os calls
out=$(grep -nE 'malloc|new |blog|jb_log|mutex|lock' src/obs/tap_cb.cpp) && fail "src/obs/tap_cb.cpp has a forbidden word:" && echo "$out"
calls=$(grep -ohE '\b(obs|os)_[a-z0-9_]+\(' src/obs/tap_cb.cpp | sort -u)
want=$'obs_get_audio_info(\nobs_source_active(\nobs_source_output_audio(\nos_gettime_ns('
[ "$calls" = "$want" ] || { fail "src/obs/tap_cb.cpp calls something other than the four allowed functions:"; echo "$calls"; }

# the routing check's listener callback: the same words are forbidden, and it calls no libobs or os function at all
out=$(grep -nE 'malloc|new |blog|jb_log|mutex|lock' src/obs/listen_cb.cpp src/core/listen.cpp) &&
  fail "the listener callback or its placement (src/core/listen.cpp) has a forbidden word:" && echo "$out"
out=$(grep -nE '\b(obs|os)_[a-z0-9_]+\(' src/obs/listen_cb.cpp) && fail "src/obs/listen_cb.cpp calls a libobs or os function:" && echo "$out"

# the controller and the conflict watch hold public sources as uuid strings, never as members
out=$(grep -nE '^[[:space:]]*(obs_source_t|obs_weak_source_t)[[:space:]]*\*[[:space:]]*[A-Za-z_]+[[:space:]]*(=[^;(]*)?;|OBSSource|OBSWeakSource' \
  src/obs/controller.hpp src/obs/conflict_watch.hpp) && fail "a header keeps a source member:" && echo "$out"

# every state row marked unit or bench has a test, every row cited in a test exists
out=$(tools/check_rows.sh --all)
[ -z "$out" ] || { fail "tools/check_rows.sh --all:"; echo "$out"; }
out=$(tools/check_rows.sh tests/unit/state_test.cpp 1 2 3 4 5 6 7 8 9 10 12 13 14 15 19 22 31 32)
[ -z "$out" ] || { fail "tools/check_rows.sh tests/unit/state_test.cpp:"; echo "$out"; }

# the two locale files define the same keys
out=$(tools/check_locale.sh) || { fail "tools/check_locale.sh:"; echo "$out"; }

exit $bad
