#!/bin/bash
# The two locale files of each module (data/, data-link/) must define the same keys, and en-US must not be empty. Silent
# when they do.
set -eu
cd "$(dirname "$0")/.."
keys() { sed -n 's/^\([A-Za-z0-9_.]*\)=.*/\1/p' "$1.ini" | sort; }
bad=0
for dir in data/locale data-link/locale; do
	en=$(keys "$dir/en-US")
	ru=$(keys "$dir/ru-RU")
	[ -n "$en" ] || { echo "$dir/en-US.ini has no keys"; bad=1; continue; }
	if [ "$en" != "$ru" ]; then
		diff <(echo "$en") <(echo "$ru") | sed "s|^<|only in $dir/en-US.ini:|; s|^>|only in $dir/ru-RU.ini:|" |
			grep '^only'
		bad=1
	fi
done
exit $bad
