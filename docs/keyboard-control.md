# Key control

Operating the HU without opening the phone: three keys K1 / K2 / K3 (left / center / right) of a keyboard.
Any keyboard works (Bluetooth: one paired at a time, from the phone UI); which keys they are is set from the phone ("Keys").
Each key has tap and hold, and center + right pressed together make a chord; told apart by the app (`KeyGestureDetector`) from the keys' presses and releases.

## Device
The one in use: a 3-key Bluetooth mini keyboard (HanLinYue Free3, running the freex firmware).
- The Free3 runs the freex firmware (re-pico `subprojects/freex`). Its keys are set to plain keyboard keys `Z` / `X` / `C`
  (left / center / right) on the press trigger: press and release come as the key goes down and up, so the app's detector does all the gesture work.
- Bluetooth LE (HoG, Just Works). The slide switch picks one of three slots (`Free3-A` .. `Free3-C`), each with its own address and one bond:
  each host (the Zero 2W, the Pi 5) needs its own slot. A slot accepts pairing while it has no bond, or in the pairing mode (power + k1).
- The keys come on the `Free3-<slot> Keyboard` input device; its consumer control device (media keys) is read too; mouse and touch are not.
- Key presses while not connected are dropped: the press that wakes it or brings the connection back is lost.
- Its pairing mode: power + k1 for 3 s (it forgets the slot's bond and blinks blue). Advertises as a keyboard (appearance 0x03C1).
- Car mode: `docs/os-image.md` "Bluetooth"; the app picks up keyboards as they come and go (`kms.cpp`, inotify on `/dev/input`).
- It has no way to end the link: when it sleeps (no key for 30 min), is switched off or goes out of range, the host drops the link
  after the supervision timeout (6 s; HCI 0x08 Connection Timeout, BlueZ `org.bluez.Reason.Timeout`), so the three look the same.
  On a wake press the input devices come about 0.7 s after the link is up (encrypted ~0.1 s, then the HID setup); BlueZ has its battery level (Battery Service) just before.

## Pairing
From the phone UI (Home -> "キー操作": `phone-ui.md`) in either mode (by hand: `bluetoothctl`).
One Bluetooth keyboard at a time: pairing a new one removes the others once it succeeds (a failed pairing keeps the old one).
- The app talks to bluetoothd over the system bus (BlueZ's D-Bus API, sd-bus; `Bt`, `sidecar/src/phone/bt.*`). `Bt::task` runs the bus on the
  coop runner (waits for its fd, dispatches); every call is asynchronous, so the main loop never waits. Calls never start bluetoothd
  (no bus activation). One op at a time: a scan or a pairing stops when another one starts; a remove is never cut; any op fails after 150 s.
- The paired list and the finds come from bluetoothd's objects: `ObjectManager.GetManagedObjects` when bluetoothd is there, then
  `InterfacesAdded` / `InterfacesRemoved` / `PropertiesChanged`. Paired: the `Device1`s with `Paired` (name: `Alias`).
- No bluetoothd (normal mode: the service stopped; car mode: before late starts it, or while it restarts) or no adapter: scan / pair / remove fail
  with `nobluetooth` ("Bluetooth が使えません"); the paired list stays as last seen. bluetoothd coming back (`NameOwnerChanged` of `org.bluez`) is
  picked up without a restart. No system bus: tried again every 5 s (`can_pair` false meanwhile).
- Scan: `Adapter1.StartDiscovery` for 60 s (LE and BR/EDR, no filter; the adapter powered on and pairable first). Found: each device that
  appears or changes while it runs, when it has a `Name` (most LE advertisers have none) and is not connected; again when it changes.
  KIND: `keyboard` (`Icon` input-keyboard), `input` (another input-* icon, or a HID / HoG UUID), `other`.
- Pair: `Device1.Pair` with the app's agent (`/s660/agent`, `NoInputNoOutput`, registered when bluetoothd comes; not the default agent,
  so only the app's pairings reach it): Just Works is accepted; a PIN or passkey to enter (legacy pairing) is not supported. Then `Trusted`
  (bluetoothd connects it whenever it advertises), then `Adapter1.RemoveDevice` of every other paired device. A device paired here before
  (it forgot this host) loses its old keys first and is looked for again (discovery, 20 s).
- Remove: `Adapter1.RemoveDevice`. A paired device whose object goes by itself (bluetoothctl, or bluetoothd stopping: devices first,
  then the adapter, then the name) leaves the list for 0.5 s (`Bt::list_hold_s`), so it stays when bluetoothd turns out to be going.
- Test: `tests/bt-pair/run.sh [BUILD_DIR]`: scan, pair (fails, stopped, succeeds, again after the device forgot this host), remove,
  bluetoothd absent / going / back, against `tests/fake-bluez/fake-bluez.py` on a private bus (`DBUS_SYSTEM_BUS_ADDRESS`).
- On the device (Pi 5 + Free3-C, its own slot; the app on kms, so its toasts show too): the log's `bt:` lines tell each step.
  1. start the app with the Free3-C connected: `キー操作 有効 / Free3-C N%` (the level waits for bluetoothd's objects)
  2. phone: 解除, then キーボードを登録 with the Free3-C in its pairing mode (power + k1 3 s): `paired`, reconnects, the toast with its level
  3. pairing mode again (it forgets this host), 別のキーボードに変更 -> Free3-C: `was paired before: removing its keys`,
     `StartDiscovery: in progress, again in 0.2 s` (the scan's stop still going), `is there again`, `paired`, the toast
  4. `doas systemctl stop bluetooth` / `start`: the list stays, 登録 answers "Bluetooth が使えません", back without a restart
- Connected: an input device whose `uniq` (`/sys/class/input/input*/uniq`) is the device's address (any display mode).

## Connection
A toast tells when the keys start and stop reaching the app, so the user knows before a press whether it acts or only wakes the keyboard.

| When | Title | Sub line | Icon | Sound |
|---|---|---|---|---|
| a keyboard's first input device is read | キー操作 有効 | `<name> <battery>%` (no level: the name only) | keyboard, white | kbd-on: a rising fifth |
| its last one is gone | キー操作 無効 | `<name>` | keyboard slashed, grey | kbd-off: a falling fifth |

- Any external keyboard (Bluetooth, USB), from kms (`Display::on_keyboard`): its input devices with keys, grouped by the Bluetooth address
  (`uniq`) or the USB port (`phys` without `/inputN`); built-in ones (power button, HDMI CEC) are left out. Name: the HID device's
  (`HID_NAME`, BlueZ's name for a Bluetooth keyboard: "Free3-C" for "Free3-C Keyboard"), else the input device's.
  Wayland and headless report none (`--script` `kbd add|remove GROUP NAME` stands in for kms).
- The startup's keyboards are told too. A disconnect comes 6 s after the keyboard stopped (the supervision timeout; "Device"): a press in between is lost unannounced.
- Battery: for a Bluetooth keyboard, `Battery1.Percentage` of its device: known already (the object is there ~0.09 s before the input devices),
  else asked (`Properties.Get`) and the connect toast waits for it (at most 1 s, `App::kbd_battery_wait_s`, `real_now`); one gone before then
  gets only the disconnect toast. No bluetoothd / unknown device: the toast at once, without a level.
- A long name is cut ("…"), the level stays. 4 s, the usual toast (`hu-ui.md` "Toasts").
- Code: `App::on_keyboard` / `show_kbd_toast` / `update_kbd_toast`; the log line `keyboard toast: TITLE / SUB`. Test: `tests/kbd-toast/run.sh [BUILD_DIR]` (bluetoothd: `tests/fake-bluez`, as above).

## Keys
K1 / K2 / K3 are evdev key codes, `Z` / `X` / `C` (44 / 45 / 46) by default, saved in `settings.json` (`keys`).
- The phone's key row (`POST /keys/learn {k}`) makes the app wait for a key: the next press from any keyboard becomes that button's
  (logged `key K<n> = <code>`, `Se::key_done`), with no action. A key another button has: the two swap. The wait ends after 15 s (`App::key_learn_s`, `real_now`),
  on `DELETE /keys/learn`, or when the phone leaves the screen.
- kms reads every input device with keys (keyboards, consumer controls, remotes): any EV_KEY code below `BTN_MISC` or from `KEY_OK` to `BTN_DPAD_UP`
  (mice, touch and game pads have only buttons). A mapped key goes to the gestures; any other key to the dev keys (`sidecar/README.md`), press only.
- Test: `tests/key-learn/run.sh [BUILD_DIR]` (`--script` `code N` lines: a press and release of the code N).

## Assignment
The left key is the same on every screen; center and right act on the screen shown.

| Screen | Key | Tap | Hold |
|---|---|---|---|
| every | Left | next screen (HUD -> Nav -> Music -> HUD, the phone's order) | auto screen |
| Nav | Center | zoom in | - |
| | Right | zoom out | route action |
| HUD | Center | - | - |
| | Right | - | reset the G maximum and the power curve |
| Music | Center | volume up | next track |
| | Right | volume down | prev track |
| | Center + Right (chord) | play / pause | |

- "-": unassigned, as is the chord on Nav and HUD: the no-op sound only.
- "next screen" locks the HU screen to the one after the screen shown, the same as the phone's HU screen segment. "auto screen" sets it back to auto.
  The order is fixed (no history), so from a screen a press gives the same result every time.
- "Screen" is the screen shown (`hu_eff`), not the phone's setting.
- zoom: one step of the phone's map scale slider (-2..2), clamped at both ends (no wrap).
- volume: the music level relative to the guidance sounds (the phone's music slider, 0..100), 10 per press. The overall volume stays on the car.
- reset: the sport HUD's G maximum marks and power chart (points and peaks) start over (`hud.md` "Motion"); also while the normal HUD is shown.

### Route action
Depends only on whether there is a destination (any of positioning, searching, guiding, error):
- with a destination -> cancel guidance (no confirmation)
- without one -> start guidance to the shared place if one is waiting (as the phone's "ここへ案内" on a share),
  else to the first saved place (e.g. home)

Switching to a shared place while guiding takes two holds (cancel, then start). Only on Nav.

### Shared places expire after 60 s
A shared place is deleted 60 s after it arrives (real time), so a forgotten share is never picked by the key.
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
- Codes: `1`..`7` = (left, center, right) x (tap, hold), then the chord: `1` left tap, `2` left hold, `3` center tap, ... `6` right hold, `7` center + right.
  The same names on the dev keyboard (kms / wayland) and in `--script` lines (tests skip the timing with them; the keyboard sends K1 / K2 / K3).
  The search option dev keys are `T` (tolls), `W` (winding), `I` (wide).
- `App::key_action(KeyButton, KeyGesture)` (`sidecar/src/app.cpp`) is the table, switched on `hu_screen()`;
  `App::route_action()` is Nav's right hold, `HudScreen::reset_records()` HUD's. Starting guidance goes through `PhoneApi::guide_to()`, the body of `POST /dest`;
  a share used by the key is cleared (as the phone's `DELETE /share` after `POST /dest`).
- Every action logs `key <button> <gesture> on <screen>: <result>` (the chord: `key center+right chord ...`), and shows / plays what it did (see "Feedback").
- Test: `tests/key-control/run.sh [BUILD_DIR]` runs every cell with `--display none --script` and compares the log lines,
  each with the key sound it played (`SE key-done` / `SE key-noop` before it, or none).
- K1 / K2 / K3 = left / center / right (`App::key_codes`; "Keys"), from any keyboard (kms, hotplugged, and wayland; `--script` `code N`).
  `Display::on_key(code, pressed)` passes press and release (kms drops auto repeat) to `App::on_key`; other keys act on press only.
  `KeyGestureDetector` (`sidecar/src/key-gesture.hpp`, the three keys) turns them into gestures in real time
  (`ticks_ns()`, so fast-forward and pause don't change them), then calls `key_action`:
  - tap: released before `hold_s`; fires on the release (no wait after it)
  - hold: still down `hold_s` (0.5 s) after the press; fires while held
  - chord: center and right both down, the second pressed within `chord_s` (0.1 s) of the first; fires on the second press.
    A later second press is that key's own tap / hold; left never makes a chord.
  - after a hold or a chord nothing more from those keys until they are released
  `hold_s` / `chord_s` are the knobs. Test: `key-gesture-test.cpp` (meson test `key-gesture`).
  The Free3 (freex) sends each key's press and release as they happen, several keys down at once included, so chords reach the app.

## Feedback
Every press tells what it did (or why nothing happened) by screen and sound, so it works without looking.
Code: `App::key_action` / `route_action` / `key_notice`,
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
| next / prev track | nothing more (the music screen shows it) | none |
| pause / resume | nothing more (the cover shows it) | none |
| next / prev / pause with no tracks | 「曲がありません」 | no-op |
| route: cancel | 「案内を中止」 | done |
| route: guide to the share / the first saved place | 「案内開始」 + the name | done |
| route: no share, no saved place | 「案内先がありません」 | no-op |
| HUD reset (also with nothing recorded) | nothing more (the marks and points go) | done |
| unassigned | nothing | no-op |

- Where: the messages come from the screen's own keys, so they are a pill at the bottom center (icon + text, 「案内開始: <name>」).
  The auto pills show on every screen.
- Pill: slides up 12 px and fades in, stays 1.2 s after the last press, out in 0.25 s; a new text crossfades (0.15 s) and the
  width eases. Gauges: at the right edge, slide in from the right (same timing); one widget at a time (a new one replaces the other).
  - zoom: + / − line icons and five steps; a white capsule slides to the step
  - volume: ten capsules from the bottom, each grows from a dot to full width as the level passes it (white; the level eases)
  - a no-op turns the widget amber and shakes it (5 px, 0.35 s)
- Icons: line icons (`core/line-icons.*`): circled check (done), circled x (cancel), the nav arrow (guidance), a warning
  triangle (no-op), pause, play. The look is the one of every overlay (`hu-ui.md` "Overlays").
- Sounds: `Se::key_done` a soft pop (~1.2 kHz with a pitch drop, 60 ms), `Se::key_noop` two low pops (A3, G3). Like every effect
  they duck the music while they play; volume changes and playback make none (the music itself answers).
- Screen jumps by key go through `hu_mode`, the same as the phone's switch: the same dip (`screen_dip`).

## Left on the phone
Reroute, heading-up / north-up, search options, shuffle / repeat / range have no key.
