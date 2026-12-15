# Key control (HanLinYue Free3)

Operating the HU without opening the phone: a 3-key Bluetooth mini keyboard (HanLinYue Free3).
Each key has single tap / double tap / long hold, told apart by the app (`KeyGestureDetector`) from the key's press and release.
Decided with the user on 2026-12-02.

## Device (2026-12-15)
- The real Free3 has no gestures of its own (the survey said it had): each key is a plain keyboard key, set to `Z` / `X` / `C`
  (left / center / right) in its app. Press and release come as the key goes down and up (a hold of 1.5 s is 1.5 s down), so the
  app's detector, written for the dev keyboard simulation, is the real path.
- Bluetooth LE (HoG, Just Works, name `Free3-C`), three input devices: `Free3-C Keyboard` (the keys; a full keyboard
  bitmap), `Mouse`, `Touchscreen` (no Z / X / C: ignored). Battery service (shown in `bluetoothctl info`).
- Connection interval 15 ms (report times on the host are multiples of it). A quick double tap measured 105 ms from the release to the second press
  (`double_s` 0.15); taps were 90-135 ms down.
- Sleeps after 30 min idle (user). Disconnected, a key press brings it back: ~3 s from the press to the input device,
  and that press is lost. Right after a bluetoothd restart it once came back by itself in ~2 s.
- Car mode: `docs/os-image.md` "Bluetooth"; the app picks up keyboards as they come and go (`kms.cpp`, inotify on `/dev/input`).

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
Decided with the user on 2026-12-03 (mocks in `var/share-mock/`):
- HU, every screen: a normal toast for the 60 s (pin icon, 「地点が共有されました」 / the place name, cyan). Its gauge is the
  time left: it empties at the expiry, stays empty for a moment (0.15 s), then the toast leaves as any toast does.
  A soft chime when it arrives (`Se::share`, a quick rising E6 -> A6); nothing on expiry.
- Toasts stack down the left edge (every kind, the same kind too, no limit): a new one goes below the others; when one
  goes, the ones below slide up. The share is the exception: a new share ends the old one (its toast leaves as if expired,
  the new one goes to the bottom with a new 60 s). Used by the key, accepted or discarded on the phone: the toast leaves.
- Phone: the share notice (home / nav) and the confirm screen have a thin bar that drains over the 60 s (it only goes
  down: a new share's bar is full at once). When the share goes the notice shrinks away; an open confirm screen keeps the
  place, greys out [ここへ案内] (the label stays) and hides [破棄]; [登録地点に追加] still works.
- `GET /state` `share.left_s`. The shortcut's reply text is unchanged. A share is not saved: a restart drops it.
- Code: `PhoneApi::expire_share()` (every frame, before script keys and gestures), `App::update_share_toast()`, `Toasts`
  (`core/toast.*`). The 60 s run on `App::real_now`, the sum of `real_dt` (wall time on a display; frame time headless,
  so `--script` can test the boundary: `tests/key-control` checks 59 s kept / 60 s gone).

## Implementation
- Codes: `1`..`9` = (left, center, right) x (tap, double tap, hold): `1` left tap, `2` left double, `3` left hold, `4` center tap, ... `9` right hold.
  The same names on the dev keyboard (kms / wayland) and in `--script` lines (tests skip the timing with them; the Free3 sends Z / X / C).
  The search option dev keys moved off `1`..`3` to `T` (tolls), `W` (winding), `I` (wide).
- `App::key_action(KeyButton, KeyGesture)` (`sidecar/src/app.cpp`) is the table, switched on `hu_screen()`;
  `App::route_action()` is the right hold. Starting guidance goes through `PhoneApi::guide_to()`, the body of `POST /dest`;
  a share used by the key is cleared (as the phone's `DELETE /share` after `POST /dest`).
- Every action logs `key <button> <gesture> on <screen>: <result>`, and shows / plays what it did (see "Feedback").
- Test: `tests/key-control/run.sh [BUILD_DIR]` runs every cell with `--display none --script` and compares the log lines,
  each with the key sound it played (`SE key-done` / `SE key-noop` before it, or none).
- `Z` / `X` / `C` = left / center / right: the Free3 and the dev keyboard (kms and wayland, not `--script`).
  kms reads every input device with Z / X / C, hotplugged.
  `Display::on_key(code, pressed)` passes press and release (kms drops auto repeat); other keys act on press only.
  `KeyGestureDetector` (`sidecar/src/key-gesture.hpp`, one per key, independent) turns them into gestures in real time
  (`ticks_ns()`, so fast-forward and pause don't change them), then calls `key_action`:
  - hold: still down `hold_s` (0.5 s) after the press; fires while held
  - double tap: a second press within `double_s` (0.3 s) of the release; fires on that press
  - tap: no second press within `double_s` of the release (so a tap comes `double_s` late)
  - after a hold or a double tap nothing more until the release (a long second press is only the double)
  `hold_s` / `double_s` are the knobs. Test: `key-gesture-test.cpp` (meson test `key-gesture`).

## Feedback
Every press tells what it did (or why nothing happened) by screen and sound, so it works without looking.
Decided with the user on 2026-12-02 (mock videos in `var/`); code: `App::key_action` / `route_action` / `key_notice`,
`KeyFeedback` (`sidecar/src/key-feedback.*`), the sounds in `core/sound.cpp`.

| Result | Shown | Sound |
|---|---|---|
| jump to HUD / Nav / Music, auto that changes the screen | nothing more (the screen dip) | done |
| auto, the screen stays (auto picks the screen shown) | pill 「自動切替」 | done |
| auto when already auto | pill 「すでに自動切替」 | no-op |
| zoom in / out | zoom gauge | done |
| zoom at the end (+2 / -2) | zoom gauge, amber + shake | no-op |
| volume -10 / +10 | volume gauge | none (the music is heard) |
| volume at the end (0 / 100) | volume gauge, amber + shake | no-op |
| next / prev track | the track toast (Nav / HUD; the music screen shows it) | none |
| pause / resume | Music: nothing (the cover shows it); else toast 「一時停止」 / 「再生」 | none |
| next / prev / pause with no tracks | 「曲がありません」 | no-op |
| route: cancel | 「案内を中止」 | done |
| route: guide to the share / the first saved place | 「案内開始」 + the name | done |
| route: no share, no saved place | 「案内先がありません」 | no-op |

- Where: a message about guidance belongs to Nav, one about playback to Music. On that screen it is a pill at the bottom
  center (icon + text, 「案内開始: <name>」); on the other screens a toast (top left, stacked under any shown; 3 s; two lines only for 案内開始 + the name).
  The auto pills show on every screen.
- Pill: slides up 12 px and fades in, stays 1.2 s after the last press, out in 0.25 s; a new text crossfades (0.15 s) and the
  width eases. Gauges: at the right edge, slide in from the right (same timing); one widget at a time (a new one replaces the other).
  - zoom: + / − line icons and five steps; a white capsule slides to the step
  - volume: ten capsules from the bottom, each grows from a dot to full width as the level passes it (white; the level eases)
  - a no-op turns the widget amber and shakes it (5 px, 0.35 s)
- Icons: line icons (`core/line-icons.*`): circled check (done), circled x (cancel), the nav arrow (guidance), a warning
  triangle (no-op), pause, play. The look is the one of every overlay (`docs/nav-decisions.md` #40).
- Sounds: `Se::key_done` a soft pop (~1.2 kHz with a pitch drop, 60 ms), `Se::key_noop` two low pops (A3, G3). Like every effect
  they duck the music while they play; volume changes and playback make none (the music itself answers).
- Screen jumps by key go through `hu_mode`, the same as the phone's switch: the same dip (`screen_dip`).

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
