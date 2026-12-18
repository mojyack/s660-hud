# Phone (iPhone) web UI

The web UI is `ui/phone/` (`index.html` `app.css` `app.js`); the server and API are `sidecar/src/phone/`.

## Premises
| item | design |
|---|---|
| who operates it | a passenger, or the driver while stopped (not while driving), so it can carry as much as a usual phone app |
| device | iPhone Xs (375x812 pt, safe area top 44 / bottom 34) |
| language | Japanese only |
| look | dark, matching the HU (the palette of `sidecar/src/core/colors.hpp`) |
| name | **the car model ("S660") never appears in the UI** (it may be used with another car). The disconnect text says "車両" (vehicle) |
| music source | the Pi's SD card: `<db>/<artist>/<album>/{NN-title.ogg, cover.jpg}`, one directory = one album. No playlists |
| map scale | the automatic speed-based scale stays; the phone shifts its steps (no fixed scale or temporary override) |
| HU screen | automatic (route -> nav, none -> HUD) + manual lock. The HU has a music screen too |
| saved places | registered from places shared from Google Maps (not from the current position or history) |

## Screens and navigation
Three tabs at the bottom: **Home / Nav / Music**. Tapping a tab returns to that tab's first screen.

```
Home ─┬─ (share notice) ───────────> destination confirm
      ├─ guidance card ────────────> Nav
      ├─ now playing card ─────────> Music
      └─ key control card ─────────> key control
Nav ──┬─ (share notice) ───────────> destination confirm
      └─ saved places ─┬─ tap a row ─> destination confirm
                       └─ edit (toggled in place)
Music ┬─ tap the cover ────────────> artist (albums of the current track's artist)
      └─ library button ───────────> artists ─> artist (albums) ─> album (tracks)
```
- Lower screens go back with "‹ 戻る" at the top left to where they came from (a history stack).
- "ここへ案内" (guide here) on the destination confirm moves to the Nav screen (searching).

## Screen elements
### Home
- Title "ホーム", connection state at the top right (● 接続中 connected / ● 未接続 not connected)
- Share notice (only while a share waits): "共有された地点が届いています" + place name -> destination confirm
  - A share expires 60 s after it arrives (`keyboard-control.md`). A thin bar at the notice's bottom shows the time left (cyan, shrinking left over 60 s;
    smoothed with CSS between the 1 s `/state` values; it only moves down, a new share starts full). When the share goes, the notice shrinks away
- **HU screen** card: segments [自動|HUD|ナビ|音楽] (auto / HUD / nav / music). In auto, the current screen beside the heading ("自動 · ナビ", screen name in cyan)
- **Guidance** card (tap -> Nav), per state:
  - guiding: destination name, remaining / arrival / duration
  - searching: destination name, "経路を探索しています…", a progress bar (only moving; it does not show progress)
  - no route: "目的地なし"
  - error: "経路が見つかりません"
- **Now playing** card (tap -> Music): cover, title, "artist — album", play/pause, next
- **Volume compensation** card: the current gain at the top right ("いま +6.3 dB"), two sliders
  - road noise 0-12 (1 dB steps): "100 km/h で +6 dB"
  - engine noise 0-4 (0.5 dB steps): "1000 rpm ごとに +1.0 dB"
  - 0 is "補正なし" (off). Applies to guidance sounds and music (`music-hu.md`). No explanatory text
- **Key control** card (tap -> key control): the paired keyboard (a green dot when connected, else grey and "（未接続）"),
  or "キーボードが登録されていません". No key assignment here

### Key control
(`keyboard-control.md` "Pairing", "Keys")
- **キーボード**: the paired keyboard (normally one): icon, name, "接続中" (green) / "未接続", [解除] (red; confirmed on a sheet
  "<name> の登録を解除します。もう一度使うには、ペアリングし直してください。"). None: "登録されていません"
  (and "この環境では Bluetooth を使えません" without a system bus)
- Under it the last pairing's result until the next scan: "<name> とペアリングしました" (green) / "<name> とペアリングできませんでした" (orange;
  "Bluetooth が使えません" without bluetoothd), then [キーボードを登録] (none paired) / [別のキーボードに変更]
- While scanning or pairing, instead of the button: **近くのキーボード** (with a small spinner): the found devices, keyboards first, then other input devices,
  then the rest (dimmed, "その他の機器"); "探しています…" while none. Tapping one pairs it (its row: "ペアリングしています…" and a spinner). [中止]
- **キーの割り当て** with a small [?] after it: a tap opens a tooltip under the heading with the whole key table (`keyboard-control.md` "Assignment"):
  per screen (どの画面でも / ナビ / HUD / 音楽) the key or gesture (cyan) and what it does; it fades in / out (0.15 s); a tap anywhere else, or leaving the screen, closes it
  (that tap does nothing else).
  K1 / K2 / K3 rows: a short role (画面の切り替え, 拡大 / 音量＋, 縮小 / 音量−) and its key as a keycap
  (a name for media keys: "音量＋"). Tapping a row waits for a key: the row in cyan, "キーを押してください" / "もう一度タップで中止", a blinking "待機中";
  the key that comes is shown green for 2 s. [初期値に戻す（Z / X / C）]

### Nav
- Share notice (as on Home)
- Route card:
  - guiding: destination name, address, a 2x2 of remaining distance / duration / ETA / toll distance, [再探索] (reroute) [案内中止] (cancel; asks in a confirm sheet)
  - searching: destination name, spinner "経路を探索中…", [中止]
  - error: "経路が見つかりません" with an explanation, [再試行] (retry) [取り消す] (discard)
  - no route: "目的地が設定されていません" with how to share, [登録地点から選ぶ] (pick a saved place)
- With a route (guiding / searching / error): a "登録地点から目的地を変更" row (change destination from saved places)
- **Search options**: three switches (use toll roads / prefer winding / prefer wide roads)
  - Changing them **does not search again**. Below, always: "変更は次の探索から反映されます。今の経路に反映するには「再探索」を押してください。"
- **Map**: orientation [ヘディングアップ|ノースアップ], a scale slider (5 steps: much wider / wider / standard / closer / much closer; "広域" and "詳細" at the ends; "速度に合わせて自動で変わります")

### Destination confirm
- Source: "Google マップから共有 · N 分前" or "登録地点". For a share, the time-left bar below (as in the notice)
- When the open share goes (expired, used by a key, discarded on another device, a newer share): the place stays shown, [ここへ案内] is greyed out
  and disabled (label unchanged), the bar and [破棄] disappear, [登録地点に追加] still works
- Place name, address
- When the coordinates were estimated from the address (the shortcut's fallback coordinates): an orange note "住所から推定した位置です。…"
- Straight distance from the current position, coordinates
- The current search options as chips
- Buttons: [ここへ案内] (with a route: "目的地をここに変更"), [登録地点に追加] (shares only; gone once added), [破棄] (shares only)

### Saved places
- Rows: icon, name, address, straight distance -> destination confirm
- "編集" at the top right toggles edit mode: delete (red circle), rename (input), reorder (drag the handle). "完了" returns
- Below: "Google マップから共有した地点を、確認画面の「登録地点に追加」で登録できます。"

### Music
- Now playing: cover (**tap -> albums of the current track's artist**), title, "artist — album", position bar (display only, no seeking) and times
- Controls: [stop] [prev] [play/pause] [next] [library]
- Volume slider: the music relative to the guidance sounds (overall volume is the car's). No explanatory text
- Settings card:
  - **再生範囲** (play range) [アルバム|歌手|全曲]: what next/prev move through
  - **シャッフル** [なし|アルバム|歌手|全曲]: only ranges up to the play range can be chosen (wider ones shown disabled). Narrowing the play range narrows shuffle with it
  - **リピート** [なし|1 曲|範囲すべて]
- **スペクトラム** card (the HU background's spectrum, `music-hu.md` "Spectrum"): two rows, HUD and 音楽画面, each a segment of five pictograms with a label
  [なし|バー|ウェーブ|ドット|ミラー]. A display setting: usable without tracks (dimmed only while disconnected)
- Artists: name, album count
- Artist: a 2-column grid of albums (cover, name, year / track count)
- Album: cover, name, artist, year / track count, [再生] (a small button under the info beside the cover), the track list (number, title, length; the current track in cyan). Tapping a track plays from it
- Albums without a cover: a gradient colored from the album name + the initial letter

### Disconnected
- Top right "● 未接続" (red); a red strip at the top "車両に接続していません。Wi-Fi の接続先を確認してください。"
- Controls are dimmed and disabled (`.needs-conn`). The display keeps the last known state

## Visual rules
- Palette (as the HU): background gradient `#080e1a` -> `#020308`, card `#0e1422`, border `#1f2a3e`, disabled / outline `#283446`, text `#ebf2fa`,
  secondary text `#8296af`, selection / links cyan `#00dcff`, confirm green `#3cff6e`, caution orange `#ff9600`, danger red `#ff4646`
- Type: the iOS system font (`-apple-system, "Hiragino Sans"`). Body 17 px, screen title 30 px bold (lower screens 19 px centered), numbers 22 px,
  secondary 13-14 px, section headings 14 px (secondary color)
- Tap targets >= 44 pt: segments 44, buttons 52, list rows >= 56, tabs 49 (as the iOS tab bar, with the home-indicator safe area below), sliders 44
- Spacing: 16 left / right, card radius 14, padding 14, 14 between cards
- **Segmented control buttons have equal widths**; labels are shortened to fit ("歌手" not "アーティスト", "全曲" not "ライブラリ", "範囲すべて" not "再生範囲すべて")
- Confirm in green, confirm/secondary actions on a light cyan background, dangerous actions on a light red background; dangerous actions (cancel guidance) ask in a confirm sheet
- Safe areas via `env(safe-area-inset-*)`. `viewport-fit=cover`, `apple-mobile-web-app-capable`, home-screen name "HU"
- As a home-screen app (detected by `navigator.standalone` -> `html.standalone`; there is no manifest, so `display-mode: standalone` does not apply; status bar black-translucent),
  iOS's `100%` is shorter than the screen by the status bar, so `#app` is `100vh` tall; the `html` background is dark too so a gap is never white
- Icons: a tachometer arc (cyan -> orange near the top) and a white nav arrow on the HU's dark navy gradient.
  The favicon is round: `favicon.svg` and `favicon.png` (64 px). The home-screen icon is `apple-touch-icon.png` (180 px, iPad scales the same file),
  a square without transparency (iOS rounds the corners); source `apple-touch-icon.svg`. PNGs are made with `rsvg-convert -w N -h N X.svg -o X.png`

## Behavior
- State: `GET /state` every second. On failure, the disconnected display. After an operation, read again at once (a read issued before the operation is discarded)
- Music: the library is read once with `GET /music/library`. Covers from `/music/cover/<id>`. Volume and compensation are sent when the slider is released.
  Controls are disabled while there are no tracks (loading, no library)
- No map preview

## Server (`sidecar/src/phone/`)
- A small HTTP server on coop, in the main loop's thread, reading and writing the state directly (one request per connection). `--http-port` (default 8660, 0 = off), `--www` (default `<repo>/ui/phone`)
  - connections are served side by side: a silent or slow one does not hold up the others. Test: `tests/http-accept/run.sh [BUILD_DIR] [PORT]`
- Saved files (written to a temporary file, fsync, rename):
  - saved places: `<--data>/places.json`
  - search options, orientation, scale, HU screen, destination, key codes, spectrum styles: `<--data>/settings.json`. Checked every second and written only when changed (by the phone, a key, or ending guidance after arrival); also on exit.
    The destination is searched again at start
  - runs with a scenario on the command line (`--script` `--record`) neither read nor write settings.json (reproducible checks). Nor do runs with HTTP off (`--http-port 0`)
  - `--script` lines `<s> <METHOD> <path> [JSON]` call this API directly on simulation time (not over HTTP; work with `--http-port 0`)
- HU screen: auto is searching / guiding -> nav, otherwise HUD. Guidance ends 10 s after arrival (auto then returns to HUD)
- Scale: one step = 2x (`NavScreen::zoom_step_factor`)

### API
| | |
|---|---|
| `GET /state` | `route` (none / positioning (waiting for the real GNSS fix) / searching / guiding / error), `dest` (name, addr, lat, lon, error, remain_m, dur_s, eta_sod, toll_m), `cond`, `orient` (head / north), `zoom` (−2..2), `hu`, `hu_eff`, `share` (name, addr, lat, lon, approx, age_s, left_s (seconds to expiry, fractional), dist_m), `places` (id, name, addr, lat, lon, dist_m), `pos`, `noise` (road, engine, boost: the current gain in dB), `spectrum` (hud, music: off / bars / wave / dots / mirror) |
| `POST /share {url, name?, addr?, fallback_lat?, fallback_lon?}` | coordinates from the URL (`q=lat,lon` -> the last `geocode` -> `daddr` -> `@` -> `ll`; `nav.md` "Sharing a destination"), else the fallback (`approx: true`). Name and address default to the URL's `q=` / `daddr=` text (without 〒: the first word (+ "1階" etc.) is the address, the rest the name). Answers a sentence (`text/plain`): "ナビに送りました: <name>" or why it failed |
| `POST /share/address {url}` | the address taken from the URL text (plain text, half-width digits, no shop name or floor). A dummy address when there is none (so the shortcut can geocode) |
| `DELETE /share` | discard the share |
| `POST /dest {lat, lon, name, addr}` | search with the current options and guide |
| `DELETE /route` / `POST /route/reroute` | cancel guidance / search again |
| `POST /debug/position {lat, lon}` | put the dummy GNSS car there (stopped; cancels guidance). For checks and demos without the real GNSS (`sidecar/scripts/demo/*.txt`) |
| `PUT /settings {toll, winding, wide, orient, zoom, hu, noise: {road, engine}, keys: [K1, K2, K3], spectrum: {hud, music}}` | any subset (also within `spectrum`; unknown styles are ignored). Search options apply from the next search. `keys`: three different codes, else 400 (the rest still applies) |
| `POST /places {name, addr, lat, lon}` / `PUT /places/{id} {name}` / `DELETE /places/{id}` / `PUT /places/order {ids}` | saved places |
| `GET /state` `music` | `loaded`, `tracks` (count), `playing`, `range` (album / artist / all), `shuffle` (off / album / artist / all), `repeat` (none / one / all), `level` (0-100, the music relative to the guidance sounds), `track` (id, title, artist, album (id), album_name, album_artist, no, len, pos), `next` (the next title) |
| `GET /music/library` | `artists`: [{name, albums: [{id, name, year, cover (URL or null), tracks: [{id, title, len}]}]}]. Artists are album artists (ALBUMARTIST) |
| `GET /music/cover/{album id}` | cover.jpg as is (`Cache-Control: max-age=86400`; the URL carries a hash of the directory, so a replaced cover is never stale) |
| `POST /music/play {track}` | play from that track (the queue is rebuilt from the current play range) |
| `POST /music/toggle` / `next` / `prev` / `stop` | play/pause, next, previous, stop (pause at the track start) |
| `PUT /music {range, shuffle, repeat, level}` | any subset. Shuffle never gets wider than the play range |
| | `/music*` answer 503 until the library is read and has tracks |
| `GET /state` `bt` | `can_pair` (on the system bus), `devices` (paired: addr, name, connected), `op` (none / scan / pair / remove), `found` (the scan's: addr, kind (keyboard / input / other), name), `target` (the name being paired), `result` (none / paired / failed, until the next scan / pair / remove), `name` (the result's), `reason` (failed: nobluetooth / failed / timeout / error) |
| `POST /bt/scan` / `DELETE /bt/scan` | scan for 60 s (stops a pairing) / stop a scan or a pairing |
| `POST /bt/pair {addr}` | pair it (stops a scan); the other paired devices are removed when it succeeds |
| `DELETE /bt/devices/{addr}` | unpair it |
| | `/bt/*` answer 503 without a system bus, 409 while a remove runs. All answer the state |
| `GET /state` `keys` | `codes` (K1, K2, K3: evdev key codes), `learn` (1-3: waiting for that key's press; null) |
| `POST /keys/learn {k}` / `DELETE /keys/learn` | wait for the next key press for K`k` (1-3; 15 s) / stop waiting |

### Wi-Fi access point
`sh sidecar/scripts/ap.sh start|stop` (hostapd + dnsmasq, needs root). In car mode `/etc/s660/late` starts it at boot with `DATA=/data/sidecar` (`os-image.md`).
Settings in `<data>/ap.conf` (created on first start with a random password; not in git): SSID `HU`, WPA2, `192.168.66.1/24`.
The AP is a virtual interface (`huap0`) added to the first phy; a client connection on the same phy (iwd's wlan0) keeps running.
The chip uses one channel only: wlan0's channel while it is connected, else `CHANNEL` (default 6). If wlan0 moves to another channel, stop and start again.
DHCP hands out no gateway or DNS, so the iPhone keeps using mobile data for the internet (the shortcut's "expand URL" works).
On a development host, iwd is stopped (the interface is recreated) and systemd-networkd gets a static-address config in `/run`; `stop` restores them.

### iOS shortcut "ナビへ送る" (send to nav)
The Pi extracts the address from the URL (`POST /share/address`); the iPhone's geocoder turns it into coordinates:

| # | action | settings |
|---|---|---|
| 1 | receive "text and 2 more" input from the share sheet | details (ⓘ): "show in share sheet" on. If there is no input: stop and respond |
| 2 | get current location | result unused (note 1) |
| 3 | get URLs from the shortcut input | |
| 4 | expand URL | input: the URL of 3 |
| 5 | get contents of `http://192.168.66.1:8660/share/address` | POST, JSON: `url` = the expanded URL. Returns the address text |
| 6 | add the URL contents to the variable `fetch1` | "add to variable" (note 2) |
| 7 | get location details: latitude from `fetch1` | |
| 8 | get location details: longitude from `fetch1` | |
| 9 | get contents of `http://192.168.66.1:8660/share` | POST, JSON: `url` = the expanded URL, `fallback_lat` = 7, `fallback_lon` = 8 |
| 10 | show notification "ナビページを開いてください" | fixed text; the Pi's answer (the contents of 9) is not shown |

Notes:
1. **Without "get current location", 7 and 8 return 0 instead of geocoding** (without an error). The first run asks for location permission: choose "while using the app".
   The shortcut does not appear in the "location services" settings until it is allowed
2. Passing 5's result (`text/plain`) straight to 7 stops with "could not convert text to a location". Through a variable (or a "text" action) it is passed as a string
3. An empty string in 7 stops the shortcut, so the Pi returns a dummy address "東京都千代田区丸の内1丁目" when the URL has no address (pins, routes);
   the URL's own coordinates take priority then, so the dummy coordinates are never used
4. The Pi converts full-width digits and "−" in the address to half-width (for the geocoder) and drops shop names and "1階"
5. "Expand URL" occasionally returns the short URL (`maps.app.goo.gl`) unexpanded; the Pi then answers "URL を展開できませんでした…" (not shown on the iPhone, since 10 is a fixed text)
6. "Match text" (regex) is not available on the target iOS; this version uses neither regexes nor "if"
7. On the first run iOS asks for "local network" access

Share kinds seen working: pins (`q=lat,lon`), places (`q=〒… address name`, geocoded from the address), address only (`q=〒… address`, the name is the address).
