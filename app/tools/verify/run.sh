#!/bin/sh
# usage: tools/verify/run.sh NAME [s660-nav args...]
# Runs build-08/s660-nav (or $NAV_BIN) under /usr/bin/time -v, writes
# reports/08-final/NAME.log (ANSI colours stripped) and NAME.time.
set -u
name=$1; shift
bin=${NAV_BIN:-./build-08/s660-nav}
out=reports/08-final
mkdir -p "$out"
start=$(date +%s.%N)
/usr/bin/time -v -o "$out/$name.time" "$bin" "$@" 2>&1 | sed 's/\x1b\[[0-9;]*m//g' > "$out/$name.log"
rc=$?
end=$(date +%s.%N)
echo "exit=$(grep 'Exit status' "$out/$name.time" | awk '{print $3}') wall=$(echo "$end - $start" | bc) maxrss_kb=$(grep 'Maximum resident' "$out/$name.time" | awk '{print $6}')" >> "$out/$name.time"
tail -1 "$out/$name.time"
