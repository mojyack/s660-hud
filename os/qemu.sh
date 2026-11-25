#!/bin/sh
# Boot the SD image in QEMU (virt + virtio-gpu, docs/os-image.md): sh os/qemu.sh car|normal [WORK]
#   car / normal: the cmdline the firmware picks by GPIO26 (boot/cmdline.txt / cmdline-normal.txt in the image).
#   The Pi kernel cannot run on virt, so the kernel is linux-aarch64 from WORK/qemu-kernel
#   (build-image.sh with QEMU_KERNEL=WORK/qemu-kernel adds its modules to the image).
#   Serial console on stdio. QMP on WORK/qmp.sock: screendump with
#   echo '{"execute":"qmp_capabilities"}{"execute":"screendump","arguments":{"filename":"/tmp/s.ppm"}}' | socat - UNIX:WORK/qmp.sock
set -eu
MODE=${1:-car}
W=${2:-$HOME/build/s660-work/os}
IMG=$W/s660.img
case $MODE in
car) f=cmdline.txt ;;
normal) f=cmdline-normal.txt ;;
*) echo "usage: $0 car|normal [WORK]" >&2 && exit 1 ;;
esac
# serial0 is an alias the Pi firmware resolves; console=tty1 would put the console on the virtio-gpu
cmdline=$(mcopy -n -i "$IMG@@1M" "::$f" - | sed 's/serial0/ttyAMA0/')
cmdline="$cmdline ${QEMU_APPEND:-}" # e.g. loglevel=7 to see the boot log
exec qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 4 -m 512 \
    -kernel "$W/qemu-kernel/boot/Image" -append "$cmdline" \
    -drive file="$IMG",format=raw,if=virtio \
    -device virtio-gpu-pci,xres=720,yres=480 \
    -display none -serial mon:stdio -qmp unix:"$W/qmp.sock",server=on,wait=off \
    ${QEMU_EXTRA:-}
