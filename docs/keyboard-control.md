# Key control (HanLinYue Free3)

Operating the HU without opening the phone: a 3-key Bluetooth mini keyboard (HanLinYue Free3).
Each key has single tap / double tap / long hold; the keyboard tells them apart itself and sends one key code per gesture
(9 codes, planned: `1`..`9`). Decided with the user on 2026-12-02. The device has not arrived yet.

## Assignment
Tap actions depend on the HU screen; double tap and hold do the same on every screen (usable without looking).

| Screen | Key | Tap | Double tap | Hold |
|---|---|---|---|---|
| Nav | Left | jump to HUD | jump to Music | auto screen |
| | Center | zoom in | next track | play / pause |
| | Right | zoom out | prev track | route action |
| HUD | Left | jump to Nav | jump to Music | auto screen |
| | Center | volume down | next track | play / pause |
| | Right | volume up | prev track | route action |
| Music | Left | jump to HUD | jump to Nav | auto screen |
| | Center | volume down | next track | play / pause |
| | Right | volume up | prev track | route action |

- "jump to X" locks the HU screen to X, the same as the phone's HU screen segment. "auto screen" sets it back to auto.
  Every jump goes to a fixed screen (no history), so a press gives the same result every time.
- "Screen" is the screen shown (`hu_eff`), not the phone's setting.
- zoom: one step of the phone's map scale slider (-2..2), clamped at both ends (no wrap).
- volume: the music level relative to the guidance sounds (the phone's music slider, 0..100), 10 per press. The overall volume stays on the car.

### Route action
Depends only on whether there is a destination (any of positioning, searching, guiding, error):
- with a destination -> cancel guidance (no confirmation)
- without one -> start guidance to the shared place if one is waiting (as the phone's "ここへ案内" on a share),
  else to the first saved place (e.g. home)

Switching to a shared place while guiding takes two holds (cancel, then start).

### Shared places expire after 60 s
A shared place is deleted 60 s after it arrives (real time), so a forgotten share is never picked by the key.
The HU must show that a share is waiting and the time left (design: mock first). The phone shows the same.

## Implementation
- Codes: `1`..`9` = (left, center, right) x (tap, double tap, hold): `1` left tap, `2` left double, `3` left hold, `4` center tap, ... `9` right hold.
  The same names on the dev keyboard (kms / wayland) and in `--script` lines.
  The search option dev keys moved off `1`..`3` to `T` (tolls), `W` (winding), `I` (wide).
- `App::key_action(KeyButton, KeyGesture)` (`sidecar/src/app.cpp`) is the table, switched on `hu_screen()`;
  `App::route_action()` is the right hold. Starting guidance goes through `PhoneApi::guide_to()`, the body of `POST /dest`;
  a share used by the key is cleared (as the phone's `DELETE /share` after `POST /dest`).
- Every action logs `key <button> <gesture> on <screen>: <result>`; no HU feedback yet (no-ops included: zoom / volume at the end,
  no share and no saved place).
- Test: `tests/key-control/run.sh [BUILD_DIR]` runs every cell with `--display none --script` and compares the log lines.
- Dev keyboard simulation: `Z` / `X` / `C` = left / center / right (kms and wayland, not `--script`).
  `Display::on_key(code, pressed)` passes press and release (kms drops auto repeat); other keys act on press only.
  `KeyGestureDetector` (`sidecar/src/key-gesture.hpp`, one per key, independent) turns them into gestures in real time
  (`ticks_ns()`, so fast-forward and pause don't change them), then calls `key_action`:
  - hold: still down `hold_s` (0.5 s) after the press; fires while held
  - double tap: a second press within `double_s` (0.3 s) of the release; fires on that press
  - tap: no second press within `double_s` of the release (so a tap comes `double_s` late)
  - after a hold or a double tap nothing more until the release (a long second press is only the double)
  `hold_s` / `double_s` are the knobs to match to the Free3 once it arrives. Test: `key-gesture-test.cpp` (meson test `key-gesture`).

## Left on the phone
- reroute: the tracker reroutes by itself when the car leaves the route; from the same spot with the same options it gives the same route
- heading-up / north-up, search options, shuffle / repeat / range: rarely changed while driving

## Rejected
| Idea | Why |
|---|---|
| one domain per key on every screen (map / screen / music) | the user chose per-screen taps |
| route action "guiding -> reroute" | almost no benefit (see above); replaced by cancel |
| route action order share -> saved place -> cancel | a waiting share made cancel unreachable (2026-12-02) |
| HUD left tap "previous screen" | the same as "the nav or music used last" in practice; replaced by fixed jumps |
