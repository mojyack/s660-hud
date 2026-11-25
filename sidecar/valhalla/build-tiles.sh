#!/bin/sh
# Build Valhalla routing tiles from an OSM PBF.
#
#   build-tiles.sh <input.osm.pbf> <outdir>
#
# Produces, under <outdir>:
#   valhalla.json   - config (generated from valhalla.json.in by substitution)
#   tiles/          - the routing tiles (directory form)
#   tiles.tar       - the same tiles as a single tar extract (mmap-friendly,
#                     what the app should load via mjolnir.tile_extract)
#
# admin / timezone databases are NOT built (the config points at
# <outdir>/admin.sqlite and <outdir>/tz.sqlite; drop them there to use them).
# valhalla_build_timezones needs the spatialite CLI tools, which Arch does not
# package. Without them:
#   - driving side: with "use_admin_db": true and no admin db, every node ends up
#     drive_on_right = false, i.e. LEFT-hand traffic, which is what Japan needs
#     (checked with test/edge-stats). Do NOT set use_admin_db to false: then the
#     per-way default (drive_on_right = true) is used.
#   - no country/state names or per-country access overrides on edges, no
#     border-crossing penalties (irrelevant inside Japan).
#   - no timezone: depart_at / arrive_by time-dependent routing and local-time
#     ETAs in the response are unavailable (the app computes ETA itself).
# Plain auto routing, tolls, winding_factor and wide_factor all work without them.
#
# Tile building is memory hungry for large inputs; for shikoku/japan the caller
# should tune mjolnir.concurrency. This script defaults concurrency to 2.
set -eu

if [ $# -ne 2 ]; then
    echo "usage: $0 <input.osm.pbf> <outdir>" >&2
    exit 1
fi

INPUT=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
OUTDIR="$2"

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)          # sidecar/valhalla
NAV_DIR=$(cd "$SCRIPT_DIR/.." && pwd)              # app
PREFIX_DIR="$NAV_DIR/third_party/prefix"
export PATH="$PREFIX_DIR/bin:$PATH"
export LD_LIBRARY_PATH="$PREFIX_DIR/lib:${LD_LIBRARY_PATH:-}"

CONCURRENCY="${CONCURRENCY:-2}"
# default speeds for roads without a maxspeed tag (Japan; task 05). Valhalla's
# built-in defaults are US-like (rural trunk 90 km/h), which made mountain
# national roads look faster than the expressways.
DEFAULT_SPEEDS="${DEFAULT_SPEEDS:-$SCRIPT_DIR/default-speeds-japan.json}"

mkdir -p "$OUTDIR"
OUTDIR=$(cd "$OUTDIR" && pwd)
TILE_DIR="$OUTDIR/tiles"
TILE_TAR="$OUTDIR/tiles.tar"
CONFIG="$OUTDIR/valhalla.json"

echo "=== build-tiles: $INPUT -> $OUTDIR (concurrency $CONCURRENCY) ==="

# 1. config. Prefer the saved template; fall back to valhalla_build_config.
mkdir -p "$TILE_DIR"
if [ -f "$SCRIPT_DIR/valhalla.json.in" ]; then
    sed -e "s#@TILE_DIR@#$TILE_DIR#g" \
        -e "s#@TILE_EXTRACT@#$TILE_TAR#g" \
        -e "s#@CONCURRENCY@#$CONCURRENCY#g" \
        -e "s#@ADMIN_DB@#$OUTDIR/admin.sqlite#g" \
        -e "s#@TZ_DB@#$OUTDIR/tz.sqlite#g" \
        -e "s#@DEFAULT_SPEEDS@#$DEFAULT_SPEEDS#g" \
        "$SCRIPT_DIR/valhalla.json.in" > "$CONFIG"
else
    valhalla_build_config \
        --mjolnir-tile-dir "$TILE_DIR" \
        --mjolnir-tile-extract "$TILE_TAR" \
        --mjolnir-concurrency "$CONCURRENCY" > "$CONFIG"
fi

# 2. tiles (time + peak RSS go to <outdir>/build-tiles-time.log if GNU time exists)
echo "--- valhalla_build_tiles ---"
TIME=""
if [ -x /usr/bin/time ]; then
    TIME="/usr/bin/time -v -o $OUTDIR/build-tiles-time.log"
fi
rm -f "$TILE_TAR"  # a stale extract would shadow the new tile dir
$TIME valhalla_build_tiles -c "$CONFIG" "$INPUT"

# 3. tar extract (mmap-friendly single file for the app)
echo "--- valhalla_build_extract ---"
valhalla_build_extract -c "$CONFIG" -v

echo "=== done. config: $CONFIG  tiles: $TILE_DIR  extract: $TILE_TAR ==="
