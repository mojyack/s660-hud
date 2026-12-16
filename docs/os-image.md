# SD image (fast boot)

An Arch Linux ARM image for the Pi Zero 2W. Goal: the first UI frame within 5 s of the kernel starting. Files are in `os/`.

## Layout
- **rootfs**: official Arch Linux ARM packages only (`pacstrap`; `linux-rpi`, mesa, ...). The init is daemonfs's barebone-init (`os/submodules/daemonfs`, fetched with submod, statically linked)
  with shell scripts as its stages (`os/etc/init/`)
- **Partitions** (MBR, disk ID `5660c0de`):

  | # | use | FS | car mode | normal mode |
  |---|---|---|---|---|
  | 1 | `/boot` (firmware, kernel, `config.txt`) | vfat | not mounted | rw |
  | 2 | `/` | ext4 | **ro** (survives the power cut at ACC OFF) | rw |
  | 3 | `/data` (settings, saved places, logs, maps; the app's `--data` is `/data/sidecar`) | ext4 | rw | rw |

- **Mode switch**: the firmware's `[gpio26=1]` condition (`os/boot/config.txt`). The firmware chooses, so normal mode is reachable even with a broken init
  - GPIO26 (pin 37) open -> **car mode**: `cmdline.txt` (`init=/usr/lib/s660/barebone-init ro quiet`, no initramfs), dwc2 as peripheral (the HU)
  - GPIO26 tied to 3V3 (pin 17) at power on -> **normal mode**: `cmdline-normal.txt` (systemd, rw, initramfs), dwc2 as host. For maintenance, `pacman -Syu`, map updates.
    root has no password (no network service is enabled)
  - Only the Zero 2W (`[pi02]`) reads GPIO26. The Pi 5 (`[pi5]`, development) is always in normal mode without a jumper (with the jumper its bootloader stops with a red LED).
    To try car mode on a Pi 5 use tryboot ("Debugging" below)
- **Car-mode init**: barebone-init runs `/etc/init/1` -> `2` -> `3` in order (each after the previous ends)
  1. `/etc/init/1`: `mount -a` with `/etc/s660/fstab` (proc, sys, run, tmp, devpts and `/data` = `PARTUUID=5660c0de-03`).
     Loads the modules the first frame needs with `modprobe -d /usr/lib/s660/modroot` (Zero 2W: `i2c_bcm2835` and `vc4`;
     Pi 5: `i2c_brcmstb`, `v3d`, `vc4` (the Pi 5's vc4 only displays; GL is v3d), told apart by `bcm2712` in `/proc/device-tree/compatible`).
     i2c is the HDMI DDC: without it vc4 does not bring up HDMI, so there is neither picture nor sound (`/sys/kernel/debug/devices_deferred` lists `soc:gpu`); with no udev nothing loads it automatically.
     modroot is a tree of only the modules, decompressed at build time (the kernel lacks `MODULE_DECOMPRESS`); 22 for both boards; virtio-gpu for QEMU.
     HDMI audio is chosen by `/etc/s660/app` (Zero 2W `vc4hdmi`, Pi 5 HDMI0 `vc4hdmi0`). The Pi 5's dwc2 (USB-C) is OTG without an overlay, so the HU gadget works as is
  2. `/etc/init/2`: runs `/etc/s660/app` (a shell script of environment and arguments; per-board environment goes in `/data/sidecar/env`,
     e.g. `NAV_DRM_MODE=1280x720` for a development PC monitor where 720x480 flickers; harmless on the HU, which has no 1280x720 mode and keeps its preferred 720x480)
     in a loop that restarts it 1 s after it exits, and runs `/etc/s660/late` (Wi-Fi and gadget modules, configfs, ftavnd, the Wi-Fi AP and sshd).
     late runs at the lowest CPU and I/O priority (`nice -n 19 ionice -c 3`) so it does not compete with the app's start for CPU and SD; ftavnd and sshd are put back to normal priority.
     The AP is `ap.sh` (`/usr/lib/s660/ap.sh`, SSID `HU`, password in `/data/sidecar/ap.conf`), for the phone UI and maintenance. Once joined: `ssh mojyack@192.168.66.1` (keys only).
     Output goes to `/dev/kmsg` (`dmesg`, on the kernel's time axis).
     For the logs (below), init/2 picks the directory and late starts `dmesg -w` and ftavnd's recording
  3. `/etc/init/3`: shutdown (unmount `/data`). barebone-init then powers off (or reboots after `kill -USR2 1`).
     To end stage 2: `kill $(cat /run/s660-stage2.pid)`
- udev, systemd and initramfs are not on the path to the first frame. A shell is (stages 1 and 2, one `mount` and one `modprobe`)
- **Clock**: time zone JST (`/etc/localtime` -> `Asia/Tokyo`, made by `build-image.sh`). The Zero 2W has no RTC and car mode has no NTP,
  so the system clock is meaningless. Navigation times (ETA, arrival) use the GNSS RMC date and time (unknown until the receiver gives it, and the ETA stays "measuring"; the system clock is never used)
- **Logs** (on by default): every boot leaves `/data/log/N/` (1, 2, ...; numbered because there is no RTC: the previous maximum + 1) so what happened in the car can be read in normal mode.
  Switched in `/data/sidecar/env`:
  - `S660_LOG=on` (default) / `off`: off writes nothing to `/data/log` (output only to `/dev/kmsg`; no ftavnd `--log-dir`, no app `--gnss-log`)
  - `S660_LOG_MIN_FREE=2G` (default; `K` `M` `G` or KiB): at boot, late deletes the oldest boots' directories while `/data` has less free space than this
    (never the current boot's; the default if the value is unreadable; nothing if `df` fails). Nothing is deleted while driving
  - Contents: `dmesg.log` (kernel, init, app, late; `dmesg -w`), `ftavnd.log` (ftavnd's output), `drives/` (ftavnd's recordings drive-HHMMSS-N.jsonl),
    `gnss.log` (with a GNSS (`NAV_GNSS` not `none`), the app's NMEA; ATGM336H GGA + RMC at 10 Hz is ~1.6 kB/s = 6 MB/h).
    A power cut at ACC OFF loses what came after the last stop (ftavnd `syncfs`es `/data` on stopping: `ftavn-daemon.md` §3.5); file ends may then be NUL (read with `tr -d '\0'`)
  - Volume: ~35 MB per hour of driving (mostly the RCN recording)
- **Bluetooth** (the key control's keyboard: `keyboard-control.md`): the Zero 2W's built-in Bluetooth (PL011 serdev, `hci_uart`). late loads `hci_uart uhid hidp`,
  runs a private system bus (`dbus-daemon --system`) and `bluetoothd -n` (restarted 1 s after it exits; every key report goes through bluetoothd (uhid), so it runs at normal priority). Package `bluez` (`build-image.sh`).
  - Pairing: from the phone UI (the app talks to bluetoothd over D-Bus: `keyboard-control.md` "Pairing"; `bluetoothctl` by hand: package `bluez-utils`).
    Normal mode: `bluetooth.service` is enabled (`build-image.sh`); the app never starts it.
    The keys are in `/data/bluetooth` (`<adapter>/<device>/info`), bind-mounted over `/var/lib/bluetooth` by late (car mode) and `/etc/fstab` (normal mode, `nofail`).
    Late creates it on its first boot with a copy of the root's `/var/lib/bluetooth` (the keys paired before); until then normal mode uses the root's.
    `install-car.sh` makes the mount point.
    Keys are per adapter, so one SD needs pairing separately on the Zero 2W and the Pi 5 (a different Free3 slot each, when it is the Free3)
  - SMP pairing (Secure Connections) uses `stdrng` (the `drbg` module) for the ECDH key; if the module cannot be loaded, pairing fails with "Pairing Failed: Unspecified reason"
    (e.g. when the running kernel's modules were removed by an update)
  - A disconnected Free3 reconnects on a key press (that press is lost; other keyboards may differ).
    The app picks up input devices as they appear (`kms.cpp` inotify; `/dev/input` is created with the first input device)
  - Wi-Fi coexistence on the Pi 5 (BCM43455): with the nvram's `btc_mode=1` (full TDM) and the AP (2.4 GHz) up, the controller almost never sends
    the LE packets that answer an advertisement (CONNECT_IND, the active scan's SCAN_REQ): pairing fails with `ConnectionAttemptFailed`
    (`0x3e` Connection Failed to be Established) and a bonded keyboard's reconnect takes 10-50 s. A client-only wlan0 does not cause it.
    `btc_mode=3` (lite) fixes both (pairing in seconds, reconnect in < 0.1 s); the phone's Wi-Fi keeps working (ping: no loss, latency a few ms higher during an LE scan).
    `install-car.sh` writes the installed nvram with `btc_mode=3` as `/usr/lib/s660/firmware/brcm/brcmfmac43455-sdio.raspberrypi,5-model-b.txt`,
    which the kernel finds first through `firmware_class.path=/usr/lib/s660/firmware` in every cmdline (a package update of the nvram needs `install-car.sh` again).
    The Zero 2W (CYW43438) pairs and reconnects with the AP up as is; its nvram is not changed.
    `btc_mode` can be read and set at runtime through brcmfmac's nl80211 vendor command (OUI `0x001018`, subcommand 1: a `WLC_GET_VAR`/`WLC_SET_VAR` dcmd);
    it lasts until the driver is reloaded
- **GNSS**: the UART (GPIO14/15; on the Zero 2W the mini UART ttyS0, Bluetooth keeps the PL011) is the GNSS receiver's (ATGM336H) only, never a console
  (car cmdline `console=tty1`; no serial-getty in normal mode). Without `console=` the device tree's stdout-path (serial0) becomes the kernel console,
  and writes to `/dev/console` (e.g. `unix_chkpwd` messages) go down the receiver's line and into `gnss.log`. `enable_uart=1` stays (it fixes the core clock the mini UART's baud rate depends on).
  Chosen with `NAV_GNSS` in `/data/sidecar/env` (`/etc/s660/app`):
  - unset / `atgm336h` (default): sets the ATGM336H to 115200 baud, a fix every 100 ms, GGA and RMC only (the two the app reads) before use
    (CASIC PCAS01 / PCAS02 / PCAS03; not saved, so a power cycle returns it to 9600 baud, 1 Hz, all messages).
    With all messages one fix outdoors (GPS + BeiDou, ~25 satellites, 8 GSV lines) is ~940 bytes, which does not fit 10 times a second at 115200 baud and the receiver drops fixes.
    Setting up takes 0.26 s, so it runs alongside the app and creates `/run/s660-gnss` when done (the app opens that; retried every second)
  - a device (e.g. `NAV_GNSS=/dev/ttyUSB0 NAV_GNSS_BAUD=4800`, the PL2303 test receiver): read as is, no setup
  - `none`: no receiver (dummy GNSS)
  - The UART at 115200 baud, 10 Hz, all messages (3.5 kB/s) loses no epoch, has no checksum error and no driver overrun (`oe` in `/proc/tty/driver/serial`), also under CPU, SD and network load
- Car mode's `/run` and `/tmp` are tmpfs and root is ro. Besides the logs,
  only the app's state is written to `/data`: `settings.json` (when changed; every 10 s while music plays, for the position), `places.json` (when saved places are edited), `music-cache.json` (when the library changes)

## Use
```sh
# 0. barebone-init sources: (cd os && submod clone)
# 1. cross-build the app (sidecar/README.md). ftavn/build-cross/ftavnd is included if present
# 2. the image (work directory default ~/build/s660-work/os; not on the repository's SD)
sh os/build-image.sh                    # -> ~/build/s660-work/os/s660.img (5 GB: boot 256M / root 4G / data 512M)
DATA=DIR sh os/build-image.sh          # puts DIR in /data/sidecar (maps etc.; default empty = runs on stubs)
# 3. write the SD: doas dd if=~/build/s660-work/os/s660.img of=/dev/sdX bs=4M conv=fsync
#    grow the data partition to the SD (sfdisk p3 to the end -> resize2fs)
```
- The first run builds the rootfs with `pacstrap` (~1.9 GB). Later runs reuse `~/build/s660-work/os/root` and rebuild only init, configuration, app and image
- Keyrings come from the development Pi's `/tmp/mnt/sd/usr/share/pacman/keyrings`; barebone-init's build sysroot is `/tmp/mnt/sd` too (`SYSROOT=` changes it)
- `linux-rpi` 6.18.65 has a vc4 bug (every BO allocation fails with ENOMEM). The fixed `drm_dma_helper.ko` (`updates/`) from the development Pi is copied only for that same kernel version
- Make the data partition without lazy init: a fresh lazy-init ext4's first mount takes very long (22 s in QEMU)

## Development Pi SD
A 115 GB SD holding a clone of the development Zero 2W rootfs plus car mode; normal mode is the development environment itself.
1. `sfdisk` the SD (disk ID `5660c0de`, boot 256M / root 80G / data 35G) -> mkfs (data without lazy init)
2. On the Pi: `rsync -aHAXx --numeric-ids / /mnt/s660/root/`, then `/boot/`
3. From the host over NFS (crossmnt): `sh os/install-car.sh /tmp/mnt/sd/mnt/s660/root`
4. The app links into the repository: `/opt/s660/{sidecar,ui,ftavnd}` -> `sidecar/build/sidecar`, `ui`, `ftavn/build/ftavnd` (native Pi 5 builds).
   `/data/sidecar`'s `map` and `valhalla` link to root's `sidecar/data/`; `places.json` `settings.json` `music-cache.json` are copies.
   `/data/sidecar` and the three JSON files are owned by mojyack (`build-image.sh` also uses uid 1000), so a user run in normal mode can write them; the car-mode app runs as root.
   (Writes are a temporary file + rename, so a writable directory is enough; files root wrote can be replaced too.)
5. Before unmounting, restart the Pi's `nfs-server` (the host's NFS holds the submounts)

To update the app, replace the build outputs in normal mode (car mode's root is ro).

## ftavnd relay SD
A Zero 2W in the car runs only ftavnd (the USB with the HU ends there); a PC in the room uses its socket over Wi-Fi.
The USB itself is not relayed (the HU's quirks are timing sensitive). The HDMI picture does not reach the room. Files in `os/relay/`.
- SD: 119 GB, MBR, disk ID `f7a0c0de` (unlike the car SD's `5660c0de`, so the roots are not confused when both are attached). p1 `/boot` 256M vfat (`FTAVN-BOOT`), p2 `/` the rest, ext4 (`ftavn-root`). No `/data`
- Contents: the Pi 5's (development SD) `/` and `/boot` cloned with `rsync -aHAXx --numeric-ids --exclude-from=os/relay/rsync-excludes`, changed as follows (root ~3.9 GB):
  - left out: `~/build` (repository, maps), `~/working`, `~/mainline-kernel-backup`, `~/.cache`, Claude's data, `/srv/music`, car mode (`/etc/s660`, `/usr/lib/s660`, `/opt/s660`), the pacman cache, the journal, coop's headers
  - build packages removed (`pacman --root ... -Rns`: base-devel clang lld cmake meson ninja boost gdal geos libosmium libspatialite protobuf protozero rapidjson nlohmann-json python-osmium python-numpy jadx linux-rpi-headers dtc, with dependencies; sudo went too, doas stays)
  - `/boot`: `config.txt` is the Zero 2W normal boot only (no GPIO26 switch, dwc2 always peripheral, no vc4 overlay). `cmdline.txt` is systemd, rw. No initramfs (MMC and ext4 are built into the kernel)
  - `/etc/fstab` has `/boot` only. hostname `ftavn-relay`, a new machine-id (another DHCP address), the ssh host keys removed (sshdgenkeys makes them on first boot). nfs-server disabled
  - ftavnd: `ftavn/build/{ftavnd,ftavnctl}` (static, stripped) in `/usr/local/bin`. `ftavnd.service` (enabled, restarted 3 s after it exits): `--speed full-speed --mode vehicle --subscribe RCN:100 --log-dir /var/log/ftavn`
  - Wi-Fi (iwd's known networks), users, ssh authorized_keys and sshd as cloned
  - journal in RAM only (`journald-volatile.conf` -> `/etc/systemd/journald.conf.d/volatile.conf`), Wi-Fi power save off (`iwd-main.conf` -> `/etc/iwd/main.conf`; at run time `iw dev wlan0 set power_save off`),
    the regulatory domain (`WIRELESS_REGDOM="JP"` uncommented in `/etc/conf.d/wireless-regdom`), DHCP hostname not applied (`network-hostname.conf` -> `/etc/systemd/network/{20-wired,25-wireless}.network.d/hostname.conf`),
    the `hostname` command (`pacman -S inetutils`)
- Use (from the room PC):
  ```sh
  ssh -N -o StreamLocalBindUnlink=yes -L /tmp/ftavn.sock:/run/ftavn.sock mojyack@ftavn-relay   # address from DHCP
  ftavnctl --sock /tmp/ftavn.sock status
  sidecar --vehicle-socket /tmp/ftavn.sock ...
  ```
  Over Wi-Fi with power save off, the socket's RCN delay is p50 +0.3 ms, p90 +2.8 ms, p99 +20 ms, max +69 ms (power save on: p99 +153 ms, max +506 ms).
  The app reconnects every second when the tunnel drops
- To update ftavnd, build and replace the two files in `/usr/local/bin`, then `systemctl restart ftavnd` (the first installed versions are `/usr/local/bin/*.orig`)
- Power from ACC to the PWR connector. Powered from the HU's USB, the Zero 2W goes down whenever the HU resets itself (after the hello burst; the HU seems to cut VBUS).
  root is rw, so `doas poweroff` before cutting power (a crash lost the last ~25 s of journal and recording)

## Checking in QEMU
Pi kernels do not run on QEMU's virt, and QEMU's raspi3b has no vc4, so two ways:

| what | how |
|---|---|
| init, ro root, `/data`, the app's screen | `sh os/qemu.sh car` (virt + virtio-gpu, kernel `linux-aarch64`; build the image with `QEMU_KERNEL=~/build/s660-work/os/qemu-kernel`). The HUD shows (llvmpipe) |
| normal mode | `sh os/qemu.sh normal`: systemd up to login, `/boot` `/data` mounted from fstab |
| booting the Pi kernel without initramfs | raspi3b + `kernel8.img` + `bcm2710-rpi-3-b.dtb` (wrap the image in an 8 GB qcow2: the SD size must be a power of 2). Mounts mmcblk0p2 ro -> init -> loads the modules -> starts the app; with no vc4 hardware there is no picture and the app keeps restarting |

- `QEMU_APPEND=loglevel=7` puts the boot log on the serial (stdio). Screenshots via QMP screendump (comment at the top of `os/qemu.sh`)
- QEMU (TCG) timing says nothing about the real hardware

## Debugging
From normal mode, `doas reboot '0 tryboot'` boots once with `tryboot.txt` -> `cmdline-debug.txt` (car mode + `s660.shell`).
A root shell appears on the console (tty1; the UART is the GNSS's). The app's log is in `dmesg`. The next boot is back to `config.txt`.
To tryboot again from car mode (repeated measurements): stop stage 2 first (when stage 2 ends barebone-init powers off):
`kill -STOP $(cat /run/s660-stage2.pid); kill -TERM -1; sleep 2; umount /data; sync`, then
`python3 -c 'import ctypes;ctypes.CDLL(None).syscall(142,0xfee1dead,672274793,0xA1B2C3D4,b"0 tryboot")'` (`reboot(2)` RESTART2). Run it as one `( ... ) &` line with `trap '' HUP TERM` so the shell itself survives.
