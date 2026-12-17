# HU screens: common parts

Everything the app draws on the head unit: the nav, HUD and music screens and what overlays them.
Screen-specific design: `nav.md`, `hud.md`, `music-hu.md`, `enforcement.md`, `keyboard-control.md`.

## Output
- Everything is drawn as GLES2 triangles in a **480x272 logical canvas** (= the HU panel, `protocol-spec.md` §11), mapped onto the output framebuffer (`core/render/renderer.*`).
- Displays (`core/display/`): `kms` (direct DRM/KMS with GBM and page flips; the connector's current mode, the HU's 720x480), `wayland` (development), `none` (headless).
  On a mode bigger than the HU's (a PC monitor) KMS renders the panel's 480x272 and lets the display controller scale the primary plane by a whole number, centered
  (`NAV_DRM_MODE=WxH` picks a mode). The HDMI sink takes 1-3 s to lock onto a new signal, so a black mode-sized framebuffer is shown at once at start and the first frame keeps that mode.
- Frame pacing is non-blocking (coop); the target is the Pi Zero 2W at 60 fps.
- Lines and strokes are at least 2 px: 1 px detail is lost in the HU's 720x480 -> 480x272 scaling.

## Text
- FreeType with a glyph atlas (`core/render/text.*`). Default fonts Noto Sans CJK JP Regular / Bold (`--font`); the HUD uses its own embedded Oxanium Bold (`hud.md`).
- `TextCache::prefetch()` reads both .ttc files into the page cache in the background after the first frame: a glyph whose outline is not cached costs ~3 ms on the Zero 2W (scattered SD reads).
- Text is placed by its ink, not the font box: `TextCache::ink_top` centers the visible shape (a half pixel goes up), `ink_rows()` gives the shape's rows.

## Screens
- Three screens: nav, HUD, music. The HU screen is auto or locked by the phone (`phone-ui.md`) or a key (`keyboard-control.md`). Auto is searching / guiding -> nav, otherwise HUD.
- Switching dips to black: the shown screen darkens in 0.15 s, switches at the darkest point and brightens in 0.15 s (`App::screen_dip`).
  Only one screen is drawn per frame; the dip adds one full-screen rectangle during the switch.

## Animation
Every change on the HU animates (the rules are in the project's AGENTS.md "HU UI: animate every change"). Shared helpers in `core/anim.hpp`:
- `Anim`: 0..1 over `dur` seconds, ease-out cubic both in and out; reversing mid-way restarts the curve from the current position.
- `Crossfade<T>`: content replacement; text fades the old out in the first half and the new in during the second (two texts are never mixed).
- Opacity via `Renderer::set_alpha()`. Everything runs on real time (`real_dt`). Exponential approaches (e.g. `SmoothZoom`, `approach`) for continuous targets.

## Overlays (glass)
Every part drawn over a screen (toasts, key pills and gauges, the nav's status chips, info strip, enlarged panel, notices, the enforcement tile) has one look,
the glass card of `core/glass.hpp`: a translucent dark fill (`{14, 18, 28}` alpha 205) with a 1 px light edge drawn on top of the fill (white alpha 38), no shadow,
6 px from the screen edges and between cards, corner radius 10 (pills: half the height). No background blur (no extra full-screen pass).
The key control's press mark (`keyboard-control.md` "Press mark") is the fill without the edge.
Icons are line icons (`core/line-icons.*`): anti-aliased sheets at 16 / 20 / 26 px rendered on the CPU from distance fields.

## Toasts (`core/toast.*`)
A short notification over any screen: an icon (or a picture: the music cover; or a custom painter: the nav arrow), a title, a sub line, and a gauge of the time left.
- A toast that belongs to a screen (HUD, Nav or Music) is not shown while that screen is shown (the screen shows it itself); toasts that belong to none show on every screen.
- Rounded glass cards stacked down the left edge, any kind, the same kind too, no limit: a new one goes below the others; when one goes, the ones below slide up (`approach`, τ 0.06 s).
- In: slides in from the left in 0.35 s. Out: fades in 0.3 s while dropping 8 px. Height 50 px (on one line the text is aligned to the icon's height).
- The gauge is a thin line at the bottom, shrinking from the right; it empties before the exit, stays empty 0.15 s, then the toast leaves
  (the last 2 px fade so the round cap does not linger as a dot).
- A title or sub line longer than the card ends in "…". `Toast::slashed` strikes the icon through (a gap cut around the slash, as the nav's chips): off / gone.
- Users: arrival, the track (`music-hu.md`), guidance / reroute / enforcement on the other screens (`nav.md`, `enforcement.md`), shared places (60 s, pin icon, `keyboard-control.md`), key feedback, the keyboard's connection (`keyboard-control.md` "Connection").

## Sounds (`core/sound.*`)
- One stereo 48 kHz stream (the HU is silent at 44.1 kHz) written by an audio thread; never stops (silence when idle). Music mixes under it (`music-hu.md`).
  Device from `$NAV_ALSA_DEVICE` (unset: silent). Every play logs `SE <kind> t=<sim_time>` (checked by the headless tests).
- Every effect has a soft marimba-like timbre (`Sound::init`'s `Note`): 1.5 ms attack, a pitch falling from 1.15x over the first 4 ms, a ~4x overtone that decays fast.
- The effects (`Se`):

  | kind | when | notes |
  |---|---|---|
  | prenotice | 300 m / 1 km before a maneuver | G5 -> C6 |
  | imminent | 100 m / 300 m before | D6 x3 |
  | pass | passing the maneuver | A5 |
  | reroute | a new route arrived after leaving the route | E6 -> A5 |
  | no_route | a search failed | E5, E5 (light) then a low C5 (lower than any guidance sound) |
  | arrive | arrival | C6 E6 G6 + C7 |
  | enf_first / enf_over | enforcement warning (`enforcement.md`) | alternating E6 / C6 |
  | key_done / key_noop | key feedback (`keyboard-control.md`) | a pop ~1.2 kHz with a pitch drop (60 ms) / two low pops A3, G3 |
  | share | a place was shared from the phone | E6 -> A6, short rising |
  | kbd_on / kbd_off | the key control's keyboard connected / disconnected (`keyboard-control.md`) | the key pop, 660 -> 990 Hz / 990 -> 660 Hz |
- Music is ducked while an effect plays.
