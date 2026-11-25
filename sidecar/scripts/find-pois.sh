#!/bin/sh
# find-pois.sh: extract candidate demo-route points from a region PBF.
#
# Pulls named nodes of a few categories (railway/tram stations, town halls,
# public baths, rest areas / michi-no-eki, bridges) out of the region PBF,
# exports them to GeoJSON, and prints name + 6-decimal lat/lon for the
# places used by the nav demo routes. No online geocoder is used.
#
# Usage:
#   find-pois.sh [region.pbf]
# Default input: sidecar/data/shikoku.osm.pbf
#
# Output:
#   sidecar/data/pois.geojson   (all candidate points)
#   stdout                  (the selected demo points, name + coords)
set -eu

NAV_ROOT=$(cd "$(dirname "$0")/.." && pwd)
OSMIUM="$NAV_ROOT/third_party/osmium-tool/build/osmium"
INPUT=${1:-"$NAV_ROOT/data/shikoku.osm.pbf"}
WORK="$NAV_ROOT/data"
POIS_PBF="$WORK/pois.osm.pbf"
POIS_GEOJSON="$WORK/pois.geojson"

if [ ! -x "$OSMIUM" ]; then
    echo "error: osmium not built ($OSMIUM); run scripts/build-osmium.sh" >&2
    exit 1
fi
if [ ! -f "$INPUT" ]; then
    echo "error: region PBF not found: $INPUT" >&2
    exit 1
fi

# Candidate categories (nodes and ways; ways get a centroid on export).
"$OSMIUM" tags-filter --overwrite -o "$POIS_PBF" "$INPUT" \
    nw/railway=station,tram_stop,halt \
    nw/amenity=townhall,public_bath \
    nw/tourism=attraction,museum \
    nw/highway=rest_area,services \
    nw/shop=convenience \
    n/highway=motorway_junction \
    n/highway=traffic_signals \
    nw/man_made=bridge \
    w/bridge=yes

# Export to GeoJSON. Areas/lines are kept; pick-pois.py reduces them to a
# representative point (vertex average), so station buildings, onsen
# buildings and michi-no-eki mapped as areas are found too.
"$OSMIUM" export --overwrite -o "$POIS_GEOJSON" \
    --geometry-types=point,linestring,polygon \
    --add-unique-id=type_id \
    "$POIS_PBF"

echo "wrote $POIS_GEOJSON"
echo "---- selected demo points ----"

# Pick the specific demo points. Run Python isolated (-I): the GeoJSON is
# untrusted data, so no implicit module/cwd imports.
python3 -I "$NAV_ROOT/scripts/pick-pois.py" "$POIS_GEOJSON"
