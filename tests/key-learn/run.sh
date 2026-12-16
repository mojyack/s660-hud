#!/bin/sh
# usage: run.sh [BUILD_DIR]   (default sidecar/build; run where the binary runs)
# assigning keys through --script; passes when the app's "key K.." / "key learn" lines and the failed
# calls match the "#=" comments of script.txt
here=$(cd "$(dirname "$0")" && pwd)
sidecar=$here/../../sidecar
bin=${1:-$sidecar/build}/sidecar
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

# the real data, without the settings / music cache
mkdir "$tmp/data"
for f in "$sidecar"/data/*; do
    case $(basename "$f") in settings.json | music-cache.json) ;; *) ln -s "$(realpath "$f")" "$tmp/data/" ;; esac
done

"$bin" --display none --http-port 0 --data "$tmp/data" --script "$here/script.txt" --max-sim-time 40 > "$tmp/log" 2>&1
sed -n 's/.*#= //p' "$here/script.txt" > "$tmp/want"
sed -e 's/\x1b\[[0-9;]*m//g' "$tmp/log" | sed -n \
    -e 's/.* \(key K[1-3] = [0-9]*\)$/\1/p' \
    -e 's/.* \(key learn: .*\)$/\1/p' \
    -e 's/.* script: \([A-Z]* [^:]*: [0-9]*\) .*/\1/p' > "$tmp/got"
if diff "$tmp/want" "$tmp/got"; then
    echo "key-learn: ok ($(wc -l < "$tmp/want") lines)"
else
    echo "key-learn: FAILED (log: $tmp/log kept)"
    trap - EXIT
    exit 1
fi
