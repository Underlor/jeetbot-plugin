#!/bin/sh
# usage: apt-install.sh <packages or .deb files>: apt-get update, then apt-get install without recommends, in up to three
# attempts. Each attempt runs apt-get update again and resolves the mirror anew, so an address that is out of sync with
# the index (a 404 on a file the index lists) can give way to another one; apt retries single downloads on top of that.
set -u
n=1
until apt-get update && apt-get install -y --no-install-recommends -o Acquire::Retries=3 "$@"; do
  [ "$n" -lt 3 ] || exit 1
  n=$((n + 1))
  echo "apt-install.sh: attempt $n of 3 in 10 s" >&2
  sleep 10
done
