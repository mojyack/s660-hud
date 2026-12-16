#!/bin/sh
# The key control's Bluetooth keyboard (docs/keyboard-control.md "Pairing"):
#   sh os/bt.sh list          the paired devices
#   sh os/bt.sh scan          the devices around, as they are seen (60 s)
#   sh os/bt.sh pair ADDR     pair and trust ADDR, then remove every other paired device (one keyboard at a time)
#   sh os/bt.sh remove ADDR   unpair ADDR
#   sh os/bt.sh battery ADDR  the connected device's battery level
# Run by the app for the phone UI (in car mode as /usr/lib/s660/bt.sh), or by hand in normal mode.
# The keys go to /var/lib/bluetooth/<adapter>/, /data/bluetooth once it exists (docs/os-image.md "Bluetooth").
# Output, a line each (the app reads them):
#   dev ADDR NAME             list: a paired device
#   found ADDR KIND NAME      scan: a named device that is not connected (again when its name or kind changes);
#                             KIND: keyboard / input (another HID) / other
#   pair ADDR NAME            pair: started
#   ok ADDR NAME              pair: done
#   removed ADDR              pair, remove
#   battery ADDR PERCENT      battery: nothing if the device does not tell it
#   fail REASON               nobluetooth / failed / usage
set -uf # -f: no globbing of the words of scanned lines
fail() {
    echo "fail $1"
    exit 1
}
cmd=${1:-}
addr=${2:-}
case $cmd in
list | scan) ;;
pair | remove | battery) [ -n "$addr" ] || fail usage ;;
*) fail usage ;;
esac
bt() { bluetoothctl "$@" 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g'; }
# at each connection: only the query (bluetoothd is up, the adapter on)
if [ "$cmd" = battery ]; then
    pgrep -x bluetoothd >/dev/null || fail nobluetooth
    bt info "$addr" | awk -v a="$addr" '$1 == "Battery" && $2 == "Percentage:" { gsub(/[()]/, "", $4); print "battery " a " " $4; exit }'
    exit 0
fi
# normal mode: bluetoothd is a systemd service, maybe not started (list leaves it so). car mode: /etc/s660/late runs it
if [ "$cmd" != list ] && ! pgrep -x bluetoothd >/dev/null && [ -d /run/systemd/system ]; then
    doas systemctl start bluetooth && sleep 1
fi
pgrep -x bluetoothd >/dev/null || fail nobluetooth # bluetoothctl would wait for it forever
# --timeout only for scan: with it, other commands also run for the whole time
# `bluetoothctl devices [FILTER]`: "ADDR NAME" (the lines of events printed meanwhile dropped)
devices() { bt devices "$@" | awk '$1 == "Device" { sub(/^Device /, ""); print }'; }
bt show | grep -q "Powered: yes" || bt power on >/dev/null
bt show | grep -q "Powered: yes" || fail nobluetooth

# info ADDR -> "KIND NAME", nothing without a name (bluetoothctl's name is the address with dashes then)
describe() {
    bt info "$1" | awk -v dashed="$(echo "$1" | tr : -)" '
        $1 == "Name:" { sub(/^[ \t]*Name: /, ""); name = $0 }
        $1 == "Icon:" { icon = $2 }
        $1 == "Connected:" { conn = $2 }
        /UUID: Human Interface Device/ { hid = 1 }
        END {
            if(name == "" || name == dashed || conn == "yes") exit
            kind = icon == "input-keyboard" ? "keyboard" : (icon ~ /^input-/ || hid) ? "input" : "other"
            print kind " " name
        }'
}

case $cmd in
list)
    devices Paired | sed 's/^/dev /'
    ;;
scan)
    bt pairable on >/dev/null
    # LE and BR/EDR. a device is reported the first time it is seen, and again when its name or kind changes;
    # bluetoothctl prints an advertiser only when something about it changes (RSSI, ...)
    seen=" "
    bluetoothctl --timeout 60 scan on 2>/dev/null | sed -u 's/\x1b\[[0-9;]*m//g' | while IFS= read -r l; do
        set -- $l
        [ $# -ge 3 ] && [ "$2" = Device ] || continue
        [ "$1" = "[DEL]" ] && continue
        d=$3
        case "$seen" in
        *" $d "*) case "${4:-}" in Name: | Alias: | Icon: | Appearance: | UUIDs:) ;; *) continue ;; esac ;;
        *) seen="$seen$d " ;;
        esac
        # unnamed ("[NEW] Device ADDR AA-BB-...") until a name comes
        [ "$1" = "[NEW]" ] && [ "${4:-}" = "$(echo "$d" | tr : -)" ] && continue
        k=$(describe "$d")
        [ -n "$k" ] && echo "found $d $k"
    done
    ;;
pair)
    name=$(bt info "$addr" | awk '$1 == "Name:" { sub(/^[ \t]*Name: /, ""); print; exit }')
    echo "pair $addr $name"
    if bt info "$addr" | grep -q "Paired: yes"; then
        # paired here before (it forgot this host): the old keys go, the device object with them, so it is found again
        bt remove "$addr" >/dev/null
        j=0
        while [ $j -lt 5 ] && ! bt --timeout 4 scan on | grep -q "Device $addr"; do j=$((j + 1)); done
    fi
    # Just Works: the agent accepts. trust (only once bonded): bluetoothd connects it whenever it advertises.
    # bluetoothctl's results and errors go to stderr (the app's log)
    {
        echo "pair $addr"
        j=0
        while [ $j -lt 20 ] && ! bluetoothctl info "$addr" 2>/dev/null | grep -q "Bonded: yes"; do
            sleep 1
            j=$((j + 1))
        done
        bluetoothctl info "$addr" 2>/dev/null | grep -q "Bonded: yes" && echo "trust $addr"
        sleep 1
    } | bluetoothctl --agent NoInputNoOutput 2>&1 | sed -u 's/\x1b\[[0-9;]*m//g; s/\x1b\[K//g; s/^.*\] *//' |
        grep --line-buffered -E "^(Failed|Pairing|Attempting|Changing|.*Error|.*Bonded: yes)" | sed -u 's/^/bt.sh: /' >&2
    bt info "$addr" | grep -q "Bonded: yes" || fail failed
    echo "ok $addr $name"
    for d in $(devices Paired | awk '{ print $1 }'); do
        [ "$d" = "$addr" ] && continue
        bt remove "$d" >/dev/null
        echo "removed $d"
    done
    ;;
remove)
    bt remove "$addr" >/dev/null
    bt info "$addr" | grep -q "Paired: yes" && fail failed
    echo "removed $addr"
    ;;
esac
