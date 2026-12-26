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

# The linked module (src/link), the volume module and what they share.
# src/link/core is pure: only standard headers, which have no dot and no slash, and its own.
out=$(grep -rnE '^[[:space:]]*#[[:space:]]*include' src/link | grep '^src/link/core/' |
  grep -vE 'include[[:space:]]*(<[a-z0-9_]+>|"link/core/[^"]+")') &&
  fail "src/link/core includes something other than the standard library and itself:" && echo "$out"
# only src/link/net talks to the network
out=$(grep -rnE '#[[:space:]]*include[[:space:]]*[<"]curl/' src | grep -v '^src/link/net/') &&
  fail "curl included outside src/link/net:" && echo "$out"
# R119: the volume module takes nothing of the linked one and nothing of the network
out=$(grep -rnE '#[[:space:]]*include[[:space:]]*[<"]([^>"]*/)?(link|curl)/' src/core src/obs src/ui src/plugin-main.cpp) &&
  fail "the volume module includes link/ or curl/:" && echo "$out"
# src/shared stands below both modules
out=$(grep -rnE '#[[:space:]]*include[[:space:]]*[<"]([^>"]*/)?(link|core|obs|ui)/' src/shared) &&
  fail "src/shared includes a folder of one of the modules:" && echo "$out"

# the audio callback: no lock, no allocation, no logging, and exactly four libobs/os calls
out=$(grep -nE 'malloc|new |blog|jb_log|mutex|lock' src/obs/tap_cb.cpp) && fail "src/obs/tap_cb.cpp has a forbidden word:" && echo "$out"
calls=$(grep -ohE '\b(obs|os)_[a-z0-9_]+\(' src/obs/tap_cb.cpp | sort -u)
want=$'obs_get_audio_info(\nobs_source_active(\nobs_source_output_audio(\nos_gettime_ns('
[ "$calls" = "$want" ] || { fail "src/obs/tap_cb.cpp calls something other than the four allowed functions:"; echo "$calls"; }

# the microphone's capture callback of the linked module: the same words are forbidden, and only these libobs calls
out=$(grep -nE 'malloc|new |blog|jb_log|mutex|lock' src/link/obs/tap_cb.cpp) &&
  fail "src/link/obs/tap_cb.cpp has a forbidden word:" && echo "$out"
calls=$(grep -ohE '\b(obs|os)_[a-z0-9_]+\(' src/link/obs/tap_cb.cpp | sort -u)
want=$'obs_source_active(\nobs_source_get_audio_mixers(\nobs_source_get_volume('
[ "$calls" = "$want" ] || { fail "src/link/obs/tap_cb.cpp calls something other than the allowed functions:"; echo "$calls"; }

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

# the two locale files of each module define the same keys
out=$(tools/check_locale.sh) || { fail "tools/check_locale.sh:"; echo "$out"; }

exit $bad
