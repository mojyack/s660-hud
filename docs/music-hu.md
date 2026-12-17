# HU music screen

Code: `sidecar/src/music/` (library, player, stream, screen), `core/sound.*`, `core/spectrum.*` (the background spectrum).
The HU only displays; control is on the phone (`phone-ui.md`) and the keys (`keyboard-control.md`), so the screen has no buttons.

## Layout (480x272)
- Background: the current cover blurred over the whole screen (opacity 0.75), `#020308` at 0.55 on top. The blurred image is made once per album
  (never blurred per frame): blur (~σ22), opacity, gradient and the `#020308` layer are composed on the CPU into one 120x68 image and stretched.
  One full-screen draw normally, two only during an album crossfade.
- Top center: cover 128x128 (x 176, y 18, corner radius 6). The cover is `cover.jpg`, **cropped to a center square**.
- Title: 28 px bold, centered, baseline y 182.
  - Wider than 432 px (x 24-456): scrolls: 2 s still -> left at 40 px/s -> the start follows 56 px after the end -> repeat. Both edges (4% each) fade
    (the clip is split into 8 steps per edge).
- "artist — album": 15 px, centered, y 208, opacity 0.8.
- Position bar: x 60-420, y 226, 4 thick. Elapsed time on the left, track length on the right (13 px).
- Bottom: "次  <next title>" (next) 13 px, centered, y 258, opacity 0.7.
- Paused: the cover darkened (`#020308` 0.55) with ⏸ in the middle (two white bars on a black circle). The bar in the secondary color (`#8296af`).
- Albums without `cover.jpg`: a dark square with ♪; the background is a gradient, not a blur.
- Spectrum (if chosen, "Spectrum" below): over the background, under everything else; pale white `#d7e4ff` at 0.75 of the HUD's opacity,
  0.7 of its height. The mirror's line is the cover's middle (y 82) and its bars leave the cover's span (x 172-308) out.

## The two top badges (translucent black rounded strips, height 28)
- Top left: the track number **within the album** (regardless of the play range). Icon i1 (three lines, a ▶ pointing at the middle one; ▶ and the middle line white,
  the others `#505f78`) + number 20 px bold (`FontSize::mdb`) + "/ total" 15 px in the secondary color.
- Top right: [play range] | [shuffle] [repeat]
  - Play range (always white): album = a disc (circle + center dot), artist = a person, all = three discs stacked apart.
  - Shuffle and repeat: on = cyan, off = `#505f78`.
  - Repeat one: a cyan circle badge with "1" at the repeat icon's lower right.
- Icons 20x20, stroke 2.4 (1 px lines vanish in the HDMI downscale).

## Motion (real time, ease-out cubic)
- Track change (0.5 s):
  - Cover: the old one moves 48 px sideways, shrinks to 75%, darkens as it recedes (`#020308` up to 0.45) and fades out.
    The new one comes from the other side's 48 px / 75% / dark state to its place in front, drawn on top.
    Direction: next track -> the new cover comes from the right; previous -> from the left.
  - **Within the same album the cover and background do not move** (only the text etc. switch). The new cover is loaded first; the change starts once it is ready.
  - Background blur: crossfade in 0.45 s.
  - Title and "artist — album": crossfade, the old leaving 6 px upward, the new coming 6 px from below.
  - Top-left number: rolls (the old leaves 10 px upward, the new comes from below, clipped to the strip).
  - Position bar: no animation, jumps to the new track's position. Track length, elapsed time and the "next" line crossfade.
  - A long title starts scrolling 2 s after the new track starts. It stops while paused.
- Pause / play: the cover's darkening and ⏸ fade in 0.2 s; the bar color switches white <-> secondary at the same time.
- Shuffle / repeat on/off: the icon color fades in 0.2 s.
- The repeat-one "1" badge: appears in 0.25 s with `ease_out_back` (overshoots a little); reversed when it goes.
- Play range icon change: crossfade.
- Entering / leaving the screen: the common screen switch (dip to black, `hu-ui.md` "Screens").

## Track toast
- On the other screens (nav, HUD) a track change shows the common toast (`core/toast.*`): a rounded cover thumbnail (36x36, radius 6), accent cyan,
  title = track title, second line = "artist — album".
  - The cover is loaded in another thread on every album change (`App::toast_cover`); it fades in from the note icon (`LineIcon::note`) in 0.25 s
    when loaded. Without `cover.jpg` the note stays. Toasts stack, so the textures of the last 4 albums are kept.
- Not shown on the music screen.

## Library
- `--music DIR`. At start, another thread walks every .ogg under DIR and reads **the file's own tags (Vorbis comments)** (the `tracks` files are not used).
  - TITLE (else the file name), ARTIST, ALBUM, ALBUMARTIST / ALBUM ARTIST, TRACKNUMBER / track (else the leading number of the file name); the length from the file.
  - Album = the directory holding the .ogg files. **Multi-disc sets are one album per disc** (the top-left number and total are within the disc; disc 1 -> 2 moves the cover).
  - Order: by directory path (artist -> album names starting with the date), within an album by track number.
  - The "artist" play range groups by ALBUMARTIST (else ARTIST).
  - Cache: `<data>/music-cache.json` (path, mtime, size -> tags, length). Only files whose mtime or size changed, and new files, are opened; rewritten when anything changed.

## Playback
- Output: music and sound effects mixed into one stereo 48 kHz stream (the HU is silent at 44.1 kHz: `protocol-spec.md` §11), written to ALSA by a dedicated audio thread
  (1024 frames per write, ~100 ms buffer = the sound-effect latency). Silence keeps flowing when nothing plays (so the HDMI sink does not drop the start of a sound).
- Decoding: libvorbisfile (in the audio thread). Anything not 48 kHz (44.1 / 96 kHz) is resampled with libsoxr (SOXR_HQ).
- **Gapless**: the track that follows (`Player::follower()`) is handed to the audio thread in advance and continued within the same write when the current one ends;
  the resampler is reused when the rate is the same. Only when the next track is not decided yet (shuffle wrapped around; the next order is made then) is there a small gap.
- **ReplayGain**: REPLAYGAIN_ALBUM_GAIN / _TRACK_GAIN (limited by _PEAK so it does not clip). Album gain without shuffle, track gain while shuffling. No preamp; 1x without tags.
  Per track, switching exactly at the gapless boundary; gain changes ramp over ~10 ms.
- Volume: the overall volume is the car's. Inside the app only:
  - **Music level** (`Player::level`): the music relative to the (fixed) guidance sounds. The phone's slider 0-100 on a square curve (`Player::gain`), default 80.
  - **Noise compensation** (`vehicle/noise-gain.hpp`): raises guidance sounds and music together with the cabin noise.
    gain dB = road x speed / 100 km/h + engine x (rpm − 850) / 1000 rpm (RCN `speed`, `engine_speed`), at most +12 dB.
    Rising with τ 0.5 s, falling with 2 s (so rpm dips between shifts do not pump). Back to 0 when no RCN for 3 s.
    The coefficients are the phone's "volume compensation" (road 0-12 dB, engine 0-4 dB; default both 0 = off).
  - To avoid clipping the output is lowered by the maximum gain (12 dB) when standing still. That factor (`Sound::master`) is applied last in the audio thread (ramped over ~20 ms).
- Position: the audio thread records where in the output each track segment starts; the main thread derives the track and position from the frame being *heard*
  (frames written − device delay). The shown track switches when the sound actually switches.
- Pause, resume and skips fade over 10 ms (no clicks).
- Mixing with sound effects: the music is ducked to 0.35x while an effect plays (down in 50 ms, back in 50 ms).
- Without an audio device (`--display none`, no `$NAV_ALSA_DEVICE`) the main thread pulls the stream itself each frame (`Sound::pump`, frame time x 48 kHz),
  heard at once: decoding, gapless changes, track ends and the spectrum work as with a device (no sound effects are mixed).

## Spectrum
A faint spectrum of the music being heard, behind the HUD (`hud.md`) and the music screen. The style is chosen per screen on the phone
(`phone-ui.md` "Music"): off / bars / wave / dots / mirror. Mocks: `var/spec-mock/`.
- Source: the audio thread copies the music it outputs (before the ducking under effects and `Sound::master`) into a ring by stream frame (`SpectrumTap`).
  Each frame the main thread takes the 2048 frames just before the frame being heard, so the picture follows the sound, not the decoder.
  The music level is divided out (ReplayGain stays, so tracks look alike whatever the level); level 0 shows nothing.
- Analysis (main thread, only while a screen shows a style): Hann window, 2048-point FFT, 64 log-spaced bands 40 Hz-16 kHz (the strongest bin in each),
  +3 dB per octave around 1 kHz, −45..−15 dBFS -> 0..1. Levels rise with τ 30 ms and fall with τ 220 ms; peaks hold 0.35 s, then fall 0.7 / s.
  Paused or stopped, the output is silent, so everything falls to 0.
- Styles (480x272; HUD heights; color and opacity from the screen):
  - bars: 48 bars from the bottom edge, up to 150 px, a vertical gradient (stronger at the bottom), a 1.5 px peak mark over each
  - wave: a filled curve of the levels (up to 130 px, a 1.4 px edge) with a slower curve (τ 0.6 s, 1.15x) behind it
  - dots: a 40 x 14 matrix like the rpm LEDs (8.5 x 5 px), the column's level lights its dots, each on / off with τ 20 ms; unlit dots stay faint
  - mirror: 64 bars up and down from a line (HUD: the middle, up to 84 px each way), the lows in the middle and the highs at both edges
- A style change crossfades in 0.3 s.

## Saved state (`<data>/settings.json`, `music`)
- Track (path), position (rounded down to 10 s, so playback writes at most every 10 s), paused, play range, shuffle, repeat, music level (`level`).
  The noise compensation coefficients are settings.json's `noise`.
- At start: once the library is read, play from the saved position of that track; if the track is gone, from the first track.
- The shuffle order is not saved (made again each start; the shuffle seed differs each start, fixed with `--display none`).

## No tracks
- ♪ in the middle (secondary color), the reason (20 px), a hint (13 px, secondary color):
  - loading: "曲を読み込んでいます…"
  - no `--music`: "音楽のフォルダがありません" / "起動オプション --music で指定してください"
  - no .ogg: "曲がありません" / ".ogg がありません: <DIR>"
- Text changes crossfade. When the first track arrives, this screen fades out in 0.3 s into the playing screen.
