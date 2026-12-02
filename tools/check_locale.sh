#!/bin/bash
# The two locale files must define the same keys, and en-US must not be empty. Silent when they do.
set -eu
cd "$(dirname "$0")/.."
keys() { sed -n 's/^\([A-Za-z0-9_.]*\)=.*/\1/p' "data/locale/$1.ini" | sort; }
en=$(keys en-US)
ru=$(keys ru-RU)
[ -n "$en" ] || { echo "data/locale/en-US.ini has no keys"; exit 1; }
if [ "$en" != "$ru" ]; then
	diff <(echo "$en") <(echo "$ru") | sed 's/^</only in en-US:/; s/^>/only in ru-RU:/' | grep '^only'
	exit 1
fi
