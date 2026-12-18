#!/bin/sh
# Route the same pair of points with each s660-hud search condition and print
# length / time / cost, plus a short hash of the shape so that changed routes
# are easy to spot.
#
#   compare.sh <valhalla.json> <from_lat,from_lon> <to_lat,to_lon> [extra-auto-options-json]
#
# extra-auto-options-json is merged into every costing_options.auto, e.g.
#   '"hierarchy_limits":{"2":{"max_up_transitions":100000,"expand_within_distance":200000}}'
set -eu
CONFIG="$1"
FROM="$2"
TO="$3"
EXTRA="${4:-}"
BIN=$(cd "$(dirname "$0")" && pwd)/build/nav-route-test

from_lat=${FROM%,*}; from_lon=${FROM#*,}
to_lat=${TO%,*}; to_lon=${TO#*,}

run() {
    label="$1"
    opts="$2"
    if [ -n "$EXTRA" ]; then
        if [ -n "$opts" ]; then opts="$opts,$EXTRA"; else opts="$EXTRA"; fi
    fi
    req="{\"locations\":[{\"lat\":$from_lat,\"lon\":$from_lon},{\"lat\":$to_lat,\"lon\":$to_lon}],\"costing\":\"auto\",\"costing_options\":{\"auto\":{$opts}},\"directions_type\":\"none\"}"
    out=$("$BIN" "$CONFIG" "$req" 2>/dev/null) || { printf '%-22s FAILED\n' "$label"; return; }
    summary=$(printf '%s\n' "$out" | grep '^OK' | sed 's/^OK //')
    hash=$(printf '%s\n' "$out" | grep '^shape' | md5sum | cut -c1-8)
    turn=$(printf '%s\n' "$out" | grep '^turniness' | head -1 | sed 's/^turniness\[0\]=//; s/ deg\/km//')
    printf '%-20s %s turn=%sdeg/km shape=%s\n' "$label" "$summary" "$turn" "$hash"
}

run "default"             ''
run "use_tolls=0"         '"use_tolls":0'
run "exclude_tolls"       '"exclude_tolls":true'
run "winding_factor=0.5"  '"winding_factor":0.5'
run "winding_factor=1"    '"winding_factor":1'
run "wide_factor=0.5"     '"wide_factor":0.5'
run "wide_factor=1"       '"wide_factor":1'
run "winding+wide=1"      '"winding_factor":1,"wide_factor":1'
