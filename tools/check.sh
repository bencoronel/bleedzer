#!/bin/sh
# Everything that says whether the code is right, here and in the workflow. Needs Blood on the PATH, clang and python3.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# At once, each with a store of its own: on the same one, the last to start cancels the others.
blood test --timeout 20 > "$tmp/test" 2>&1 & test=$!
blood lint --slot lint > "$tmp/lint" 2>&1 & lint=$!
# Without the desktop's library there is no tray, no keys and no notes, and nothing breaks.
(clang -std=c17 -D_GNU_SOURCE -Wall -Wextra -Ddlopen=no_lib -o "$tmp/nobus" desk/nobus_test.c desk/media.c desk/tray.c && "$tmp/nobus") > "$tmp/nobus.txt" 2>&1 & nobus=$!
bad=0
python3 tools/rules.py || bad=1
wait $nobus || { bad=1; cat "$tmp/nobus.txt"; }
wait $lint || { bad=1; cat "$tmp/lint"; }
wait $test || { bad=1; grep -v ' native$\|^query\|unprepared$' "$tmp/test"; }
tail -n 1 "$tmp/test"
[ $bad = 0 ] && echo "check: ok"
exit $bad
