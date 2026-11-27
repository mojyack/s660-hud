# goal
utilize HONDA S660's center display in three ways:
1. vehicle information viewer
2. music player
3. car navigation

# tips
- this host is for AI agents. you can install packages with "doas pacman ..." freely.
- to avoid redoing work, ask user for any uncertains.

# dev setup
## setup A: Pi Zero 2W over NFS
```
host (x86)
  /tmp/mnt/sd                    Pi rootfs (NFS mount of the Pi's /)
  /home/mojyack/build/s660-hud   bind mount of the Pi's s660-hud
Pi Zero 2W (ssh 192.168.129.172)
  /                              NFS export to the host
```
- never compile on the Pi (413 MB RAM: OOM). cross-build on the host: `cd sidecar && meson setup build-cross --cross-file cross/pi.ini && ninja -C build-cross`

## setup A2: A but SD attached to host directly
same as A

## setup B: Pi 5 with the car SD (from 2026-11-25)
```
Pi 5 (8 GB, wlan0 192.168.1.151)   the agent runs here, on the Pi itself (no NFS, no /tmp/mnt/sd)
  SD (115 GB, docs/os-image.md)    p1 /boot, p2 / (80 GB), p3 /data (35 GB); booted in normal mode (GPIO26 high)
  /home/mojyack/build/s660-hud     the repo, local
```
- the same SD boots the Zero 2W (car or normal mode): build natively here (`ninja -C sidecar/build`), the binaries run on both.
- music library: /srv/music (the app's `--music`), app data: /data/sidecar.
- the old SD (`db001c46`, pattern A) is retired; its contents were synced to this SD.

## setup C: x86 host + Zero 2W with the setup B SD (from 2026-11-27)
```
host (x86)                          the agent runs here
  /tmp/mnt/sd                       Pi rootfs: doas mount -t nfs 192.168.130.116:/ /tmp/mnt/sd
  /home/mojyack/build/s660-hud      only a copy of this AGENTS.md: the repo is on the Pi (/tmp/mnt/sd/home/mojyack/build/s660-hud)
  /dev/ttyUSB0                      the Pi's serial console (ttyS0, 115200, autologin as mojyack)
Pi Zero 2W                          ssh mojyack@192.168.130.116 (USB Ether enu1u1) or 192.168.10.15 (wlan0)
  SD (the setup B SD)               booted in normal mode
  /home/mojyack/build/s660-hud      the repo: edit and commit here
```
- the USB Ether enu1u1 (34:95:db:0b:23:9a, 192.168.130.116; the host's enp5s0 192.168.129.157) is fine: ssh and NFS use it
  (the export allows only 192.168.129.157). don't use enu1u4: it hangs the network when the Pi's power drops.
  the UART when the network is down (mini UART: send slowly, ~8 bytes per 5 ms).
- never compile on the Pi (OOM, even a single TU like music/stream.cpp). cross-build on the host over NFS:
  `cd /tmp/mnt/sd/home/mojyack/build/s660-hud/sidecar && meson setup build-cross --cross-file cross/pi.ini && ninja -C build-cross`

## build directories (sidecar/, ftavn/)
- `build`: aarch64 native (built on the Pi 5). the car mode runs these (`/opt/s660/{sidecar,ftavnd}` link here)
- `build-cross`: cross-built on the x86 host for aarch64 (`--cross-file cross/pi.ini`)
- `build-x86`: x86 native (host-side tests)

# HU UI: animate every change
everything drawn on the head unit (nav, HUD, music, notices) must change smoothly, never in a single frame:
- anything that appears, disappears, moves, resizes, rotates or switches content animates (slide / fade / ease / crossfade).
  values that change continuously (speed, distances, the moving map) need no extra animation.
- drive animations by real frame time (`real_dt`), not simulation time, so fast-forward and pause don't affect them.
- keep them short (about 0.15-0.4 s) and eased (ease-out cubic, or exponential approach like `SmoothZoom`);
  reuse the existing helpers instead of writing new easing code each time.
- the target is the Pi Zero 2W at 60 fps: no per-frame allocation or extra full-screen passes for an animation.
- motion is UI design: show a demo video (`--display none --record DIR --record-every 1` -> ffmpeg) and get the user's OK first.
- open items: prompts/hu-animation.md.

# directory layout
single native C++ app (one process, multiple threads) built from nav; HUD and music player are added to it as features.
the FTAvn (USB) session with the HU runs in a separate root daemon, ftavn/ftavnd; the app reads it over a Unix socket.
```
s660-hud/                 git root
  AGENTS.md
  docs/                   specs and plans: protocol-spec.md (HU/FTAvn protocol), ftavn-daemon.md, nav-roadmap.md,
                          nav-beta1-report.md, nav-decisions.md, phone-ui.md, music-hu.md, hud.md, os-image.md;
                          todo.md: the project-wide TODO list (add open items there)
  sidecar/                the app (meson, C++23). executable: sidecar/build/sidecar. details: sidecar/README.md
    src/
      main.cpp, args.hpp, app.*   entry, options, main loop / screen switching
      core/               shared by all screens: display/ (kms, wayland, headless; non-blocking frame
                          pacing via coop), render/ (GLES2, FreeType text), sound, colors, log
      nav/                car navigation: routing (valhalla), tracking, map tiles, nav UI
      vehicle/            live RCN from ftavnd (ftavn-feed), session-log replay
      hud/                vehicle information screen (docs/hud.md)
      music/              music player: library (ogg tags, covers), player, HU music screen
      util/, macros/, towl/  symlinks into submodules/ (cutil, towl; managed by submod)
    tools/                maptile (OSM -> .nmap), mapview, routecmp, verify
    valhalla/             valhalla fork: pinned commit, patches, build scripts
    scripts/              map data generation (see scripts/README.md)
    data/, third_party/, submodules/, build*/   generated, not in git
  ftavn/                  FTAvn session daemon (meson, C++23, docs/ftavn-daemon.md): ftavnd, ftavnctl,
                          tools/hu-sim; src/protocol and src/client are also compiled into the app
  os/                     SD image for the Zero 2W (docs/os-image.md): build-image.sh, qemu.sh, install-car.sh; barebone-init from daemonfs (submodules/, submod),
                          boot/ (config.txt: GPIO26 picks car / normal mode), etc/ (files for /etc, init/: the car-mode init stages)
  proto/                  python/C prototypes (FTAvn session, HU simulator, kmsshow, hud.c).
                          reference until ported to sidecar/, then delete
  prompts/                master prompts given to workers (not in git)
  ref/, var/              vendor binaries, captures, drive logs, mocks, build logs, misc artifacts (not in git)
```
- put a module in core/ only when more than one screen uses it; otherwise keep it in its feature dir.
- create a feature dir when its implementation starts, not before.
- source includes are relative to the including file (no include_directories).
