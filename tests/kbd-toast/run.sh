#!/bin/sh
# usage: run.sh [BUILD_DIR]   (default sidecar/build; run where the binary runs). needs dbus-daemon, python-dbus, python-gobject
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

# bluetoothd: fake-bluez.py on a bus of its own, the app's "system bus"
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$tmp/bus
dbus_pid=$(dbus-daemon --session --fork --print-pid --address="$DBUS_SYSTEM_BUS_ADDRESS") || exit 1
python3 "$here/../fake-bluez/fake-bluez.py" "$here/devices.json" &
fake_pid=$!
trap 'kill $fake_pid $dbus_pid 2>/dev/null; rm -rf "$tmp"' EXIT
i=0
until busctl --address="$DBUS_SYSTEM_BUS_ADDRESS" status org.bluez > /dev/null 2>&1; do
    i=$((i + 1))
    [ $i -lt 100 ] || { echo "kbd-toast: fake bluetoothd did not start"; exit 1; }
    sleep 0.1
done

"$bin" --display none --http-port 0 --data "$tmp/data" --script "$here/script.txt" --max-sim-time 15 > "$tmp/log" 2>&1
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
    trap 'kill $fake_pid $dbus_pid 2>/dev/null' EXIT
    exit 1
fi
