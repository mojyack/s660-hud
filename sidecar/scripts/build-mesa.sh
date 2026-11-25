#!/bin/bash
# Minimal Mesa for the app: gallium vc4 (Zero 2W) + v3d (Pi 5 render node),
# GLES2 + EGL (drm / wayland / surfaceless) + GBM, no LLVM, no glvnd.
# The system Mesa pulls in libLLVM (171 MB) and read ~50 MB from the SD card at
# startup; this cut the cold-boot first frame from 3.6 s to 1.6 s on the Zero 2W.
#
# Cross build on the x86 host (the Zero 2W cannot compile it) against the Pi
# rootfs at /tmp/mnt/sd (AGENTS.md "pattern A"), then install only the runtime
# libraries into the Pi's /usr/local/lib over ssh. /usr/local/lib is not in
# ld.so.conf: only the sidecar executable finds them (RUNPATH, meson.build), the
# rest of the system - also the Pi 5 desktop booting the same disk - keeps the
# system Mesa. No headers / .pc are installed, so builds on the Pi do not see it.
#
#   scripts/build-mesa.sh [WORKDIR] (default ~/build/s660-mesa; PI=host for ssh)
set -euo pipefail

VERSION=26.3.1 # the system Mesa's version
WORK=${1:-$HOME/build/s660-mesa}
PI=${PI:-192.168.130.116}
SYSROOT=/tmp/mnt/sd

mkdir -p "$WORK/dl"
cd "$WORK"
if [ ! -d mesa-$VERSION ]; then
    curl -sSfL -o dl/mesa-$VERSION.tar.xz https://archive.mesa3d.org/mesa-$VERSION.tar.xz
    curl -sSfL -o dl/mesa-$VERSION.tar.xz.sig https://archive.mesa3d.org/mesa-$VERSION.tar.xz.sig
    gpg --keyserver hkps://keyserver.ubuntu.com --auto-key-retrieve --verify dl/mesa-$VERSION.tar.xz.sig dl/mesa-$VERSION.tar.xz
    tar xf dl/mesa-$VERSION.tar.xz
fi

cat >cross.ini <<INI
[constants]
sysroot = '$SYSROOT'
target = ['--target=aarch64-unknown-linux-gnu', '--sysroot=' + sysroot]

[binaries]
c = 'clang'
cpp = 'clang++'
ar = 'llvm-ar'
strip = 'llvm-strip'
pkg-config = 'pkgconf'
llvm-config = '/nonexistent'

[built-in options]
c_args = target
cpp_args = target
# libEGL / libgbm find this build's libgallium in /usr/local/lib, not the system one
c_link_args = target + ['-fuse-ld=lld', '-Wl,-rpath,/usr/local/lib']
cpp_link_args = target + ['-fuse-ld=lld', '-Wl,-rpath,/usr/local/lib']

[properties]
sys_root = sysroot
pkg_config_libdir = [sysroot + '/usr/lib/pkgconfig', sysroot + '/usr/share/pkgconfig']

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'cortex-a53'
endian = 'little'
INI

if [ ! -d build ]; then
    meson setup build mesa-$VERSION --cross-file cross.ini --prefix=/usr/local --libdir=lib --buildtype=release -Db_ndebug=true \
        -Dgallium-drivers=vc4,v3d -Dvulkan-drivers= -Dllvm=disabled -Dglvnd=disabled -Dplatforms=wayland \
        -Dopengl=false -Dgles1=disabled -Dgles2=enabled -Degl=enabled -Dgbm=enabled -Dglx=disabled -Dxmlconfig=disabled \
        -Dlibunwind=disabled -Dvalgrind=disabled -Dlmsensors=disabled -Dzstd=enabled -Dtools= -Dbuild-tests=false \
        -Dgallium-va=disabled -Dgallium-extra-hud=false -Dvideo-codecs= -Dgallium-rusticl=false -Dmicrosoft-clc=disabled \
        -Dteflon=false -Dhtml-docs=disabled
fi
ninja -C build
rm -rf stage
DESTDIR="$WORK/stage" meson install -C build --no-rebuild >/dev/null
cd stage
tar c usr/local/lib/libEGL.so.1* usr/local/lib/libGLESv2.so.2* usr/local/lib/libgbm.so.1* usr/local/lib/libgallium-*.so usr/local/lib/gbm |
    ssh "$PI" 'doas tar x --no-same-owner -C /'
echo "installed into $PI:/usr/local/lib"
