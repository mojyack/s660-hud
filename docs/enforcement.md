# Enforcement points (speed cameras, speed traps, ...)

Data: how the TSV is made and the conditions that forbid redistributing it are in `sidecar/scripts/README.md` [5]; the columns are described at the top of `sidecar/scripts/orbis-tsv.py`.
Code: `sidecar/src/nav/enforcement.*`: TSV loading (`EnfDb`, in another thread at start), a 0.05° lat/lon grid index, snapping to the route (`enf_route_hits`),
the warning logic (`EnfWarner`). Test: `enforcement-test` (made-up points, `meson test -C build enforcement`).

## Scope
- Option: `--enforcement PATH` (TSV). Without it the feature is off. On the car it sits under `--data` (e.g. `data/enforcement/orbis.tsv`, not in git)
- Map icons + approach warnings for points ahead on the route + sound + **warnings without a route** (along the road, or by straight distance / bearing / heading)
- Per kind:
  - fixed camera (type 1): map icon, warned
  - mobile (speed trap 4, checkpoint 5, mobile camera 6; past locations): map icon, warned (in a subdued orange)
  - N-system (2), tunnel (3): map icon only, not warned

## Map icons (~18 px at 480x272)
- Fixed camera: a red `#ff2828` rounded square (2 px white border) with a white camera
- Mobile: a dark circle `#0e1422` with a solid orange `#ff9600` ring (2 px). Inside "取" (speed trap), "検" (checkpoint) or a camera (mobile camera)
- N-system / tunnel: a small grey rounded square (14 px) with "N" / "T"
- Main map only (not the enlarged panel). Fade in over 0.4 s once the data is loaded.
  At expressway scales (wider than 12 m/px) fixed cameras only. At most 60, nearest first. Of same-rank icons within 10 px of each other on screen, only one.
  Stacking: N / tunnel -> mobile -> fixed camera (on top)

## Approach warning (tile at the lower right)
- On the live map's lower right, above the info strip's speed, a tall tile (76x100). The same glass card as every overlay (`core/glass.hpp`, radius 10; `hu-ui.md` "Overlays")
  - the icon shows the kind's color
  - top: the kind's icon. Middle: the speed-limit sign (white, red ring, blue number; the kind's name when the limit is unknown (0)).
    Bottom: remaining distance (18 px bold) and a thin rounded bar of it (full at the warning start distance, 0 at the point; same direction as the enlarged panel's countdown)
- Motion: at warning start it slides 24 px in from the right and fades in (0.3 s, ease-out). Over the limit, the speed number turns red in 0.25 s.
  Each sound while over the limit flashes the tile's border white (2 px, back in 0.4 s). On passing it slides and fades out (0.25 s) and the speed goes back to white
- Its position does not change when the enlarged panel is open (lower right of the right half)
- While warning and over the limit, the info strip's speed number is red
- On the other screens (HUD, music), every sound shows a toast: the line camera icon (red for fixed, orange for mobile), "オービス 500m 先" / "制限 60 km/h"
  (one line when the limit is unknown), 6 s. The nav screen shows only the tile
- Over the limit: the speed rounded to km/h is above the limit (an unknown limit (0) is never exceeded)

## Distances and sound (repeat only while over the limit)
- The tile appears and the sound plays once at: fixed camera 2 km on expressways / 500 m on ordinary roads; mobile 1 km / 500 m
  (aimed at a first notice 30-70 s ahead)
- After that, sounds at 1 km / 500 m / 200 m only while over the limit (quiet when keeping to it)
- Sound: alternating E6 (1318.5 Hz) and C6 (1046.5 Hz), amplitude 0.28, in the marimba-like timbre of every effect (`hu-ui.md` "Sounds")
  - first: 4 notes, 0.14 s apart, 0.2 s each (decay 11)
  - over the limit: 6 notes, 0.10 s apart, 0.15 s each (decay 14)
  - mobile points use the same sound (first only)
- The tile goes when the point is passed
- A point once warned is remembered (last 8 points, forgotten 3 km away), so a mode switch does not repeat the first sound.
  A point within 150 m of the previously shown one (a duplicate of the same place) takes over silently

## Which point is warned
- **route mode**: with a route and the car within 30 m of it:
  - Once per new route, the points within 30 m of the route whose bearing range contains the route's direction (bearing from the point to the car = segment direction + 180°)
    are picked, with their distance along the route. Points on parallel roads or the opposite carriageway are not picked
  - The tile shows when the nearest warned kind ahead on the route enters its start distance; until 5 m past the point
- **road mode**: without a route or off it (free), when map matching is close to the car (match point within 60 m, moved less than 100 m since the match):
  distance along the road. Points on a parallel separate road (an expressway's camera beside another) are not warned
  - The warned kinds around (straight distance within start distance + 200 m, within ±90° of the heading (any direction within 30 m), nearest 8)
    go to the map matcher (`EnfRoad::ask` -> `MatchTargets`)
  - The matcher thread, at each new column (every 10 m), projects each point onto the edges within 30 m of it (the nearest road and up to 15 m farther),
    and measures the along-road distance from the matched position with the transition's Dijkstra (no U-turns). The limit is the largest per-point
    min(start distance + 200 m, straight distance x 1.5 + 100 m)
  - The nearest point whose along-road distance (minus the movement since it was measured) is within the start distance (+ 200 m while shown)
    and whose bearing range contains the road direction at the point + 180° is warned; until 5 m past the point
  - With no route, points beyond a branch (an interchange exit, past a turn) within the start distance along the road are warned too; the same with the straight distance
  - The matcher runs in its own thread (`MatchWorker`), once per 10 m, so it never stalls drawing; results come a couple of frames late
  - Check with `tools/mmtest --enf` (drives a Valhalla route and compares the road-mode and straight-distance warnings with the points on the route (route-mode snapping))
- **straight mode**: without a match (`NAV_MATCH=0`, no valhalla module, off the road): straight distance. Within ±25° of the heading
  (a shown point is kept to ±90° and start distance + 200 m), inside the point's bearing range, moving at 2 m/s or more. Points on parallel roads are warned too
- The TSV bearing is "the direction the car comes from, seen from the point"
