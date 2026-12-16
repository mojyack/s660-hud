#!/bin/sh
# usage: run.sh [BUILD_DIR]   (default sidecar/build; run where the binary runs)
# the keyboard connect / disconnect toasts through --script; passes when the app's "keyboard toast" lines, each with
# the sound played, match the "#=" comments of script.txt
here=$(cd "$(dirname "$0")" && pwd)
sidecar=$here/../../sidecar
bin=${1:-$sidecar/build}/sidecar
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

mkdir "$tmp/data"
for f in "$sidecar"/data/*; do
    case $(basename "$f") in settings.json | music-cache.json) ;; *) ln -s "$(realpath "$f")" "$tmp/data/" ;; esac
done

"$bin" --display none --http-port 0 --data "$tmp/data" --bt-script "$here/bt.sh" --script "$here/script.txt" --max-sim-time 14 > "$tmp/log" 2>&1
sed -n 's/.*#= //p' "$here/script.txt" > "$tmp/want"
# the sound is logged just after the toast's line
sed -e 's/\x1b\[[0-9;]*m//g' "$tmp/log" | awk '
    / keyboard toast: / { if(line != "") print line " [none]"; line = $0; sub(/.* keyboard toast: /, "", line) }
    / SE kbd-/ { se = $0; sub(/.* SE /, "", se); sub(/ .*/, "", se); print line " [" se "]"; line = "" }
    END { if(line != "") print line " [none]" }
' > "$tmp/got"
if diff "$tmp/want" "$tmp/got"; then
    echo "kbd-toast: ok ($(wc -l < "$tmp/want") toasts)"
else
    echo "kbd-toast: FAILED (log: $tmp/log kept)"
    trap - EXIT
    exit 1
fi
