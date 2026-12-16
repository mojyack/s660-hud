#!/bin/sh
# usage: run.sh [BUILD_DIR]   (default sidecar/build; run where the binary runs). needs dbus-daemon, python-dbus, python-gobject
# the phone UI's Bluetooth keyboard ops (docs/keyboard-control.md "Pairing") against fake-bluez on a bus of its own (the app's
# "system bus"): check.py drives /bt/* over HTTP and compares /state and the calls bluetoothd got
here=$(cd "$(dirname "$0")" && pwd)
sidecar=$here/../../sidecar
bin=${1:-$sidecar/build}/sidecar
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT

mkdir "$tmp/data"
for f in "$sidecar"/data/*; do
    case $(basename "$f") in settings.json | music-cache.json) ;; *) ln -s "$(realpath "$f")" "$tmp/data/" ;; esac
done

export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$tmp/bus
dbus_pid=$(dbus-daemon --session --fork --print-pid --address="$DBUS_SYSTEM_BUS_ADDRESS") || exit 1
port=$(python3 -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
# real time (the ops' limits are wall clock), long enough for check.py
NAV_FPS_CAP=60 "$bin" --display none --http-port "$port" --data "$tmp/data" --max-sim-time 600 > "$tmp/log" 2>&1 &
app_pid=$!
trap 'kill $app_pid $dbus_pid 2>/dev/null; rm -rf "$tmp"' EXIT

if python3 "$here/check.py" "$port" "$here/devices.json" "$tmp"; then
    echo "bt-pair: ok"
else
    echo "bt-pair: FAILED (app log: $tmp/log, calls: $tmp/calls kept)"
    trap 'kill $app_pid $dbus_pid 2>/dev/null' EXIT
    exit 1
fi
