#!/bin/sh
# Wi-Fi access point for the phone (hostapd + dnsmasq): sh scripts/ap.sh start|stop
#
# Settings: <data>/ap.conf (shell variables; created with a random password on
# the first start; not in git). The phone gets an address but no gateway and
# no DNS, so iOS keeps using cellular for the internet (the shortcut's "expand
# URL") while talking to the car over Wi-Fi.
#
# The AP is an extra virtual interface ($IFACE, type AP) on the first Wi-Fi phy.
# A client connection on the same phy (iwd on wlan0: the uplink) is left alone:
# the chip runs one client + one AP on a single channel, so the AP takes the
# channel the client is on at start (CHANNEL in ap.conf when it is not
# connected). If the client later moves to another channel, the AP stops
# working: run stop + start again.
# Needs root (doas). Car mode runs it from /etc/s660/late as /usr/lib/s660/ap.sh with DATA=/data/sidecar.
set -eu
cd "$(dirname "$0")/.."
DATA=${DATA:-data}
CONF=$DATA/ap.conf
RUN=/run/s660-ap
NETD=/run/systemd/network/10-s660-ap.network

if [ ! -f "$CONF" ]; then
    pass=$(tr -dc 'a-km-z2-9' </dev/urandom | head -c 12)
    cat >"$CONF" <<EOF
IFACE=huap0
SSID=HU
PASS=$pass
ADDR=192.168.66.1
CHANNEL=6
EOF
    chmod 600 "$CONF"
    echo "created $CONF"
fi
case $CONF in /*) . "$CONF" ;; *) . "./$CONF" ;; esac

start() {
    [ -e /sys/class/net/$IFACE ] && { echo "$IFACE already exists (AP running? or a name in use: change IFACE in $CONF)" >&2; exit 1; }
    phy=$(ls /sys/class/ieee80211 | head -n1)
    # the channel of a connected client interface on this phy (an unconnected one can report a channel too:
    # brcmfmac on the Pi 5 says 34, which is not allowed for an AP in JP. connected = it has an ssid)
    for i in $(ls /sys/class/ieee80211/$phy/device/net 2>/dev/null); do
        c=$(iw dev "$i" info | awk '/type managed/ {m=1} /^\tssid / {s=1} /channel/ {ch=$2} END {if (m && s && ch) print ch}')
        [ -n "$c" ] && { CHANNEL=$c; echo "client $i is on channel $c: using it"; break; }
    done
    if [ "$CHANNEL" -gt 14 ]; then mode=a; else mode=g; fi
    doas mkdir -p $RUN
    doas iw phy "$phy" interface add "$IFACE" type __ap
    if systemctl is-active -q systemd-networkd 2>/dev/null; then
        printf '[Match]\nName=%s\n\n[Network]\nAddress=%s/24\nConfigureWithoutCarrier=yes\n' "$IFACE" "$ADDR" | doas tee $NETD >/dev/null
        doas networkctl reload
    fi
    doas tee $RUN/hostapd.conf >/dev/null <<EOF
interface=$IFACE
driver=nl80211
ssid=$SSID
hw_mode=$mode
channel=$CHANNEL
country_code=JP
ieee80211n=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=$PASS
EOF
    doas hostapd -B -P $RUN/hostapd.pid $RUN/hostapd.conf
    doas ip link set "$IFACE" up
    ip -4 addr show dev "$IFACE" | grep -q "$ADDR/" || doas ip addr add "$ADDR/24" dev "$IFACE"
    net=${ADDR%.*}
    # no router (3) / DNS (6) options: see the top
    doas dnsmasq --interface="$IFACE" --bind-interfaces --port=0 --except-interface=lo \
        --dhcp-range="$net.10,$net.100,12h" --dhcp-option=3 --dhcp-option=6 \
        --dhcp-leasefile=$RUN/leases --pid-file=$RUN/dnsmasq.pid
    echo "AP up: SSID $SSID, password $PASS, channel $CHANNEL, http://$ADDR:<port>/"
}

stop() {
    for p in hostapd dnsmasq; do
        [ -f $RUN/$p.pid ] && doas kill "$(cat $RUN/$p.pid)" 2>/dev/null || true
    done
    if [ -f $NETD ]; then
        doas rm -f $NETD
        doas networkctl reload
    fi
    doas iw dev "$IFACE" del 2>/dev/null || true
    doas rm -rf $RUN
    echo "AP down"
}

case ${1:-} in
start) start ;;
stop) stop ;;
*) echo "usage: $0 start|stop" >&2; exit 1 ;;
esac
