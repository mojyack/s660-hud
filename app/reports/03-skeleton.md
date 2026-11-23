# 03-skeleton 報告

## 1. やったこと

前回（試行 3、利用上限で停止）の成果物が `src/` に残っていて、ビルドも通る状態だった。それを土台にして、足りない点・不具合を直して完成させた。

### ファイル一覧と役割
| ファイル | 役割 |
|---|---|
| `meson.build` | C++23、`warning_level=3`。依存は `sdl3`・`sdl3-ttf`。`src/map/` はまだ組み込んでいない（後でマスターが足す） |
| `submodules.txt` | `cutil`・`cutil-macros`（swaybarpp と同じ commit） |
| `src/util`、`src/macros` | submodule へのシンボリックリンク（swaybarpp と同じ置き方） |
| `src/main.cpp` | 入口。`--dump-se`・`--sound-test` は App を作らずに処理する |
| `src/args.hpp` | 起動オプション（`Options`、`parse_args`、`--help`） |
| `src/app.hpp/.cpp` | `App`: ウィンドウ / 画面なし、メインループ、キー処理、`--script`、録画、スクリーンショット、経路のオーバーレイ、自車マーク、拡大パネルの地図、統計。`SmoothZoom`（縮尺の補間） |
| `src/clock.hpp` | `SimClock`: シミュレーション時刻（×1/×4/×16、一時停止） |
| `src/geo.hpp` | `LatLon`、距離・方位・ポリライン上の補間 |
| `src/nav-types.hpp` | 共通の型: `Fix`、`SearchOptions`、`Maneuver`、`Route`、`RouteRequest`、`GuidanceEvent`、`TrackState` |
| `src/position-source.hpp` | `PositionSource` インターフェース |
| `src/dummy-gnss.hpp` | `DummyGnss`（スタブ。経路に沿って 50km/h 一定で走る。`deviate()` で横に外れる） |
| `src/router.hpp/.cpp` | `Router` インターフェース、`StubRouter`（L 字の経路と右左折 1 回）、`RouterService`（ワーカースレッドで非同期実行） |
| `src/route-tracker.hpp` | `RouteTracker`（簡易版だが動く。スナップ、30m×3s で経路外、予告・直前・通過・到着・リルート） |
| `src/map-renderer.hpp` | `MapView`、`MapRenderer` インターフェース、`PlaceholderMap`（地図の代わりに背景とグリッド） |
| `src/ui.hpp/.cpp` | `Ui`: 情報帯、拡大パネル、右上の状態表示、到着表示。`draw_turn_arrow`、`fmt_distance`、`fmt_clock` |
| `src/render/renderer.hpp` | `Renderer`: `SDL_RenderGeometry` で描く図形（太線、三角形、円弧、グラデーション）。GLES2 の範囲だけを使う |
| `src/render/text.hpp` | `TextCache`: SDL3_ttf のテキストエンジン。`(サイズ, 文字列)` ごとに `TTF_Text` をキャッシュする。そのフレームで使わなかったものは `frame_end()` で捨てる。サイズは xs13/sm15/md20/lg28(Bold) |
| `src/sound.hpp/.cpp` | `Sound`: SE 5 種を合成して再生する。WAV に書き出せる |
| `src/presets.hpp` | プリセット 4 つ（座標は**仮**） |
| `src/colors.hpp` | 配色（HUD と同じ濃紺系） |
| `reports/03-skeleton/*.png` | 確認用のスクリーンショット |

### 今回の変更（前回の成果物から）
- **拡大パネル**: 左半分のパネルに、拡大した地図の枠（案内地点が中心。ヘディングアップのときは進入方向が上）、大きな矢印、カウントダウン、道路名、方面を描くようにした。パネルを開いている間は、メイン地図の自車を右半分の中央（x=360）に移す。
- **経路の描画**: 縁取りした経路線を描く（メイン地図は 5px、パネルは 7px で強調）。`MapRenderer::project()` で投影する。画面外の区間は描かない。
- **`MapView` に `anchor_x/anchor_y` と `anchor(w,h)` を追加**（既定値はこれまでと同じ: x=w/2、y=h/2（ノースアップ）または h×0.62（ヘディングアップ））。`MapRenderer` に仮想関数 `project()` を追加した（既定の実装は局所平面近似）。
- 情報帯を 34px から 38px にした（文字の下が切れていた）。「残り」「到着」はラベルと値を横に並べた。右上の状態表示に背景を付け、オフの項目も読める色にした。
- 縮尺を速度から決めるとき、急に変わらないように補間するようにした（`SmoothZoom`。対数空間で時定数 1.5 秒、実時間で進める）。
- 録画では、最後のフレームを必ず書き出す（到着画面が残るように）。同じ秒に撮ったスクリーンショットは `-1`、`-2` を付けて区別する（上書きしない）。
- `StubRouter` の経路を L 字にした（右左折・拡大パネル・SE の流れを、本物の曲がり角で確かめられるように）。道路名・方面名は日本語のダミー。
- `DummyGnss`: 経路の終点で方位が 0 になる不具合を直した。
- SE: 各音の終わりに 15ms のリリースを付けた（末尾が 0 で終わり、クリックノイズが出ない）。
- ディスプレイを開けないときのエラー: 要求したドライバ名と、`/sys/class/drm/*/status` で `connected` になっている出力の一覧（無ければ「is HDMI plugged in?」）と、対処方法を出すようにした。
- ETA の時計: 画面ありでは起動時の現在時刻が基準。画面なしでは 12:00 を基準に固定した（録画を再現できるように）。
- `--data` の解決: 絶対パスか、カレントディレクトリに在ればそれを使う。無ければ `<実行ファイルのディレクトリ>/../DIR` を探す（`build-03/s660-nav` から `nav/data` が見つかる）。
- `--font-bold` を追加した。`--hu`・`--fullscreen` のときはマウスカーソルを隠す。
- stdout を行バッファにした（cutil の logger は INFO を stdout、WARN/ERROR を stderr に出すので、リダイレクトしたときに順序が崩れないように）。
- 使っていなかった `src/third_party/stb_image_write.h` を削除した（SDL 3.4 に `SDL_SavePNG` があるため不要。`.gitignore` の `third_party/` に該当していて、git には入っていなかった）。

## 2. 検証結果

すべて `nav/` で実行した。scratch は `/tmp/nav03/`。

- **ビルド**: `meson setup build-03 && ninja -C build-03 -j3` で、警告 0（gcc 16.1.1、warning_level=3）。
- **`--help`**: 全オプション・キー・KMSDRM での起動例が出る。
- **画面なし + 録画**: `./build-03/s660-nav --headless --preset city --speed 4 --record /tmp/nav03/rec2 --record-every 15 --max-sim-time 400`
  - `video=offscreen, renderer=opengl`。シミュレーション時刻 244.7 秒（1835 フレーム）を実時間 約 3.5 秒で回し、到着の 2 秒後に終了した。PNG は 124 枚（最後のフレームを含む）。
  - SE のログ: `prenotice t=78.67` → `imminent t=93.07` → `pass t=100.27` → `prenotice t=222.40` → `imminent t=236.80` → `arrive t=242.53`。予告（300m）・直前（100m）の距離どおり（50km/h = 13.9m/s で 200m ≈ 14.4s 間隔）。
  - PNG を目で確認した（`reports/03-skeleton/`）: 情報帯（矢印、距離、「残り 2.1km」「到着 12:04」、「50 km/h」）、拡大パネル（枠、拡大した経路、大きな矢印、「140m」「県道スタブ線」「道後温泉 方面」）、右上の状態表示（進↑/N↑、有料・曲・広、x4、停止中）、到着表示（「到着しました」）。日本語を含めて文字は欠けずに読める。線はすべて 2px 以上。
- **`--script`**: `F`・`H`・`S`・`P`・`2`・`Q`・`D`・`1` を与え、それぞれログに出た（`key F: fast-forward x4` / `key H: north-up` / `screenshot: .../screenshot-....png` / `key P: paused` / `resumed` / `key 2: winding=true` → `route request #2` / `key Q: quit`）。ノースアップ（自車が中央で東を向く）と一時停止の画面も確認した。
- **リルート**: `20 D` で逸脱 → `SE reroute t=36.67` → 現在地から再探索 → 到着まで走った。`1` で有料道路を切り替えると、再探索の要求が出る。
- **`--dump-se /tmp/nav03/se`**: 48kHz / mono / 16bit の WAV が 5 つ。

  | 種類 | 長さ | ピーク | 基本周波数（先頭 50ms の実測） | 最後のサンプル |
  |---|---|---|---|---|
  | prenotice | 0.580s | 0.403 | 780Hz（G5→C6 の上昇 2 音） | 0 |
  | imminent | 0.370s | 0.306 | 1160Hz（D6 の短い 3 連） | 0 |
  | pass | 0.120s | 0.229 | 860Hz（A5 の短い 1 音） | 0 |
  | reroute | 0.520s | 0.362 | 1300Hz（E6→A5 の下降。矩形波を混ぜて硬い音） | 0 |
  | arrive | 0.830s | 0.486 | 1040Hz（C6-E6-G6 のアルペジオ） | 0 |
- **`--sound-test`**: このホストにはオーディオデバイスが無いので、`sound: no audio device (No default audio device available), continuing silent` と出して正常終了した（落ちない）。実際に音が鳴ることは確認できていない。
- **KMSDRM（HDMI 未接続）**: `SDL_VIDEO_DRIVER=kmsdrm ./build-03/s660-nav --hu` は終了コード 1 で終わり、次のエラーを出す:
  ```
  ERROR SDL_Init(video) failed: kmsdrm not available
  ERROR no usable display. SDL_VIDEO_DRIVER=kmsdrm; connected DRM outputs: none (is HDMI plugged in?)
  ERROR hint: without a compositor run 'SDL_VIDEO_DRIVER=kmsdrm s660-nav --hu' with HDMI connected (user needs access to /dev/dri, e.g. the 'video' group); inside sway use SDL_VIDEO_DRIVER=wayland; with no display at all use --headless
  ```
- **実時間ループ**: `SDL_VIDEO_DRIVER=offscreen ./build-03/s660-nav --preset city --max-sim-time 3 --stats` で動いた（offscreen では vsync が効かないので 450〜590fps。平均 1.7〜2.2ms/フレーム）。
- **ASan/UBSan**: `meson setup build-03-asan -Db_sanitize=address,undefined -Db_lundef=false` でビルドし、city を到着まで走らせた（`--script` あり、`D` によるリルートあり）。2 回とも終了コード 0、ASan・UBSan・LeakSanitizer のエラーは 0 件。

## 3. 未完了の点・既知の問題

- `DummyGnss`・`RouteTracker` は簡易版（速度は 50km/h 一定で、カーブ手前の減速も制限速度も無い。逸脱は横に流れていくだけで、「次の交差点で曲がり損ねる」動きではない）。後続のタスクで作り直す前提。
- 一時停止中も、車速の表示は巡航速度のまま。
- `--script` の時刻は `SimClock::sched()`（一時停止中も進む「予定時刻」）で比べる。一時停止しなければシミュレーション時刻と同じ。一時停止すると、その時間だけ sched() が先に進む（一時停止中に `P` を送れば再開できるようにするため）。早送りの倍率はどちらにもかかる。
- 経路の描画は、区間ごとに `SDL_RenderGeometry` を呼ぶ（つなぎ目の円盤も同じ）。画面外は描かないので今は軽いが、Zero 2W に向けては、`TileMap` と同じように頂点をまとめて 1 回で描く形にするとよい。
- 画面ありで vsync が効かない環境（offscreen など）では、フレームレートに上限が無い。KMSDRM や Wayland では vsync で 60fps になるはず（未確認）。
- 音が実際に鳴ること・HDMI 音声に出ることは、デバイスが無いので確かめていない。
- プリセットの座標は仮（`src/presets.hpp`）。

## 4. マスターに判断してほしいこと

- **`MapView` と `MapRenderer` を後方互換で拡張した**（`anchor_x/anchor_y`、`anchor(w,h)`、仮想関数 `project()`）。タスク 04 の `TileMap::draw()`（`src/map/renderer.cpp`）は、いま `anchor_y = north_up ? h*0.5 : h*0.62`、`anchor_x = w*0.5` を自分で計算している。**`view.anchor(w, h)` を使うように 1 行直す**こと（そうしないと、拡大パネルを開いている間、地図の中心が右半分に寄らない。パネルの拡大図も正しい位置に描かれない）。あわせて `TileMap` で `project()` をオーバーライドし、`mapns::ViewTransform` を使って投影すると、経路のオーバーレイがタイルと完全に重なる（既定の局所平面近似でも、画面内のずれは 1px 未満のはず）。担当範囲外なので、`src/map/` は触っていない。
- `src/map/` を組み込むときは、`meson.build` に `src/map/renderer.cpp` を足し、`App::init()` の `map = std::make_unique<PlaceholderMap>();` を `TileMap` に替える（`open(data_dir + "/...")`、`set_text(&text)`。開けなければ `PlaceholderMap` に戻す）。
- cutil の `LOG_*` マクロは、無名名前空間の関数の中で使うと ASan ビルドだけでコンパイルエラーになる（関数名の `{anonymous}::` をコンパイル時に処理できない）。ログを出す関数は、無名名前空間の外に置くか、`static` にすること。後続のワーカーにも伝えるとよい。

## 5. 後続のタスクが知っておくべきこと

### ビルドと実行
```sh
cd nav
~/build/submod/submod clone          # submodules/ が無いとき
meson setup build-03 && ninja -C build-03 -j3
./build-03/s660-nav --help
./build-03/s660-nav --headless --preset city --speed 4 --record /tmp/rec --record-every 30 --max-sim-time 600 --script s.txt --stats
SDL_VIDEO_DRIVER=kmsdrm ./build-03/s660-nav --hu      # sway なし、HU に HDMI で接続
SDL_VIDEO_DRIVER=kmsdrm ./build-03/s660-nav --fullscreen  # sway なし、PC モニタ（整数倍）
SDL_VIDEO_DRIVER=wayland ./build-03/s660-nav           # sway の中でウィンドウ表示
./build-03/s660-nav --dump-se /tmp/se                  # SE を WAV に書き出す
```
- ビルドは数十秒（`-j3`）。メモリは 1 プロセスあたり数百 MB まで。画面なしの実行は、city（L 字のスタブ、3.4km）で実時間 約 3.5 秒（×4、録画あり）、ASan ビルドで約 7 秒。
- KMSDRM には `/dev/dri/card*` へのアクセス権（`video` グループ）が要る。
- ログ: `<分>:<秒>:<ミリ秒> [nav] LEVEL 関数 @ ファイル:行 メッセージ`。INFO は stdout、WARN/ERROR は stderr に出る。画面なしの検証では `2>&1 | sed 's/\x1b\[[0-9;]*m//g'` で色のエスケープを消して grep する。環境変数 `NAV_LOGLEVEL` で出す量を変えられる。
- 画面なしの終了条件: 到着の 2 秒後（シミュレーション時刻）、`--max-sim-time`（予定時刻で比べる。省略すると 60 秒）、`Q`/`Esc`。画面なしの 1 フレームは `倍率/fps` 秒（既定 ×1 で 1/30 秒）。

### メインループ（`App::step(real_dt)`、毎フレーム）
1. `dispatch_script(clock.sched())` → `handle_key(name)`（実キーも `key_name_from_sdl` から同じ `handle_key` に入る）
2. `poll_router()`: 新しい経路が届いていれば `current_route`、`gnss.set_route(shape)`、`tracker.set_route(route)` に渡す
3. `last_fix = gnss.sample(clock.now())`
4. `tracker.update(last_fix, now, events)` → イベントごとに `sound.play(...)`。`reroute` のときは `request_route(last_fix.pos)` を呼ぶ。`TrackState::arrived` で到着を記録する
5. `zoom.update(zoom_for_speed(speed), real_dt)` → `build_ui_state(track)` → `render(ui_state, track)`
6. 録画、スクリーンショット、`SDL_RenderPresent`（画面ありのときだけ）

### 差し込む場所（インターフェース）
- **`Router`**（`src/router.hpp`）: `virtual auto solve(const RouteRequest&) -> Route`。ワーカースレッドで呼ばれ、時間がかかってよい。`App::init()` の `router.start(std::make_unique<StubRouter>())` を Valhalla 版に替える。`RouterService::request()` は待たずに id を返す。`poll()` は最新の id の結果だけを返し、古い結果は捨てる。`Route` に入れるもの: `shape`（WGS84）、`maneuvers`（`type`・`dir`・`shape_index`・`length_m`（その maneuver までの区間の長さ）・`road_name`・`toward`・`is_highway`）、`length_m`、`duration_s`、`options`。先頭は `ManeuverType::start`、最後は `destination` にする（`RouteTracker` がこの前提で動く）。探索に失敗したときの通知はまだ無い（空の `Route` を返すと `tracker.active()` が false になる）。必要なら `Route` に `error` を足す。
- **`PositionSource`**（`src/position-source.hpp`）: `virtual auto sample(double sim_time) -> Fix`。`DummyGnss` は、それに加えて `set_route(shape)`、`set_fallback(LatLon)`、`deviate()` を App から呼ばれる。`Fix::heading` は度（北=0、時計回り）、`speed` は m/s。
- **`RouteTracker`**（`src/route-tracker.hpp`）: `set_route(Route)`、`update(fix, sim_time, out_events) -> TrackState`、`active()`。イベントは `GuidanceKind::{prenotice, imminent, pass, arrive, reroute}`。距離のしきい値: 一般道 300/100m、高速 1000/300m（`Maneuver::is_highway` で決める）。`TrackState::approaching` が true のあいだ、拡大パネルを開く。
- **`MapRenderer`**（`src/map-renderer.hpp`）: `draw(const Renderer&, const MapView&, w, h)`。地図を (0,0,w,h) の全体に描く。拡大パネルでは、App がクリップ矩形を設定し、`anchor` をパネルの中心にした `MapView` で同じ `draw()` を呼ぶ。そのため、**クリップの外を描いてもかまわないが、`view.anchor(w,h)` を中心の位置として必ず使うこと**。`project(view, w, h, LatLon) -> SDL_FPoint` は経路と自車マークの描画に使う。`MapView::zoom_mpp` は地上の m/px（メイン地図は 3〜14、パネルは一般道 1.5・高速 4.0）。
- **`Ui`**（`src/ui.hpp`）: `UiState` を `App::build_ui_state()` で埋める。`Ui::panel_open(s)`、`Ui::panel_rect(w,h)`（左半分。情報帯の上まで）、`Ui::panel_map_rect(w,h)`（(4,4,232,132)）、`Ui::band_h`（38）。`Ui::draw(r, text, s, w, h, draw_panel_map)` のコールバックが、パネル内の地図を描く（App が渡している）。
- **`Sound`**（`src/sound.hpp`）: `play(Se::{prenotice,imminent,pass,reroute,arrive}, sim_time)`。ログに `SE <種類> t=<秒>` を出す。デバイスが無くても安全に呼べる。
- **`TextCache`**（`src/render/text.hpp`）: `draw(FontSize, utf8, x, y_top, Align, Color)`、`measure(...)`。`frame_end()` は App が毎フレーム呼ぶので、地図のラベルも同じキャッシュを使えばよい（`TileMap::set_text(&text)`）。
- **`SimClock`**（`src/clock.hpp`）: `now()`（シミュレーション時刻。一時停止中は止まる）、`sched()`、`speed()`、`cycle_speed()`、`toggle_pause()`、`set_speed()`。
- 描画の順番（`App::render`）: 背景 → `map->draw`（メイン）→ 経路 → 自車 → `Ui::draw`（パネル: 背景 → [クリップ内: 地図 → 強調した経路 → 自車] → 枠・矢印・文字）→ 情報帯 → 右上の状態表示 → 到着表示・探索中の表示。
