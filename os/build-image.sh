#!/bin/sh
# Build the s660 SD image (docs/os-image.md): sh os/build-image.sh [WORK]
#   WORK (default ~/build/s660-work/os, keep it off the SD-backed repo disk) gets root/ (the rootfs) and s660.img.
#   DATA=DIR: the app's data dir for /data/sidecar (default: empty, the app runs on stubs).
#   QEMU_KERNEL=DIR adds the modules of an extracted linux-aarch64 package (os/qemu.sh) to the image.
# Needs: arch-install-scripts, qemu-user-static-binfmt, dosfstools, mtools, e2fsprogs, clang, lld.
# The app is taken from sidecar/build-cross and ftavn/build-cross (cross-build them first).
set -eu
OS=$(cd "$(dirname "$0")" && pwd)
REPO=$(dirname "$OS")
W=${1:-$HOME/build/s660-work/os}
R=$W/root
SYSROOT=${SYSROOT:-/tmp/mnt/sd} # for building init (any aarch64 Arch with gcc)
PKGS="base linux-rpi raspberrypi-bootloader firmware-raspberrypi mesa alsa-lib libpng freetype2 libvorbis libjpeg-turbo
      libsoxr wayland protobuf lz4 libtiff libgeotiff noto-fonts-cjk iwd openssh opendoas archlinuxarm-keyring bluez bluez-utils"
mkdir -p "$W"

# rootfs: pacstrap with the Arch Linux ARM repos and keyring
if [ ! -e "$R/usr/bin/pacman" ]; then
    mkdir -p "$W/gnupg" "$W/cache"
    printf 'Server = http://de.mirror.archlinuxarm.org/$arch/$repo\nServer = http://dk.mirror.archlinuxarm.org/$arch/$repo\n' >"$W/mirrorlist"
    cat >"$W/pacman.conf" <<EOF
[options]
Architecture = aarch64
SigLevel = Required DatabaseOptional
GPGDir = $W/gnupg
CacheDir = $W/cache
ParallelDownloads = 8
[core]
Include = $W/mirrorlist
[extra]
Include = $W/mirrorlist
[alarm]
Include = $W/mirrorlist
EOF
    doas pacman-key --gpgdir "$W/gnupg" --init
    doas pacman-key --gpgdir "$W/gnupg" --populate-from "$SYSROOT/usr/share/pacman/keyrings" --populate archlinuxarm
    doas mkdir -p "$R"
    # shellcheck disable=SC2086
    doas pacstrap -C "$W/pacman.conf" -M -G "$R" $PKGS
fi

# car mode, and the image's own settings
if [ -n "${QEMU_KERNEL:-}" ]; then
    doas cp -a "$QEMU_KERNEL"/usr/lib/modules/* "$R/usr/lib/modules/"
fi
SYSROOT=$SYSROOT sh "$OS/install-car.sh" "$R"
echo s660 | doas tee "$R/etc/hostname" >/dev/null
doas ln -sfn /usr/share/zoneinfo/Asia/Tokyo "$R/etc/localtime" # JST: the app's clock (nav ETA) is local time
doas passwd -R "$R" -d root >/dev/null # normal mode: serial / tty login without password (no network service is enabled)
doas systemctl --root="$R" enable bluetooth.service # normal mode: the key control's keyboard (the app never starts bluetoothd)

# app
B=$REPO/sidecar/build-cross
doas install -Dm755 "$B/sidecar" "$B/libsidecar-valhalla.so" -t "$R/opt/s660"
doas mkdir -p "$R/opt/s660/ui"
doas cp -rT "$REPO/ui/phone" "$R/opt/s660/ui/phone"
F=$REPO/ftavn/build-cross/ftavnd
[ -e "$F" ] && doas install -Dm755 "$F" -t "$R/opt/s660" || echo "no $F: car mode runs without ftavnd"

# disk image: p1 boot (vfat), p2 root (ext4, ro in car mode), p3 data (ext4)
BOOT_MB=256 ROOT_MB=4096 DATA_MB=512
IMG=$W/s660.img
rm -f "$IMG" "$W/p1" "$W/p2" "$W/p3"
truncate -s $((1 + BOOT_MB + ROOT_MB + DATA_MB))M "$IMG"
sfdisk -q "$IMG" <<EOF
label: dos
label-id: 0x5660c0de
1MiB ${BOOT_MB}MiB c
- ${ROOT_MB}MiB 83
- ${DATA_MB}MiB 83
EOF
truncate -s ${BOOT_MB}M "$W/p1"
mkfs.vfat -n S660-BOOT "$W/p1" >/dev/null
doas mcopy -s -i "$W/p1" "$R"/boot/* ::
truncate -s ${ROOT_MB}M "$W/p2"
doas mkfs.ext4 -q -L s660-root -d "$R" -E root_owner=0:0 "$W/p2"
truncate -s ${DATA_MB}M "$W/p3"
# DATA=DIR: the app's data dir (maps, valhalla tiles), copied to /data/sidecar
doas rm -rf "$W/data" && mkdir -p "$W/data/sidecar"
[ -n "${DATA:-}" ] && cp -rL "$DATA"/. "$W/data/sidecar/"
# the app writes there by temp file + rename: uid 1000 (mojyack, normal mode) needs the dir, car mode runs as root
doas chown 1000:1000 "$W/data/sidecar"
# no lazy init: otherwise the first mount at boot took 22 s in QEMU
doas mkfs.ext4 -q -L s660-data -d "$W/data" -E root_owner=0:0,lazy_itable_init=0,lazy_journal_init=0 "$W/p3"
doas chown "$(id -u):$(id -g)" "$W/p2" "$W/p3"
dd if="$W/p1" of="$IMG" bs=1M seek=1 conv=notrunc status=none
dd if="$W/p2" of="$IMG" bs=1M seek=$((1 + BOOT_MB)) conv=notrunc status=none
dd if="$W/p3" of="$IMG" bs=1M seek=$((1 + BOOT_MB + ROOT_MB)) conv=notrunc status=none
rm -f "$W/p1" "$W/p2" "$W/p3"
echo "$IMG"
