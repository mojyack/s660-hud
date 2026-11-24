#!/bin/sh
# Wi-Fi access point for the phone (hostapd + dnsmasq): sh scripts/ap.sh start|stop
#
# Settings: <data>/ap.conf (shell variables; created with a random password on
# the first start; not in git). The phone gets an address but no gateway and
# no DNS, so iOS keeps using cellular for the internet (the shortcut's "expand
# URL") while talking to the car over Wi-Fi.
#
# On a development host where iwd / systemd-networkd own the interface (this
# one), they are stopped / overridden while the AP runs and restored by stop.
# Needs root (doas).
set -eu
cd "$(dirname "$0")/.."
DATA=${DATA:-data}
CONF=$DATA/ap.conf
RUN=/run/s660-ap
NETD=/run/systemd/network/10-s660-ap.network

if [ ! -f "$CONF" ]; then
    pass=$(tr -dc 'a-km-z2-9' </dev/urandom | head -c 12)
    cat >"$CONF" <<EOF
IFACE=wlan1
SSID=HU
PASS=$pass
ADDR=192.168.66.1
CHANNEL=6
EOF
    chmod 600 "$CONF"
    echo "created $CONF"
fi
. "./$CONF"

start() {
    doas mkdir -p $RUN
    if systemctl is-active -q iwd 2>/dev/null; then
        doas systemctl stop iwd
        doas touch $RUN/restart-iwd
    fi
    # iwd deletes its interfaces when it stops: create one on the first phy
    if [ ! -e /sys/class/net/$IFACE ]; then
        doas iw phy "$(ls /sys/class/ieee80211 | head -n1)" interface add "$IFACE" type managed
    fi
    if systemctl is-active -q systemd-networkd 2>/dev/null; then
        printf '[Match]\nName=%s\n\n[Network]\nAddress=%s/24\nConfigureWithoutCarrier=yes\n' "$IFACE" "$ADDR" | doas tee $NETD >/dev/null
        doas networkctl reload
    fi
    doas tee $RUN/hostapd.conf >/dev/null <<EOF
interface=$IFACE
driver=nl80211
ssid=$SSID
hw_mode=g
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
    echo "AP up: SSID $SSID, password $PASS, http://$ADDR:<port>/"
}

stop() {
    for p in hostapd dnsmasq; do
        [ -f $RUN/$p.pid ] && doas kill "$(cat $RUN/$p.pid)" 2>/dev/null || true
    done
    doas ip addr del "$ADDR/24" dev "$IFACE" 2>/dev/null || true
    if [ -f $NETD ]; then
        doas rm -f $NETD
        doas networkctl reload
    fi
    if [ -f $RUN/restart-iwd ]; then
        doas iw dev "$IFACE" del 2>/dev/null || true # iwd makes its own
        doas systemctl start iwd
    fi
    doas rm -rf $RUN
    echo "AP down"
}

case ${1:-} in
start) start ;;
stop) stop ;;
*) echo "usage: $0 start|stop" >&2; exit 1 ;;
esac
