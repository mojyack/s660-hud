#!/bin/sh
# Install the car mode (docs/os-image.md) into an Arch Linux ARM root: sh os/install-car.sh ROOT
#   ROOT/boot must be the boot partition (config.txt and the cmdlines are replaced).
#   Builds barebone-init (os/submodules/daemonfs, `submod clone` in os/) with SYSROOT (default /tmp/mnt/sd,
#   the dev Pi's root: any aarch64 Arch with gcc).
#   The app is not installed here: /opt/s660/sidecar (+ libsidecar-valhalla.so, ui/phone, ftavnd) is the
#   caller's (build-image.sh copies it, a clone of the dev Pi links it to the repo).
set -eu
OS=$(cd "$(dirname "$0")" && pwd)
R=$1
SYSROOT=${SYSROOT:-/tmp/mnt/sd}

D=$OS/submodules/daemonfs
T=$(mktemp)
clang++ --target=aarch64-unknown-linux-gnu --sysroot="$SYSROOT" -fuse-ld=lld -std=c++23 -O2 -static -s -o "$T" "$D/src/init.cpp" "$D/src/signal.cpp"
doas install -Dm755 "$T" "$R/usr/lib/s660/barebone-init"
rm -f "$T"
doas rm -rf "$R/etc/init"
doas cp -r "$OS/etc/init" "$R/etc/init"
doas install -Dm644 "$OS/etc/fstab" "$R/etc/fstab"
doas install -Dm644 "$OS/etc/fstab-car" "$R/etc/s660/fstab"
doas install -Dm755 "$OS/etc/app" "$R/etc/s660/app"
doas install -Dm755 "$OS/etc/late" "$R/etc/s660/late"
doas install -Dm755 "$OS/../sidecar/scripts/ap.sh" "$R/usr/lib/s660/ap.sh"
doas rm -f "$R/usr/lib/s660/bt.sh" "$R/usr/lib/s660/pair-bt.sh" # the app talks to bluetoothd over D-Bus now
doas mkdir -p "$R/data" "$R/boot"
doas install -dm700 "$R/var/lib/bluetooth" # the mount point for /data/bluetooth (/etc/s660/late)
doas cp "$OS"/boot/* "$R/boot/"

# the Pi 5's Wi-Fi nvram with btc_mode=3 (docs/os-image.md "Bluetooth"), found first through the cmdlines' firmware_class.path
FW=$R/usr/lib/s660/firmware/brcm
doas install -dm755 "$FW"
sed 's/^btc_mode=.*/btc_mode=3/' "$R/usr/lib/firmware/updates/brcm/brcmfmac43455-sdio.txt" |
    doas tee "$FW/brcmfmac43455-sdio.raspberrypi,5-model-b.txt" >/dev/null

# the 6.18.65 vc4 regression fix (memory: pi-vendor-kernel) from the dev Pi
for v in $(ls "$R/usr/lib/modules"); do
    fix=$SYSROOT/usr/lib/modules/$v/updates/drm_dma_helper.ko
    [ -e "$fix" ] && [ ! -e "$R/usr/lib/modules/$v/updates/drm_dma_helper.ko" ] &&
        doas install -Dm644 "$fix" "$R/usr/lib/modules/$v/updates/drm_dma_helper.ko"
done

# modroot: a module tree with only the modules for the first frame, decompressed (the kernel has no
# MODULE_DECOMPRESS), for `modprobe -d` in /etc/init/1
M=/usr/lib/s660/modroot
doas rm -rf "$R$M"
for v in $(ls "$R/usr/lib/modules"); do
    case $v in
    *-rpi) mods="i2c_bcm2835 i2c_brcmstb vc4 v3d" ;; # i2c: the HDMI DDC (bcm2835: Zero 2W, brcmstb: Pi 5), vc4 waits for it. v3d: the Pi 5 GPU
    *-ARCH) mods=virtio_gpu ;; # QEMU virt
    *) continue ;;
    esac
    doas depmod -b "$R" "$v"
    dst=$R$M/lib/modules/$v
    doas mkdir -p "$dst"
    # shellcheck disable=SC2086
    modprobe -d "$R" -S "$v" --show-depends -a $mods | awk '$1 == "insmod" && !seen[$2]++ { print $2 }' | while read -r ko; do
        name=$(basename "$ko" | sed 's/\.xz$//')
        case $ko in
        *.xz) xz -dc "$ko" | doas tee "$dst/$name" >/dev/null ;;
        *) doas cp "$ko" "$dst/$name" ;;
        esac
    done
    doas depmod -b "$R$M" "$v" 2>/dev/null # no modules.builtin: fine
done
