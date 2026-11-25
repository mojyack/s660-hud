#!/bin/sh
# Build the map tile file (data/map/<name>.nmap) from an OSM extract.
#
#   sh scripts/build-maptiles.sh [input.osm.pbf] [name]
#     defaults: data/shikoku.osm.pbf, name = input basename without .osm.pbf
#
# Steps:
#   1. build tools/maptile (meson, tools/maptile/build)
#   2. download + unpack the sea polygons (osmdata.openstreetmap.de,
#      water-polygons-split-4326) into data/water/dl, once
#   3. clip them to the input's header bbox with ogr2ogr -> data/water/<name>-water.shp
#   4. run maptile -> data/map/<name>.nmap (written to .tmp, then renamed)
#
# Env: FORCE=1 rebuilds even if the output is newer than its inputs.
#      INDEX=...  osmium node index (default flex_mem; for all of Japan use
#                 INDEX=sparse_file_array,/tmp/nodes.idx; intermediates go to /tmp,
#                 the repo disk is slow)
set -eu
cd "$(dirname "$0")/.."

input=${1:-data/shikoku.osm.pbf}
name=${2:-$(basename "$input" | sed 's/\.osm\.pbf$//; s/\.pbf$//')}
out=data/map/$name.nmap
water_dir=data/water
water_zip=$water_dir/dl/water-polygons-split-4326.zip
water_full=$water_dir/dl/water-polygons-split-4326/water_polygons.shp
water_clip=$water_dir/$name-water.shp
osmium=third_party/osmium-tool/build/osmium

[ -f "$input" ] || { echo "no input: $input" >&2; exit 1; }
mkdir -p data/map "$water_dir/dl"

# 1. converter
if [ ! -f tools/maptile/build/build.ninja ]; then
    meson setup tools/maptile/build tools/maptile
fi
ninja -C tools/maptile/build -j3

# 2. sea polygons
if [ ! -f "$water_full" ]; then
    if [ ! -f "$water_zip" ]; then
        curl -fL -o "$water_zip.part" https://osmdata.openstreetmap.de/download/water-polygons-split-4326.zip
        mv "$water_zip.part" "$water_zip"
    fi
    (cd "$water_dir/dl" && bsdtar -xf water-polygons-split-4326.zip)
    sync "$water_full"
fi

# input bbox from the PBF header (osmium extract --set-bounds writes it)
bbox=""
if [ -x "$osmium" ]; then
    bbox=$("$osmium" fileinfo -g header.boxes "$input" 2>/dev/null | head -1 | tr -d '()' | tr -s ' ' ',')
fi
if [ -z "$bbox" ]; then
    echo "warning: no header bbox; using the whole data extent" >&2
fi

# 3. clip the sea polygons to the bbox
if [ -n "$bbox" ]; then
    if [ "${FORCE:-0}" = 1 ] || [ ! -f "$water_clip" ] || [ "$input" -nt "$water_clip" ]; then
        rm -f "$water_dir/$name-water".*
        spat=$(echo "$bbox" | tr ',' ' ')
        # shellcheck disable=SC2086
        ogr2ogr -f "ESRI Shapefile" "$water_clip" "$water_full" -spat $spat -clipsrc spat_extent
        sync "$water_dir/$name-water".*
    fi
    water=$water_clip
else
    water=$water_full
fi

# 4. tiles
if [ "${FORCE:-0}" != 1 ] && [ -f "$out" ] && [ "$out" -nt "$input" ] && [ "$out" -nt "$water" ] &&
    [ "$out" -nt tools/maptile/build/maptile ]; then
    echo "up to date: $out"
    exit 0
fi
set -- --water "$water" --index "${INDEX:-flex_mem}"
[ -n "$bbox" ] && set -- "$@" --bbox "$bbox"
mkdir -p ../var/logs
rc_file=../var/logs/maptile-$name.rc
{ /usr/bin/time -v tools/maptile/build/maptile "$@" "$input" "$out" 2>&1; echo $? > "$rc_file"; } |
    tee "../var/logs/maptile-$name.log" | grep -E '^\[maptile\]|Maximum resident|Elapsed'
rc=$(cat "$rc_file")
rm -f "$rc_file"
[ "$rc" = 0 ] || { echo "maptile failed (rc=$rc), see ../var/logs/maptile-$name.log" >&2; exit 1; }
ls -la "$out"
