# goal
utilize HONDA S660's center display in three ways:
1. vehicle information viewer
2. music player
3. car navigation

# tips
- this host is for AI agents. you can install packages with "doas pacman ..." freely.
- do avoid redoing work, ask user for any uncertains.

# dev setup
## pattern A: Pi Zero 2W over NFS
```
host (x86)
  /tmp/mnt/sd                    Pi rootfs (NFS mount of the Pi's /)
  /home/mojyack/build/s660-hud   bind mount of the Pi's s660-hud
Pi Zero 2W (ssh 192.168.130.116)
  /                              NFS export to the host
```
- never compile on the Pi (413 MB RAM: OOM). cross-build on the host: `cd app && meson setup build-cross --cross-file cross/pi.ini && ninja -C build-cross`

# HU UI: animate every change
everything drawn on the head unit (nav, HUD, music, notices) must change smoothly, never in a single frame:
- anything that appears, disappears, moves, resizes, rotates or switches content animates (slide / fade / ease / crossfade).
  values that change continuously (speed, distances, the moving map) need no extra animation.
- drive animations by real frame time (`real_dt`), not simulation time, so fast-forward and pause don't affect them.
- keep them short (about 0.15-0.4 s) and eased (ease-out cubic, or exponential approach like `SmoothZoom`);
  reuse the existing helpers instead of writing new easing code each time.
- the target is the Pi Zero 2W at 60 fps: no per-frame allocation or extra full-screen passes for an animation.
- motion is UI design: show a demo video (`--display headless --record DIR --record-every 1` -> ffmpeg) and get the user's OK first.
- open items: prompts/hu-animation.md.

# directory layout
single native C++ app (one process, multiple threads) built from nav; HUD and music player are added to it as features.
the FTAvn (USB) session with the HU runs in a separate root daemon, ftavn/ftavnd; the app reads it over a Unix socket.
```
s660-hud/                 git root
  AGENTS.md
  docs/                   specs and plans: protocol-spec.md (HU/FTAvn protocol), ftavn-daemon.md, nav-roadmap.md,
                          nav-beta1-report.md, nav-decisions.md, phone-ui.md, music-hu.md, hud.md;
                          todo.md: the project-wide TODO list (add open items there)
  app/                    the app (meson, C++23). executable: app/build/s660-hud. details: app/README.md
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
    tasks/, reports/      worker task specs and their reports
    data/, third_party/, submodules/, build*/, logs/   generated, not in git
  ftavn/                  FTAvn session daemon (meson, C++23, docs/ftavn-daemon.md): ftavnd, ftavnctl,
                          tools/hu-sim; src/protocol and src/client are also compiled into the app
  proto/                  python/C prototypes (FTAvn session, HU simulator, kmsshow, hud.c).
                          reference until ported to app/, then delete
  prompts/                master prompts given to workers
  ref/, var/              vendor binaries, captures, drive logs, misc artifacts (not in git)
```
- put a module in core/ only when more than one screen uses it; otherwise keep it in its feature dir.
- create a feature dir when its implementation starts, not before.
- source includes are relative to the including file (no include_directories).
