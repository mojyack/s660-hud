#!/bin/sh
# usage: run.sh [BUILD_DIR]   (default sidecar/build; run where the binary runs)
# every cell of the key table (and the 60 s share expiry) through --script; passes when the app's "key" log
# lines, each with the key sound it played ([done] / [noop] / [none]), match the
# "#=" comments of script.txt
here=$(cd "$(dirname "$0")" && pwd)
sidecar=$here/../../sidecar
bin=${1:-$sidecar/build}/sidecar
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

# the real data, but empty saved places (the test adds one) and no settings / music cache
mkdir "$tmp/data"
for f in "$sidecar"/data/*; do
    case $(basename "$f") in places.json | settings.json | music-cache.json) ;; *) ln -s "$(realpath "$f")" "$tmp/data/" ;; esac
done
echo '[]' > "$tmp/data/places.json"

"$bin" --display none --http-port 0 --data "$tmp/data" --script "$here/script.txt" --max-sim-time 205 > "$tmp/log" 2>&1
sed -n 's/.*#= //p' "$here/script.txt" > "$tmp/want"
# each action with the key sound it played ("SE key-done" / "SE key-noop", logged
# just before the action's line), or none
sed -e 's/\x1b\[[0-9;]*m//g' "$tmp/log" | awk '
    / SE key-/ { se = $0; sub(/.* SE key-/, "", se); sub(/ .*/, "", se) }
    / key (left|center|right|center\+right) / { line = $0; sub(/.* key /, "", line); print line " [" (se == "" ? "none" : se) "]"; se = "" }
' > "$tmp/got"
if diff "$tmp/want" "$tmp/got"; then
    echo "key-control: ok ($(wc -l < "$tmp/want") actions)"
else
    echo "key-control: FAILED (log: $tmp/log kept)"
    trap - EXIT
    exit 1
fi
