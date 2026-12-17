# Car navigation

Standalone, offline navigation on the Pi with OSM data, as a native C++ app (`sidecar/`). Code: `sidecar/src/nav/`.
Build, data generation, options, keys and the headless verification mode: `sidecar/README.md`, `sidecar/scripts/README.md`.
Common HU screen parts (output, overlays, toasts, sounds, animation): `hu-ui.md`. Enforcement points: `enforcement.md`.

## 1. Requirements
| item | design |
|---|---|
| target | **Raspberry Pi Zero 2W class as the floor** (512 MB RAM, Cortex-A53 x4, VideoCore IV = GLES2, one USB OTG port, 2.4 GHz Wi-Fi only). Development on a Pi 5 |
| implementation | **native C++ app**, light and quick to start |
| start | **the first UI frame (the HUD) within 5 s of ACC ON**. Navigation (map, positioning, search) need not hurry. Arch Linux ARM with its own init and a read-only rootfs (`os-image.md`) |
| display | HDMI to the HU (720x480, HU wide setting, 480x272 logical canvas: `hu-ui.md`). Strokes >= 2 px |
| positioning | **UART GNSS module with a separate antenna** + RCN (yaw_rate, wheel speeds) for dead reckoning. The Zero 2W's only USB is the HU's (FTAvn gadget), so no USB GNSS |
| network | the Pi is a Wi-Fi AP (2.4 GHz) and **fully offline** |
| destination input | (1) Google Maps share -> iOS shortcut -> Pi, (2) saved places in the phone web UI (`phone-ui.md`) |
| controls | the phone web UI and three keys of a Bluetooth keyboard (`keyboard-control.md`); screens switch automatically |
| sound | sound effects only (no voice), over HDMI audio |
| coverage | all of Japan |
| search options | toll roads on / off, prefer winding roads, prefer wide roads |

## 2. Structure
One process, several threads:
```
[FTAvn]   ftavnd (separate daemon) ── socket ── RCN ──┐
[GNSS]    UART ── NMEA ───────────────────────────────┼─> pose (EKF + map matching) ─> route tracking / guidance events ─> sound (ALSA/HDMI)
[HTTP]    iPhone over the AP ── destination / commands ─> routing worker (libvalhalla, mmapped tiles)
[draw]    screens (HUD / nav / music, toasts) ─> KMS
```
Start order: the HUD's first frame on KMS -> vehicle data -> everything else in the background: GNSS -> map data mmap -> Wi-Fi AP / HTTP -> Valhalla (lazily, at the first search).
Navigation may take tens of seconds (a GNSS cold start included).

## 3. Map data and drawing
- Pipeline (`sidecar/scripts/README.md`): Geofabrik's Japan PBF -> Valhalla tiles (`data/valhalla/`) and the app's own map file (`data/map/japan.nmap`, made by `tools/maptile`).
  Generated on a host with an SSD (`~/build/s660-mapdata`), not on an SD card. `extract-region.sh` + `regions/*.geojson` cut out a region.
- Map file: mmapped and used in place, pre-projected (spherical Web Mercator, `src/nav/map/projection.hpp`), simplified per level, clipped to tiles: `src/nav/map/FORMAT.md`.
  The app passes WGS84 lat/lon around; projection is only in `projection.hpp`.
- Levels by ground m/px (`tools/maptile/src/main.cpp`): 0-4, 4-6.5, 6.5-10, 10-30, 30-120, 120+.
  At 6.5-10 residential / living_street / road are dropped and unclassified roads kept only when 300 m or longer.
- Renderer (`src/nav/map/renderer.cpp`): tiles are cut into a grid of cells (~100 px), and each cell gets a GPU mesh (a quad per line segment) built once.
  Widths come from the scale every frame as a uniform; the fragment shader rounds ends and joins; depth buffer for stacking order.
  Vertices go into reused 64 KiB GL buffers (a new GL buffer costs ~1 ms plus page faults of ~10 ms/MB on first write).
  A new level's cells are built at most 3 ms per frame, and the previous level is drawn until they are complete.
- Content: road classes, route-number shields, water, coastline, railways, place and intersection-name labels. Labels are upright (also heading-up),
  never overlap, never under the UI or the route; they fade in / out in 0.25 s (a fading label keeps its space).
- Scale from speed (`zoom_for_speed`, log-linear): <= 20 km/h 2.5 m/px, 40 km/h 4, 60 km/h 7, 80 km/h 14, 100 km/h 28, 130 km/h 34; eased (`SmoothZoom`).
  The phone's scale steps (−2..2) multiply it by 2 per step.
- Heading-up / north-up: switching interpolates the rotation and the vehicle's height in 0.3 s. The map rotation uses `SmoothHeading` (τ 0.35 s), and so does the vehicle marker.
- Vehicle marker: dark outline + white outline, a fold from the tip to the notch shading the left lighter and the right darker.
- Route line: enters and leaves by width, not opacity (a new line grows thick, the old one thins away).
- While the enlarged panel is open, the main map is clipped to the right half.

## 4. Routing
- Valhalla built in as a library, searching in a worker thread (`src/nav/valhalla-router.*`).
- The fork = a pinned upstream commit (`sidecar/valhalla/upstream-commit`) + patches (`sidecar/valhalla/patches/`), fetched and built by `sidecar/valhalla/build.sh`.
- Options:
  - toll roads: `exclude_tolls`
  - winding: `winding_factor` added to AutoCost (favors edges of high `curvature`)
  - wide: `wide_factor` added to AutoCost (favors `lanecount` >= 2, penalizes low road classes). OSM `width` is rarely tagged in Japan; `lanes` and the class are used
  - `disable_hierarchy_pruning` (`max_distance_disable_hierarchy_culling` 300 km), so winding / wide work on long routes too (otherwise the hierarchy goes to the top road network)
  - with both winding and wide on, long routes go back to expressways (the two penalties together are smallest there)
- Japanese default speeds: `valhalla/default-speeds-japan.json`, and patch 0004 keeps tagged maxspeed.
- Headless runs stop simulation time while a search runs (up to 30 s real time), so event order is reproducible; with a display they do not.
- Waiting for a position: with the real GNSS (`--gnss`), no search runs while the position is not `valid` (before the first fix, or after an outage beyond
  dead reckoning's 600 s / 2 km). Saved / phone destinations, reroutes, option keys and off-route reroutes are held, and only the last one runs from the position
  of the frame the fix comes in (keeping the fix's course when moving). It waits forever if no fix comes. Meanwhile the HU's top-center notice and the info strip
  say "測位中…" (cyan, crossfading in the place of "探索中…"), `/state` `route` is `positioning`, the phone shows "現在地を測位中…". The last position is not saved.
  The dummy GNSS is unaffected.

## 5. Positioning
- `PositionSource` (`src/nav/position-source.hpp`): the dummy GNSS or the real one.
- Dummy GNSS (`src/nav/dummy-gnss.*`): drives the route at the speed limit (tag, else the default speed), slowing before curves and turns.
  Key `D` misses the next turn: a detour that goes straight on through it is searched and driven, leaving the route while staying on roads.
- Real GNSS (`--gnss`, `src/nav/nmea-gnss.*`): NMEA GGA + RMC. Times (ETA, arrival) come from RMC (`os-image.md` "Clock"). Receiver setup and `NAV_GNSS`: `os-image.md` "GNSS".
  `--gnss-log` records the NMEA on the same clock as ftavnd's recordings (`ftavn-daemon.md` §3.5).

### 5.1 GNSS receiver (ATGM336H)
- Module: a generic ATGM336H-5N31 breakout (GPS + BeiDou; QZSS not specified). Pins VCC / GND / TX / RX / PPS.
  **3.3 V only** (2.7-3.6 V, < 25 mA) from the Pi's 3.3 V (pin 1); TX -> GPIO15 (RXD), RX -> GPIO14 (TXD); PPS to any GPIO (pps-gpio overlay) if used.
  UART at 3.3 V, 9600 baud by default (raised with `$PCAS01`), up to 10 Hz. A backup cell on the board. A 20x6 mm ceramic active antenna with a short cable on IPEX.
  Configured with CASIC `$PCAS` commands (not u-blox); the driver relies only on NMEA, so another module needs no driver change.
- Placement: the module inside the dashboard (the dashboard top exceeds 85 °C in summer), the antenna where it sees the sky, 30 cm or more from the Pi and HDMI cable (L1 noise); extend with IPEX–SMA if needed.
- Observed: HDOP median 0.6, 20-27 satellites. Set to 10 Hz it cannot keep up with many satellites: 3-8 satellites 10 Hz, 18-20 6.5 Hz, 21-23 5.2 Hz, 24+ ~4 Hz;
  its latency also grows ~0.2 s with more satellites. The app uses the RMC time, so uneven rates do not matter.
- Lag behind the RCN: position / speed 0-0.25 s, course 0.35-1.2 s (more on winding roads).
- After an outage (tunnel) the receiver can report fixes far off the road (88 m at HDOP 0.8, 15 satellites) and drift back at ~7 m/s over 12 s;
  going into a tunnel, as satellites fall (17 -> 3) the position drifts sideways (24 m) and the course turns while HDOP stays ~2. HDOP does not show either.

### 5.2 EKF (`src/nav/pose-ekf.hpp`)
- State (6): position east / north, heading, yaw bias, speed scale, yaw scale. Predicted at every RCN (10 Hz): heading from `yaw_rate` (bias- and scale-corrected), distance from `speed_meter` x scale.
- Observations: fix position (σ = HDOP x `sigma_per_hdop`, gated at χ² 16; after 5 gated fixes in a row it resets to the fix), speed (from 5 m/s), course (from 3 m/s;
  σ = 3° + 10 / v + 1 s x |yaw rate|; the course lags more in quick turns).
- Fewer satellites, less trust: below `sats_ref` 12, position and course σ x (12 / satellites)^3.
- Position observations correct only position and speed scale, not heading / bias / yaw scale (Schmidt-style, Joseph form): the GNSS position error wanders slowly over
  tens of seconds and would pull the heading; the heading comes from the course.
- Receiver lag (`lag_pos_s` 0.1, `lag_course_s` 1.0) is handled by rolling the state history (64 RCN steps) back to the observation time and replaying the inputs.
  All observations of the last 64 steps are replayed each time (the gate decision is made once, when new). The drawn position is "now".
- After an outage (`outage_s` > 3 s), for `settle_s` 30 s a gated fix resets the filter only when it has been steady against the EKF
  (within `steady_m` 3 m for `steady_s` 1 s): if dead reckoning is off, the offset is constant; if the receiver is drifting back, it keeps moving.
- Stopped: no yaw, no bias update. **If all four wheel speeds are 0 the speed is 0** (`speed_meter` can read 2-3 km/h at a standstill: `protocol-spec.md` §7) (app.cpp).
  Wheel speeds read 0 below ~4 km/h, so ~1 m is lost per start / stop (the fix brings it back).
- Without RCN: straight-line prediction. Dead reckoning continues through outages up to 600 s / 2 km. A new fix's correction of the drawn position is spread over 0.3 s.
- Accuracy reported: max(GNSS HDOP x 4 m, the covariance's position σ).
- The estimates carry over when the RCN restarts, but are not saved (each start from the initial values).
- `tools/poseval` replays recordings and simulated outages against the filter.
- Load: it runs on the main (render) thread: `push()` per RCN sample (10 Hz) from `App::frame`'s vehicle poll, `observe()` (rollback + replay)
  per new fix and `at()` every frame in `NmeaGnss::sample()` from `NavScreen::update`. Measured on the Zero 2W with three ATGM336H drives (3.6-5.4 Hz fixes,
  `-O2`, warm cache / 1 MB of cache evicted before each frame): replay per fix 1-11 measurements (p99 8) and up to 14 RCN steps;
  a fix's `sample()` (at + observe + at) p50 13-70 / 92-108 µs, p99 88-156 / 188-203 µs, max ~0.5 ms; `push()` mean 2-3 / 8-17 µs; `at()` mean 1.5-2.5 / 6-10 µs.
  A frame with EKF work: p99 under 0.2 ms (about 1 % of 16.7 ms); about 1 ms of CPU per second.

### 5.3 Map matching (`src/nav/valhalla-matcher.cpp`, `map-matcher.hpp`)
- An HMM on Valhalla's graph (Newson & Krumm style), answering the best state of the newest column (no delay).
  States: directed edges near the fix (meili's candidate grid, directions passable by auto). Emission: distance, heading, exceeding the speed limit, a small penalty for minor roads.
  Transition: "route distance − straight distance between fixes" by a bounded Dijkstra (no U-turns, hierarchy transitions allowed). Up to 15 m back from an edge's start is allowed (overshooting a junction before turning).
- A new column every 10 m, in its own thread (`MatchWorker`).
- `tools/mmtest` checks it (recordings, `--sim` with GNSS error along a route, `--enf`).
- Drawing: on the route the vehicle is drawn at RouteTracker's snapped position; off the route or without one, at the matched road position
  (the offset from the raw position eased over 0.3 s). Off-route detection and rerouting use the raw position (a matching mistake never causes a reroute).

## 6. Route tracking and guidance (`src/nav/route-tracker.*`, `nav-screen.*`, `nav-ui.*`)
- Off route: more than 30 m from the route for 3 s -> reroute. Not counted while there is no fix (`Fix::gnss`: dead reckoning in a tunnel never reroutes); the 3 s start again when the fix returns.
  A reroute request without a new route is repeated after 15 s.
- **Joining** (off the road: parking lots, unmapped roads): when a new route starts 12 m or more from the car (Valhalla puts the start on the nearest road it knows,
  so a reroute would return the same route), off-route is not counted and guidance sounds, the enlarged panel and arrival are suspended.
  The top-center notice says "道路へ出てください" (cyan) and the info strip's next point is a grey "--". It ends when:
  - A: within 12 m of the route, or 50 m along the route while within 30 m of it (guidance continues on that route)
  - B: on a mapped road (map matching within 12 m) for 3 s and not on the route (a normal reroute, with sound)
  - C: 200 m straight from the search point (searched again silently: `GuidanceKind::research`)
  B and C only after moving 30 m from the search point. Speed is not used. Leaving the route into a parking lot first reroutes once by the normal off-route rule, then joins.
- Guidance events from Valhalla's maneuvers: prenotice at 300 m (expressway 1 km), imminent at 100 m (300 m), pass (20 m past), arrival.
  A prenotice right after a pass waits 1.5 s; a maneuver closer than 5 m when it becomes next is not announced;
  the destination gets prenotice / imminent sounds but no enlarged panel. Arrival: within 25 m of the destination or at the route's end. Guidance ends 10 s after arrival.
- Enlarged panel (left half, from the prenotice distance until passed): glass card; the map inside has rounded corners (136 px) and is **always heading-up**
  (the road into the junction from bottom to top) regardless of the setting; the big arrow sits in a rounded card, centered by its shape's bounding box (8 px margin, shrunk if it does not fit);
  expressway tag as a pill; a rounded countdown bar; intersection name / route number / road name / direction (intersection names fall back to traffic-signal names on the map).
  Motion: slides in from the left in 0.3 s (the main map's shift and the top-center notice's x follow); on closing it slides back still showing the last point.
  To the next point the content is replaced, the map pans and rotates to it, and the scale interpolates without resetting.
- Info strip: a floating pill (arrow, distance, remaining, ETA, speed). Numbers are centered on their digit shapes, labels (残り, 到着, km/h) sit on the numbers' baseline.
  Arrow and mode cross-fade only when they change.
- Status chips (top right): line icons in a 26 px pill: progress = ring + arrow, north = ring + N, toll = ¥, winding = S curve, wide = road.
  Off: dimmed with a slash (cut out around it). x4 and paused (development) stay as text. Colors fade, the slash grows from the left, the strip's width eases as chips come and go.
- Top-center notice (pill, text color kept): "探索中…", "再探索中…", "測位中…", "道路へ出てください". Fades in dropping 8 px, out rising; width eases with the text.
- Destination pin: drops in with a bounce, fades when guidance ends.
- Arrival: the green pin; off the nav screen also a toast ("到着しました" / "<destination> · HH:MM 着", 8 s). The destination name is the one sent from the phone.
- Off the nav screen (HUD, music):
  - each prenotice / imminent sound shows a toast (`NavScreen::toast_guidance`): the nav's green arrow, "300m 先 左折" / "まもなく 左折" (distance when the sound played),
    the second line the enlarged panel's name (intersection or road name, "… 方面" if any, the road name too when only the intersection name exists). 6 s, time gauge.
    A new guidance toast removes the previous one. Not for the destination (the arrival toast covers it). Switching to the nav screen does not remove it
- Reroute notices (`NavScreen::tell_reroute` / `tell_search_failed`):
  - sound: nothing when leaving the route is detected; the reroute sound (E6 -> A5) when the new route arrives; `Se::no_route` when a search fails. Both also on the nav screen
  - toasts (off the nav screen only): on leaving "ルートを外れました / 再探索中…" (warning, orange); replaced by the result:
    "新しいルートで案内します / 残り 2.0km · 12:06 着（+2 分）" (nav arrow, green, 6 s; only the remaining distance while the ETA is measuring; no change when there was no ETA before)
    or "経路が見つかりません / 前のルートのまま案内します" (warning, orange, 8 s)
  - the first search and option re-searches failing get the same sound and toast (second line: the destination name)
  - a failed reroute is told once; the 15 s retries are silent when they fail and told when they succeed. Joining's silent re-search (C) tells nothing
  - `tools/verify/check-log.py` counts reroute sounds at the result's time

## 7. ETA (`src/nav/eta-pace.hpp`)
- Valhalla's estimate for the rest of the route x a pace factor k measured while driving:
  k = (moving time + 60) / (planned time of the distance covered + 60) over the last 600 s of moving time (`prior_s` 60 pulls k toward 1 early on), clamped to 0.25-4.
  Below 3 km/h counts as stopped (not counted). The ETA shows "計測中" (measuring) until 60 s of planned time has been driven.
- Carried over on reroutes; measured again when the destination changes.
- Valhalla's estimate itself is optimistic in town (stops at signals, driving below the limit); only k corrects it. No prediction of future stops, no learning from past drives.

## 8. Sharing a destination
Google Maps share URLs, expanded (`src/phone/share-url.*`):

| share | expanded URL | coordinates |
|---|---|---|
| place / address | `maps.google.com/?q=〒…address+name&ftid=0x…:0x…&…` | **none** (not in the page HTML either) |
| a dropped pin | `maps.google.com/?q=<lat>,<lon>&entry=gps&…` | **yes** (`q=` with 7 decimals) |
| a route | `maps.google.com/?geocode=<b64>;<b64>&saddr=lat,lon&daddr=address&dirflg=d&ftid=…` | **yes**: each `geocode` element is a base64 protobuf (field2 = lat x 1e6, field3 = lon x 1e6, sfixed32); the last is the destination |

Also parsed: `@lat,lon` / `ll=` (browser shares).
1. The iOS shortcut takes the URL from the share sheet and expands it (the iPhone is online over mobile data).
2. The address in `q=` / `daddr=` is geocoded on the iPhone (Apple's geocoder) into `fallback_lat` / `fallback_lon` (`phone-ui.md` "iOS shortcut").
3. The expanded URL and fallback go to `POST /share`.
4. The Pi looks for coordinates in the URL (`q=lat,lon` -> the last `geocode` -> `daddr` coordinates -> `@` / `ll`), else uses the fallback. `ftid` identifies a place but cannot be resolved offline and is ignored.
