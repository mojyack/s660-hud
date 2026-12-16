#!/bin/sh
# a stand-in for os/bt.sh (--bt-script): battery levels per address
case $1 in
battery)
    case $2 in
    aa:00:00:00:00:01) echo "battery $2 85" ;;
    aa:00:00:00:00:03) sleep 5 ;; # no answer within the app's wait
    esac
    ;;
esac
