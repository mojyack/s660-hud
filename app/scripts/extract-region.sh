#!/bin/sh
# extract-region.sh: cut a region out of a large OSM PBF with osmium extract.
#
# Usage:
#   extract-region.sh <input.pbf> <region> [output.pbf]
#
#   <region> = "japan"  -> no extraction; output is the input as-is (symlink).
#   <region> = NAME     -> uses scripts/regions/NAME.geojson (or NAME.poly)
#                          as the boundary and extracts with strategy=smart.
#
# Defaults:
#   input    = nav/data/src/japan-latest.osm.pbf
#   output   = nav/data/<region>.osm.pbf
#
# Idempotent: if the output already exists and is newer than input+boundary,
# it is left as-is unless FORCE=1 is set in the environment.
#
# Swap the input PBF (e.g. a whole-country file) and add a matching
# scripts/regions/<name>.geojson to widen the coverage.
set -eu

NAV_ROOT=$(cd "$(dirname "$0")/.." && pwd)
OSMIUM="$NAV_ROOT/third_party/osmium-tool/build/osmium"

INPUT=${1:-"$NAV_ROOT/data/src/japan-latest.osm.pbf"}
REGION=${2:-"shikoku"}
OUTPUT=${3:-"$NAV_ROOT/data/${REGION}.osm.pbf"}
STRATEGY=${STRATEGY:-"smart"}

if [ ! -x "$OSMIUM" ]; then
    echo "error: osmium binary not found at $OSMIUM" >&2
    echo "       run scripts/build-osmium.sh first." >&2
    exit 1
fi
if [ ! -f "$INPUT" ]; then
    echo "error: input PBF not found: $INPUT" >&2
    exit 1
fi

# japan: no extraction, just expose the source as the output.
if [ "$REGION" = "japan" ]; then
    if [ "$(readlink -f "$INPUT")" = "$(readlink -f "$OUTPUT" 2>/dev/null || echo)" ]; then
        echo "region=japan: output already points at input ($OUTPUT)"
        exit 0
    fi
    ln -sf "$(readlink -f "$INPUT")" "$OUTPUT"
    echo "region=japan: linked $OUTPUT -> $INPUT"
    exit 0
fi

# Locate the boundary file.
BOUNDARY=""
for ext in geojson poly; do
    cand="$NAV_ROOT/scripts/regions/${REGION}.${ext}"
    if [ -f "$cand" ]; then
        BOUNDARY="$cand"
        break
    fi
done
if [ -z "$BOUNDARY" ]; then
    echo "error: no boundary file scripts/regions/${REGION}.{geojson,poly}" >&2
    exit 1
fi

# Skip if output is already up to date.
if [ "${FORCE:-0}" != "1" ] && [ -f "$OUTPUT" ] \
    && [ "$OUTPUT" -nt "$INPUT" ] && [ "$OUTPUT" -nt "$BOUNDARY" ]; then
    echo "up to date: $OUTPUT (set FORCE=1 to rebuild)"
    "$OSMIUM" fileinfo -e "$OUTPUT" 2>/dev/null | sed -n '1,40p' || true
    exit 0
fi

echo "extracting region='$REGION'"
echo "  input    = $INPUT"
echo "  boundary = $BOUNDARY"
echo "  strategy = $STRATEGY"
echo "  output   = $OUTPUT"

"$OSMIUM" extract \
    --polygon "$BOUNDARY" \
    --strategy "$STRATEGY" \
    --set-bounds \
    --overwrite \
    -o "$OUTPUT" \
    "$INPUT"

echo "done. summary:"
"$OSMIUM" fileinfo -e "$OUTPUT"
