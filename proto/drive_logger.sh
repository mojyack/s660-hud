#!/bin/sh
# Keep a logging session alive across HU power cycles (engine start/stop).
# Restarts session.py and re-subscribes whenever no frame arrives for 6 s.
# usage: doas ./drive_logger.sh OUTDIR
# Shows a logging-health screen on the HU (status_screen.py) while data flows.
# HDMI=1: HUD is on HDMI -> no USB status screen and never ask the HU to switch to the app screen.
cd "$(dirname "$0")"
export GADGET_MAX_SPEED=${GADGET_MAX_SPEED:-high-speed}  # set full-speed for flaky wiring
OUT=$1; mkdir -p "$OUT"
q() { echo "$*" | socat -t3 - UNIX:/run/ftavn.sock >/dev/null 2>&1; }
APPID=$(python -c "print(b'jp.co.honda.s660'.ljust(128,b'\0').hex())")
n=0
while true; do
    n=$((n + 1)); LOG="$OUT/drive-$(date +%H%M%S)-$n.jsonl"
    pkill -9 -f '^python -u ./session.py' 2>/dev/null; sleep 1
    echo "" > /sys/kernel/config/usb_gadget/aoa/UDC 2>/dev/null
    python -u ./session.py --log "$LOG" --ackval CSN=1 $([ "$HDMI" = 1 ] || echo --status) --resets $((n - 1)) >> "$OUT/session.out" 2>&1 &
    # wait for hello reply (link up)
    for i in $(seq 1 60); do grep -q '"kind": "U"' "$LOG" 2>/dev/null && break; sleep 1; done
    # HDMI: skip the app handshake. With PDI/PSN the HU enters smartphone mode (IMR) and, getting no
    # images, stops RCN after ~3 s. CNR/CSR alone stream RCN continuously (VNN/VSN then don't come).
    [ "$HDMI" = 1 ] && sleep 1  # a CNR sent right after link-up can go unanswered
    if [ "$HDMI" != 1 ]; then
        q PDI 41647264 0e0000 00 $APPID 050104 00 050104 00
        q PSN $APPID 00 050104 050104 00
        q CDR
    fi
    # not in smartphone mode (no IMR) -> ask HU to bring the app screen up
    [ "$HDMI" = 1 ] || { sleep 3; grep -q '"cmd": "IMR"' "$LOG" || q PSN $APPID 02 050104 050104 00; }
    q CNR 02 6400 05; q CNR 02 6400 01; q CNR 02 6400 02; q CSR 02 01 0a00 ffffffff
    echo "$(date +%T) session $n up -> $LOG" >> "$OUT/watchdog.log"
    # count driving data only: ACKs to our status IMGs keep flowing even when subscriptions were lost
    rx() { grep -c '"cmd": "RCN"' "$LOG" 2>/dev/null || echo 0; }
    last=$(rx)
    while sleep 3; do   # restart when no RCN arrives for 3-6 s
        c=$(rx)
        [ "$c" = "$last" ] && { sleep 3; [ "$(rx)" = "$c" ] && break; }
        last=$c
    done
    echo "$(date +%T) session $n stalled, restarting" >> "$OUT/watchdog.log"
done
