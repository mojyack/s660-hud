#!/bin/sh
# Drive session: FTAvn logging (full-speed USB, no USB screen) + HDMI HUD fed from the newest log.
# usage: ./drive_hud.sh [OUTDIR]   (default var/drives/YYYYMMDD-HHMM)   stop: ./drive_hud.sh stop
cd "$(dirname "$0")"
if [ "$1" = stop ]; then
    [ -f /tmp/drive_hud.pid ] && kill "$(cat /tmp/drive_hud.pid)"; rm -f /tmp/drive_hud.pid
    doas pkill -f '^/bin/sh ../drive_logger.sh'; doas pkill -f '^python -u ./session.py'; pkill -f '^python3 ./rcn_feed.py'; pkill -x hud
    exit 0
fi
echo $$ > /tmp/drive_hud.pid
OUT=$(realpath -m "${1:-../../var/drives/$(date +%Y%m%d-%H%M)}"); mkdir -p "$OUT"
doas env HDMI=1 GADGET_MAX_SPEED=full-speed ../drive_logger.sh "$OUT" >> "$OUT/drive_logger.out" 2>&1 &
while true; do   # keep the HUD up (crash, sway restart...)
    ./rcn_feed.py --follow-dir "$OUT" 2>>"$OUT/feed.err" | ./hud -f --stdin >> "$OUT/hud.out" 2>&1
    echo "$(date +%T) hud exited ($?), restarting" >> "$OUT/hud.out"; pkill -f "^python3 ./rcn_feed.py --follow-dir $OUT"; sleep 2
done
