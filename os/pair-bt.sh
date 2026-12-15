#!/bin/sh
# Pair a Bluetooth LE keyboard (the Free3) with this board, in normal mode (docs/os-image.md "Bluetooth"):
#   sh os/pair-bt.sh [NAME_PREFIX]   (default Free3; put the keyboard in pairing mode first)
# The keys go to /var/lib/bluetooth/<this board's adapter>/ on the root, which car mode reads (ro).
# Pairing is per adapter: the Zero 2W and the Pi 5 booting the same SD each need their own.
set -eu
prefix=${1:-Free3}
doas systemctl start bluetooth
sleep 1
bt() { bluetoothctl --agent NoInputNoOutput "$@"; }
bt pairable on >/dev/null
echo "scanning for $prefix* (60 s)"
dev=
i=0
while [ -z "$dev" ] && [ $i -lt 10 ]; do
    bt --timeout 6 scan le >/dev/null 2>&1 || true
    dev=$(bluetoothctl devices | awk -v p="$prefix" 'index($3, p) == 1 { print $2; exit }')
    i=$((i + 1))
done
[ -n "$dev" ] || { echo "no $prefix* found: is it in pairing mode?"; exit 1; }
echo "found $dev"
bluetoothctl info "$dev" | grep -q "Paired: yes" && bluetoothctl remove "$dev" >/dev/null && bt --timeout 6 scan le >/dev/null 2>&1 || true
{ echo "pair $dev"; sleep 10; echo "trust $dev"; sleep 2; } | bt >/dev/null 2>&1
bluetoothctl info "$dev" | grep -E "Name|Paired:|Bonded:|Trusted:|Connected:"
bluetoothctl info "$dev" | grep -q "Bonded: yes" || { echo "pairing failed"; exit 1; }
echo "ok: car mode connects it at boot"
