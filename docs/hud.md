# HUD (vehicle information screen)

Code: `ivi/src/hud/hud-screen.*` (screen and motion), `gear-estimator.hpp` (gear rules, tested by `gear-estimator-test.cpp`),
`ivi/src/vehicle/ftavn-feed.*` (RCN from ftavnd's socket), `session-log.*` (JSONL replay). RCN decoding is `ftavn/src/protocol/rcn.*` (shared with the daemon).

## Data sources
- Vehicle data comes from ftavnd (`ftavn-daemon.md`): the app reads `--vehicle-socket` (`/run/ftavn.sock`).
  `--vehicle-log FILE` replays a recording on simulation time (so fast-forward and headless recording work).
- Field meanings: `protocol-spec.md` §7.
- Values: RCN is 10 Hz, so values are delayed by one sample and interpolated linearly between samples (100 ms late, no steps).
- G: the car's accelerometer, lateral `horizontal_gravity`, longitudinal `vertical_gravity` (positive when decelerating, so negated).
  Both get an exponential smoothing with τ 0.2 s per RCN sample.
- Fuel economy is RCN's instantaneous `moment_fuel_consumption`. When it is 204.6 (fuel cut / stopped) or <= 0 (also seen when stopped),
  the bar is full and the number shows `--` (number and `--` crossfade in 0.2 s).

## Gear estimation
The car does not report the gear (6MT): `shift_stage`, `cvt_shift` are 0, and nothing in RCN shows clutch or neutral (`protocol-spec.md` §7).
It is estimated from rpm / (km/h), which clusters per gear (1st ~168, 2nd ~103, 3rd ~69, 4th ~51, 5th ~39, 6th ~31), a match being within ±6%.
- While the ratio matches the confirmed gear, it stays confirmed (stability is not checked).
- Another gear is confirmed after 3 matching samples in a row with the ratio changing less than 3%.
- One mismatching sample is ignored as noise; 2 in a row make the gear "unknown".
- Below 5 km/h: "stopped".

## Look
Panel 480x272, square pixels. No Japanese on the screen: only numbers and units; items are shown by icons. Graphs only on the sport screen.
- Select OFF = normal screen (accent light blue). Select ON (`binary_information` bit5) = sport screen (accent red, matching the red meter lighting).
- Both screens: an rpm strip along the top: 40 LEDs for 3700-7700 rpm (100 rpm each, the top end is the fuel cut); light blue up to 6000 rpm, orange up to 7200 rpm, red beyond.
  All dark below 3700 rpm. No rpm number.
- Normal: on the left a large boost ring (turbo icon + value + kPa inside), gear in the middle, brake and accelerator vertical gauges on the right.
  Bottom row: water temperature, intake temperature, voltage, fuel economy (icon + value + range bar; blue when cold, red when too hot).
- Sport: a large G circle on the left half (combined G value at its top left); on the right column gear, power curve (estimated torque + estimated power),
  pedal trace (last 10 s, accelerator and brake only), water temperature, intake temperature, voltage.
- rpm LEDs: each LED is either on or off, no intermediate brightness (on once the value reaches that LED's 100 rpm). A lit LED has a soft glow, no highlight;
  an unlit LED keeps a faint trace of its color. The glow is a pre-blurred rectangle texture (GL_ALPHA, made at start) drawn tinted, never blurred per frame.
- Gear: the neighboring gears faintly above and below the number; changes roll like a drum.
- Brake and accelerator: gauges of 18 segments, brighter toward the top. Segments are on or off (on once the value reaches that segment).
  The brake uses a square-root scale of 0-10 MPa like the stock display: 0 up to 72 kPa (the released value); 1 MPa is 1/3,
  normal braking (up to ~1.2 MPa) 6 segments, a hard press while stopped (~5.5 MPa) 13. No number. The sport screen's pedal trace uses the same scale.
- Boost gauge: framed (outer and inner lines, divisions every 50 kPa). A gradient from white near 0 to red for positive and blue for negative
  (fully red / blue at 60% of the scale). The number and icon take the color at the current value.
- G circle: accelerating moves the dot down, braking up (the way the body is pushed).
- Fonts: all HUD text is Oxanium Bold (SIL OFL 1.1, `ivi/src/hud/oxanium-bold.ttf`, reduced to ASCII and ° (10 KB), embedded with `#embed`).
  Each size is 1.11x the Noto size so the digit heights match. The sport screen's bottom tiles are narrow: values drawn at 0.85x, widths 72 / 62 / 72
  (fits water 105 and voltage 14.8).
- Background: the theme color (normal light blue / sport red, blended with the Select transition) layered from the bottom: over the lower 60%
  a gradient from 25% at the bottom edge to 0% upward (one translucent quad).
- Spectrum of the music (if chosen: `music-hu.md` "Spectrum") over the background, under everything else, in the theme color
  (follows the Select switch with the background).

## Motion
- rpm LEDs and pedal segments: on / off switch with a τ 20 ms fade (both ways). From 7200 rpm the whole strip blinks 0.1 s on / 0.1 s off (shift light; same τ 20 ms).
- Gear: when the confirmed gear changes, the drum rolls vertically in 0.25 s (upward on upshift).
  While unknown, the last confirmed gear is shown at 30% brightness and the neighbors are hidden. Stopped: a short dash instead of the number.
- G circle: the dot's trail fades over the last 1.6 s. The max markers extend smoothly when updated.
- The G maximum and the power curve points are not saved; in car mode the app restarts every IG cycle, so they are per drive.
  The key control's HUD right hold resets them (`keyboard-control.md`, `HudScreen::reset_records`): in 0.35 s (ease-out, real time) the old max marks
  slide to the center and fade, the old chart points fade, the peaks (kW / Nm) count down to the new ones. New values build up at once.
- Opening at engine start (when the HUD is the first screen, ~1.2 s): from black, the LEDs float in from the left -> the boost ring's frame is drawn
  from the left -> tiles and gauges float up from below. From 0.35 s for 0.8 s a "sweep": LEDs and pedal gauges go full and back (LEDs and segments one by one),
  boost swings from -100 to +120 and back to the real value, the gear drum rolls to 6 and back. Numbers count up from their minimum to the real value.
  The boost ring and number wait at -100 until the sweep (the number appears from 0.15 s); during the sweep the numbers follow the values.
  On the sport screen the G circle spreads instead of the boost ring, with a red ring expanding from the center.
- When the opening plays: on the first RCN while the HUD is shown (with `--vehicle-socket`: the HU has finished booting and shows the picture;
  until then the HUD shows only the background — at app start the HDMI is still syncing and nothing would be seen), and on engine start
  (rpm from below 300 to 400 or more). Without the socket (replays etc.): when the HUD is shown within 3 s of start. Key `O` plays it too.
- Select switch (~1.25 s): elements on only one screen fade out in 0.22 s. Gear and the water / intake / voltage tiles move to their new places (0.08-0.45 s).
  The background color switches. LED colors are the same on both screens and stay. New elements come in from 0.25 s, then the same sweep from 0.45 s.
- Spectrum: hidden while waiting for the first RCN and during the opening; it fades in (0.3 s) from 1.2 s, after the sweep.
  An opening on engine start fades it out (0.3 s) first. It stays through the Select switch.
- Key `V` flips Select (for checking without the car).
