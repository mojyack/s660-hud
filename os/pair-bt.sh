#!/bin/sh
# Pair a Free3 (Bluetooth LE keyboard) with this board (docs/keyboard-control.md "Pairing"):
#   sh os/pair-bt.sh [NAME_PREFIX]   (default Free3; put the Free3 in pairing mode first: power + k1 for 3 s)
# Run by the app for the phone UI (POST /bt/pair; in car mode as /usr/lib/s660/pair-bt.sh), or by hand in normal mode.
# The keys go to /var/lib/bluetooth/<adapter>/, /data/bluetooth once it exists (docs/os-image.md "Bluetooth").
# Progress on stdout, a line per step (the app reads them):
#   scan / pair ADDR NAME / ok ADDR NAME / fail REASON (nobluetooth, notfound, failed)
set -u
prefix=${1:-Free3}
fail() {
    echo "fail $1"
    exit 1
}
# normal mode: bluetoothd is a systemd service, maybe not started. car mode: /etc/s660/late runs it
if ! pgrep -x bluetoothd >/dev/null && [ -d /run/systemd/system ]; then
    doas systemctl start bluetooth && sleep 1
fi
pgrep -x bluetoothd >/dev/null || fail nobluetooth # bluetoothctl would wait for it forever
# --timeout only for scan: with it, other commands also run for the whole time
bt() { bluetoothctl "$@" 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g'; }
# `bluetoothctl devices [FILTER]`: the addresses and names (the lines of events printed meanwhile dropped)
devices() { bt devices "$@" | awk '$1 == "Device"'; }
bt show | grep -q "Powered: yes" || bt power on >/dev/null
bt show | grep -q "Powered: yes" || fail nobluetooth
bt pairable on >/dev/null

# the addresses that advertised in a scan of $1 s (bluetoothctl prints a [NEW] or [CHG] line for each)
scan() { bt --timeout "$1" scan le | awk '$1 != "[DEL]" { for(i = 1; i < NF; i++) if($i == "Device") print $(i + 1) }' | sort -u; }
# the Free3s among the addresses in $1
pick() {
    seen=$1
    for d in $(devices | awk -v p="$prefix" 'index($3, p) == 1 { print $2 }'); do
        echo "$seen" | grep -qx "$d" && echo "$d"
    done
}
# whether the address list $1 (a line or a word each) has $2
contains() { echo "$1" | tr ' ' '\n' | grep -qx "$2"; }

echo scan
dev=
stale= # bonded Free3s seen in a scan before
i=0
while [ -z "$dev" ] && [ $i -lt 10 ]; do
    found=$(pick "$(scan 6)")
    [ -n "$found" ] && echo "pair-bt: seen" $found >&2 # the app's log
    paired=$(devices Paired | awk '{ print $2 }')
    connected=$(devices Connected | awk '{ print $2 }')
    for d in $found; do
        if ! contains "$paired" "$d"; then
            dev=$d # a new one: the first
            break
        fi
        # bonded here, yet seen in a second scan and not connected: it forgot this host (its pairing mode).
        # bluetoothd connects a working bond as soon as it advertises, and it stays; a broken one keeps advertising,
        # connecting (bluetoothd tries the old keys) and dropping. not in every scan: an unchanged RSSI is not printed
        contains "$connected" "$d" && continue
        contains "$stale" "$d" && dev=$d
        stale="$stale $d"
    done
    i=$((i + 1))
done
[ -n "$dev" ] || fail notfound
name=$(bt info "$dev" | awk '$1 == "Name:" { print $2; exit }')
echo "pair $dev $name"
if bt info "$dev" | grep -q "Paired: yes"; then
    # the old keys go; the device object with them, so it is found again first
    bt remove "$dev" >/dev/null
    j=0
    while ! contains "$(scan 4)" "$dev" && [ $j -lt 5 ]; do j=$((j + 1)); done
fi
# Just Works: the agent accepts. trust: bluetoothd connects it whenever it advertises
{
    echo "pair $dev"
    j=0
    while [ $j -lt 20 ] && ! bluetoothctl info "$dev" 2>/dev/null | grep -q "Bonded: yes"; do
        sleep 1
        j=$((j + 1))
    done
    echo "trust $dev"
    sleep 1
} | bluetoothctl --agent NoInputNoOutput >/dev/null 2>&1
bt info "$dev" | grep -q "Bonded: yes" || fail failed
echo "ok $dev $name"
