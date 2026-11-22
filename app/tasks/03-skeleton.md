# タスク 03-skeleton: アプリの骨格（meson・SDL3・画面なしモード・Sound）

まず `nav/tasks/00-common.md`（共通ルール）とマスタープロンプト全体（特に §2-1・§2-6〜§2-10・§3・§5）を読むこと。既存 HUD の描画の作法・配色は `/home/mojyack/build/s660-hud/host/hud/hud.c` を参考にする（読むだけ。変更しない）。

## 目的
ナビアプリ `s660-nav` の骨格を作る。後続のタスク（地図描画・経路探索・ダミーGNSS・案内 UI）がここに部品を差し込む。

## 担当範囲
- `nav/meson.build`、`nav/meson_options.txt`（必要なら）、`nav/submodules.txt`
- `nav/src/` の下。**ただし `nav/src/map/` は別のワーカー（タスク 04）が並列で作るので触らない**（存在しなくてもビルドが通るようにする。後でマスターが組み込む）。
- `nav/submodules/`（submod で取り込む）
- ビルドディレクトリは `nav/build-03/`（ASan 用に別ディレクトリを作るなら `nav/build-03-asan/`）
- `nav/reports/03-skeleton.md`
- `nav/.gitignore` に追記してよい

## 作るもの
1. **meson プロジェクト**（C++23、swaybarpp と同じ書き方。`warning_level=3`）。依存: `sdl3`、`sdl3-ttf`、submod の `cutil`・`cutil-macros`（swaybarpp と同じく `src/util`・`src/macros` にシンボリックリンク。シンボリックリンクは git に入れてよい）。libvalhalla は後で組み込むので、今は不要（`Router` はインターフェースとスタブだけ）。
2. **起動オプション**（`--help` で一覧が出ること）:
   - `--hu`: 全画面、720×480 に引き伸ばし（`SDL_LOGICAL_PRESENTATION_STRETCH`、既存 `hud -f` と同じ）
   - 既定: ウィンドウ（または全画面）で、縦横比を保った整数倍拡大（`SDL_LOGICAL_PRESENTATION_INTEGER_SCALE`）
   - `--headless`: 画面なし。SDL のオフスクリーン（`SDL_VIDEO_DRIVER=offscreen` を内部で設定するか、ソフトウェアレンダラでテクスチャに描く）。オーディオもダミーで動くこと
   - `--record DIR --record-every N`: N フレームごとに PNG を `DIR/frame-000000.png` の連番で書く（`SDL_RenderReadPixels` + `SDL_SavePNG`、SDL3 に PNG 保存が無ければ stb_image_write を `src/` に同梱するか libpng を使う）
   - `--script FILE`: キー操作を時刻つきで与える。形式は `<シミュレーション時刻 秒> <キー名>` の行（例: `12.5 D`、`30 H`、`#` 以降はコメント）。キー名は §3 の操作キーと同じ。ここで与えた操作は、実キーと同じハンドラに流す
   - `--from lat,lon --to lat,lon`、`--preset NAME`（プリセットの表は `src/presets.hpp` などに置き、座標は仮でよい。後でマスターが入れる）
   - `--speed N`（初期の早送り倍率）、`--max-sim-time SEC`（画面なしで無限に走らないように）、`--fps N`（画面なしでのシミュレーションのフレームレート。既定 30）
   - `--font PATH`（既定は Noto Sans CJK JP のパスを fontconfig で探すか、`/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc` / `-Bold.ttc`）
   - `--data DIR`（既定 `nav/data` 相当。実行ファイルからの相対か、カレントディレクトリからの相対）
   - 画面なしモードでは、**シミュレーション時刻を実時間ではなくフレームごとに 1/fps 秒ずつ進める**（実時間より速く回せる）。`--record` と組み合わせて走行全体を最後まで回せること。終了条件: 到着イベント（後で実装）、`--max-sim-time`、`Q` キー。
   - SDL3 のビデオドライバは環境変数 `SDL_VIDEO_DRIVER`（`kmsdrm` / `wayland`）で選べること。README 用に、sway なしで KMSDRM で起動する方法を報告に書く（例: `SDL_VIDEO_DRIVER=kmsdrm ./s660-nav --hu`。現在 HDMI 未接続なので、実際の起動確認はできなくてよい。KMSDRM が「ディスプレイなし」で失敗したときのエラーメッセージが分かりやすいこと）。
3. **時計**: シミュレーション時刻（早送り ×1/×4/×16、一時停止）。DummyGnss・RouteTracker はこの時計で動く。
4. **キー操作**（§3）: `H` 向き、`1`/`2`/`3` 探索条件、`F` 早送り、`P` 一時停止、`D` 逸脱、`S` スクリーンショット（`screenshot-YYYYmmdd-HHMMSS.png` をカレントか `--record` 先に）、`Q`/`Esc` 終了。今はハンドラだけ用意し、ログに出す（後続タスクが中身を実装する）。
5. **インターフェース**（§3。ヘッダとスタブ。後続タスクが実装を差し込む）。座標はすべて WGS84 の緯度経度（double, 度）で受け渡す。投影（Web メルカトル）は地図側（`src/map/`、タスク 04）が持つ:
   - `PositionSource`（出力: 時刻・緯度経度・方位（度、北=0・時計回り）・速度 m/s・精度 m）。`DummyGnss` のスタブ（今は固定位置か、直線を走るだけでよい）。
   - `Router`（入力: 出発地・目的地・探索条件 `{use_tolls: bool, winding: bool, wide: bool}`、出力: 経路の形状（緯度経度の列）と maneuver 列（種類・方向・形状上のインデックス・距離・道路名・方面名・高速道路かどうか））。**ワーカースレッドで非同期に実行**し、結果をメインループに渡す仕組み（キューかコールバック）まで作る。スタブは直線の経路を返すだけでよい。
   - `RouteTracker`（スナップ・経路外判定・案内イベント（予告 / 直前 / 通過 / 到着 / リルート要求））。スタブでよい。
   - `MapRenderer` はタスク 04 が作るので、ここでは地図の代わりに背景を塗るだけ。
   - `Ui`: 画面構成の土台（通常時の情報帯、接近時の左半分の拡大パネルの枠）をダミーの値で描く。情報帯の内容: 次の案内の矢印と距離、残り距離、到着予定時刻、車速。12px 以上・線 2px 以上。配色は既存 HUD の濃紺系（`C_BG0 = {8,14,26}` など）。
6. **テキスト描画**: SDL3_ttf（`TTF_CreateRendererTextEngine`）。よく使う文字列をキャッシュする仕組み（毎フレーム `TTF_CreateText` しない）があるとよい。サイズ違いのフォントを数種類。
7. **Sound**（§2-9。このタスクで完成させる）:
   - 起動時に PCM を合成する（サイン波＋減衰エンベロープのチャイム等）。種類: 予告（prenotice）/ 直前（imminent）/ 通過（pass）/ リルート（reroute）/ 到着（arrive）で音色を変える。
   - SDL3 audio（`SDL_OpenAudioDeviceStream` で既定デバイス）。デバイスが無い・開けないときはログに出して無音で続行（落ちない）。画面なしモードでは開かなくてよい（ログだけ）。
   - 鳴らすたびに `SE <種類> t=<シミュレーション時刻>` をログに出す（画面なしの検証で使う）。
   - `--sound-test` で全種類を順に鳴らすか、WAV に書き出せるとよい（`--dump-se DIR`）。
8. **フレーム時間の計測**: 1 秒ごとに平均・最大フレーム時間と fps をログに出す（`--stats` で有効、または常に）。
9. **ログ**: stderr に `[時刻] レベル メッセージ` 程度。cutil の logger が合えば使う。

## 検証
- `meson setup build-03 && ninja -C build-03` が警告少なく通る。
- `./build-03/s660-nav --headless --record /tmp/...（scratch でよい） --record-every 30 --max-sim-time 10` が動き、PNG が出る。PNG を Read ツールで開いて、情報帯・拡大パネルの枠・文字（日本語を含む）が描けていることを目で確認する。
- `--script` で `F`・`P`・`H`・`S` を与えて、ログに反映されること。
- `--dump-se` で各 SE の WAV を書き出し、波形が正しいこと（長さ・振幅）。
- ASan/UBSan ビルド（`-Db_sanitize=address,undefined`）で上の headless 実行がエラーなく終わる。

## 完了条件
上の検証が通り、報告 `nav/reports/03-skeleton.md` を書いた。報告には、後続タスクが部品を差し込むための API（クラス名・ファイル・呼ばれるタイミング）を詳しく書く。
