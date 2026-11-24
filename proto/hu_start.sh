#!/bin/sh
# Phone-side session start on a running session.py: PDI, PSN(state $1, default 0), CDR.
# usage: ./hu_start.sh [psn_state] [sock]
SOCK=${2:-/run/ftavn.sock}
q() { echo "$*" | socat -t3 - UNIX:$SOCK | cut -c1-110; }
APPID=$(python -c "print(b'jp.co.honda.s660'.ljust(128,b'\0').hex())")
q PDI 41647264 0e0000 00 $APPID 050104 00 050104 00
q PSN $APPID 0${1:-0} 050104 050104 00
q CDR
