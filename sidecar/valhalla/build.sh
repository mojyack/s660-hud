#!/bin/bash
# Fetch, patch, build and install the s660-hud Valhalla fork.
#
# Reproducible from nothing: clones upstream valhalla at the pinned commit
# (upstream-commit), applies the patches in patches/, then configures, builds
# (-j2, for the weak PSU / limited RAM) and installs into third_party/prefix/.
#
# Idempotent / resumable: re-running skips steps already done. To force a clean
# rebuild, remove sidecar/third_party/valhalla and sidecar/third_party/prefix first.
#
# Env overrides: JOBS (default 2), BUILD_TYPE (default Release),
# BUILD_DIR / PREFIX_DIR (default third_party/valhalla/build, third_party/prefix),
# CROSS=1: cross build on the x86 host for the Pi (cross-toolchain.cmake; the
# Zero 2W cannot compile it). The protoc of the sysroot runs under qemu-user.
set -euo pipefail

# --- paths -----------------------------------------------------------------
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)          # sidecar/valhalla
NAV_DIR=$(cd "$SCRIPT_DIR/.." && pwd)              # app
SRC_DIR="$NAV_DIR/third_party/valhalla"
BUILD_DIR="${BUILD_DIR:-$SRC_DIR/build}"
PREFIX_DIR="${PREFIX_DIR:-$NAV_DIR/third_party/prefix}"
LOG="$NAV_DIR/../var/logs/valhalla-build.log"
PATCH_DIR="$SCRIPT_DIR/patches"
UPSTREAM_COMMIT=$(cat "$SCRIPT_DIR/upstream-commit")
UPSTREAM_URL="https://github.com/valhalla/valhalla"

JOBS="${JOBS:-2}"
BUILD_TYPE="${BUILD_TYPE:-Release}"

mkdir -p "$NAV_DIR/../var/logs"

echo "=== valhalla build.sh: commit $UPSTREAM_COMMIT, -j$JOBS, $BUILD_TYPE ==="

# --- 1. clone (recursive; valhalla uses git submodules) --------------------
if [ ! -d "$SRC_DIR/.git" ]; then
    echo "--- cloning $UPSTREAM_URL ---"
    git clone "$UPSTREAM_URL" "$SRC_DIR"
    git -C "$SRC_DIR" checkout "$UPSTREAM_COMMIT"
    git -C "$SRC_DIR" submodule update --init --recursive
else
    echo "--- source already present at $SRC_DIR (skipping clone) ---"
    # make sure we are on the pinned commit
    if [ "$(git -C "$SRC_DIR" rev-parse HEAD)" != "$UPSTREAM_COMMIT" ]; then
        echo "WARNING: HEAD != pinned commit. Not touching a dirty tree automatically." >&2
    fi
fi

# --- 2. apply patches (skip any already applied) ---------------------------
for p in "$PATCH_DIR"/*.patch; do
    [ -e "$p" ] || continue
    name=$(basename "$p")
    if git -C "$SRC_DIR" apply --reverse --check "$p" >/dev/null 2>&1; then
        echo "--- patch already applied: $name ---"
    elif git -C "$SRC_DIR" apply --check "$p" >/dev/null 2>&1; then
        echo "--- applying patch: $name ---"
        git -C "$SRC_DIR" apply "$p"
    else
        echo "ERROR: patch does not apply cleanly: $name" >&2
        exit 1
    fi
done

# --- 3. configure ----------------------------------------------------------
echo "--- configuring (cmake) ---"
CROSS_ARGS=()
if [ "${CROSS:-0}" = 1 ]; then
    CROSS_ARGS=(--toolchain "$SCRIPT_DIR/cross-toolchain.cmake")
    export QEMU_LD_PREFIX=/tmp/mnt/sd
fi
# PIC: the app loads ValhallaRouter as a shared module (libsidecar-valhalla.so)
cmake -S "$SRC_DIR" -B "$BUILD_DIR" -G Ninja "${CROSS_ARGS[@]}" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DCMAKE_INSTALL_PREFIX="$PREFIX_DIR" \
    -DENABLE_DATA_TOOLS=ON \
    -DENABLE_SERVICES=OFF \
    -DENABLE_HTTP=OFF \
    -DENABLE_PYTHON_BINDINGS=OFF \
    -DENABLE_NODE_BINDINGS=OFF \
    -DENABLE_TESTS=OFF \
    -DENABLE_BENCHMARKS=OFF \
    -DENABLE_CCACHE=OFF \
    -DENABLE_SINGLE_FILES_WERROR=OFF

# --- 4. build + install ----------------------------------------------------
echo "--- building (this can take > 1 hour) ; log: $LOG ---"
echo "BUILD START: $(date)" >> "$LOG"
# /usr/bin/time (pacman: time) records wall time and peak RSS of the largest
# single compiler process ("Maximum resident set size").
TIME=""
if [ -x /usr/bin/time ]; then
    TIME="/usr/bin/time -v -o $NAV_DIR/../var/logs/valhalla-build-time.log"
fi
$TIME nice -n 10 cmake --build "$BUILD_DIR" -j"$JOBS" >> "$LOG" 2>&1
echo "BUILD OK: $(date)" >> "$LOG"
cmake --install "$BUILD_DIR" >> "$LOG" 2>&1
echo "INSTALL OK: $(date)" >> "$LOG"

echo "=== done. prefix: $PREFIX_DIR ==="
