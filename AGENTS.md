# purpose
utilize HONDA S660's center display in three ways:
1. vehicle information viewer
2. music player
3. car navigation

before working on this project, read AGENTS.d/{common,project,local}/AGENTS.md.

# directory layout
single native C++ app built from nav; HUD and music player are added to it as features.
the FTAvn (USB) session with the HU runs in a separate root daemon, ftavn/ftavnd; the app reads it over a Unix socket.

## git-tracked files
  AGENTS.md         global project rules
  AGENTS.d/INDEX.md situation-specific rules
  docs/*.md         documentations: protocol-spec.md (HU/FTAvn protocol), ftavn-daemon.md, nav-roadmap.md,
                    nav-beta1-report.md, nav-decisions.md, phone-ui.md, music-hu.md, hud.md, os-image.md, keyboard-control.md;
                    todo.md: the project-wide TODO list (add open items there)
  tests/            test scripts/cases
  sidecar/          the app (meson, C++23). executable: sidecar/build/sidecar. details: sidecar/README.md
    src/
      main.cpp, args.hpp, app.*   entry, options, main loop / screen switching
      core/         shared by all screens: display/ (kms, wayland, headless; non-blocking frame
                    pacing via coop), render/ (GLES2, FreeType text), sound, colors, log
      nav/          car navigation: routing (valhalla), tracking, map tiles, nav UI
      vehicle/      live RCN from ftavnd (ftavn-feed), session-log replay
      hud/          vehicle information screen (docs/hud.md)
      music/        music player: library (ogg tags, covers), player, HU music screen
      phone/        HTTP server and API for the phone web UI (docs/phone-ui.md)
      util/, macros/, towl/  symlinks into submodules/ (cutil, towl; managed by submod)
    tools/          maptile (OSM -> .nmap), mapview, routecmp, verify, ...
    valhalla/       valhalla fork: pinned commit, patches, build scripts
    scripts/        map data generation (see scripts/README.md)
    cross/          meson cross files (pi.ini)
  ui/phone/         the phone web UI (served by sidecar/src/phone)
  ftavn/            FTAvn session daemon (meson, C++23, docs/ftavn-daemon.md): ftavnd, ftavnctl,
                    tools/hu-sim; src/protocol and src/client are also compiled into the app
  os/               SD image for the Zero 2W (docs/os-image.md): build-image.sh, qemu.sh, install-car.sh;
                    barebone-init from daemonfs (submodules/, submod),
                    boot/ (config.txt: GPIO26 picks car / normal mode), etc/ (files for /etc, init/: the car-mode init stages),
                    relay/ (the FTAvn relay Pi)
  case/             3D-printed car case for the Zero 2W + GNSS (FreeCAD): case.FCStd (links boards.FCStd by relative path),
                    boards.FCStd (measured board models), print/ (slicer overlay, make-3mf.py; stl/gcode are generated)
  proto/            python/C prototypes (FTAvn session, HU simulator, kmsshow, hud.c).
                    reference until ported to sidecar/, then delete

## local-only files
  AGENTS.local.md   host-specific rules
  sessions/
    INDEX.md        records of previous sessions
  var/              temporary files such as logs and test harnesses
  prompts/
    *.md            one-shot instruction file for agents. after reading, move it to consumed/.
    consumed/*.md   read instruction files
  ref/              vendor binaries, captures, drive logs, mocks, misc artifacts
  {sidecar,ftavn}/build*/      build directories (see AGENTS.local.md)
  {sidecar,ftavn,os}/submodules/, sidecar/{data,third_party}/   generated

## source layout rules
- put a module in sidecar/src/core/ only when more than one screen uses it; otherwise keep it in its feature dir.
- create a feature dir when its implementation starts, not before.

# HU UI: animate every change
everything drawn on the head unit (nav, HUD, music, notices) must change smoothly, never in a single frame:
- anything that appears, disappears, moves, resizes, rotates or switches content animates (slide / fade / ease / crossfade).
  values that change continuously (speed, distances, the moving map) need no extra animation.
- drive animations by real frame time (`real_dt`), not simulation time, so fast-forward and pause don't affect them.
- keep them short (about 0.15-0.4 s) and eased (ease-out cubic, or exponential approach like `SmoothZoom`);
  reuse the existing helpers instead of writing new easing code each time.
- the target is the Pi Zero 2W at 60 fps: no per-frame allocation or extra full-screen passes for an animation.
- motion is UI design: show a demo video (`--display none --record DIR --record-every 1` -> ffmpeg) and get the user's OK first.
