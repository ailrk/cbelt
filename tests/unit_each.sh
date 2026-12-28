#!/usr/bin/env bash
# the unit tests where there is no fork: usage tests/unit_each.sh COMMAND...
# (wine dist/unit.exe, or node dist/unit.js). What must end the program is started
# once for each
set -u
ulimit -c 0 # what crashes here is meant to
out=$("$@" 2>/dev/null | tr -d '\r')
echo "$out"
grep -q ' checks, 0 failed$' <<<"$out" || { echo "✗ unit"; exit 1; }
fail=0 count=0
while read -r at name wanted; do
    count=$((count + 1))
    if "$@" "$at" >/dev/null 2>&1; then got=fine; else got=ends; fi
    [ "$got" = "$wanted" ] || { echo "$name: $got, and should be: $wanted"; fail=1; }
done < <("$@" list 2>/dev/null | tr -d '\r')
[ "$count" -gt 10 ] || { echo "✗ only $count to run alone"; exit 1; }
[ $fail = 0 ] && echo "✓ $count more, each alone"
exit $fail
