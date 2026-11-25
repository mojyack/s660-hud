#!/bin/sh
# build-osmium.sh: fetch and build osmium-tool from source.
# osmium-tool is not in pacman. libosmium / protozero / boost are (pacman).
# Result binary: sidecar/third_party/osmium-tool/build/osmium
# Idempotent: if the binary already exists it does nothing.
set -eu

NAV_ROOT=$(cd "$(dirname "$0")/.." && pwd)
TP="$NAV_ROOT/third_party/osmium-tool"
SRC="$TP/src"
BUILD="$TP/build"
OSMIUM_TAG="v1.19.1"
OSMIUM_URL="https://github.com/osmcode/osmium-tool.git"

# The cmake build produces the real binary at build/src/osmium; build/osmium
# is only a shell wrapper. Test the real binary for the idempotency check.
OSMIUM_BIN="$BUILD/osmium"
OSMIUM_REAL="$BUILD/src/osmium"
if [ -x "$OSMIUM_REAL" ]; then
    echo "osmium already built: $OSMIUM_BIN"
    "$OSMIUM_BIN" --version | head -1
    exit 0
fi

mkdir -p "$TP"

# Clone (shallow, pinned tag) if not present.
if [ ! -d "$SRC/.git" ]; then
    rm -rf "$SRC"
    git clone --depth 1 --branch "$OSMIUM_TAG" "$OSMIUM_URL" "$SRC"
else
    echo "source already present at $SRC"
fi

# Configure + build out-of-tree.
cmake -S "$SRC" -B "$BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF \
    -G Ninja
cmake --build "$BUILD" -j2

echo "built: $OSMIUM_BIN"
"$OSMIUM_BIN" --version | head -1
