# sidecar — ホンダ車のセンターディスプレイ用カーナビ（β1）

HONDA S660 の HU（センターディスプレイ）に HDMI で映すためのカーナビ。β1 は Raspberry Pi 5 上で、
**四国の OSM データ・オフライン・ダミー GNSS** で一通り動くところまで。

## β1 でできること
- 四国の OSM から作った自前の地図タイル（`.nmap`）を、480×272 の論理キャンバスに描画する（自前の GLES2 描画層。KMS に直接 / Wayland のウィンドウ / 画面なし）
- Valhalla（フォーク、ライブラリとして組み込み）で経路探索。探索条件 3 種類（有料道路 / ワインディング優先 / 広い道優先）を独立にオン・オフ
- ダミー GNSS が経路に沿って走り（制限速度、カーブ・右左折の手前で減速）、地図が追従する。速度に応じて縮尺が滑らかに変わる
- ヘディングアップ / ノースアップ（文字は常に正立）
- 情報帯（次の案内の矢印・距離、残り距離、到着予定、車速）と、案内地点への接近時に左半分に開く拡大パネル（拡大図、大きな矢印、カウントダウン、交差点名・路線番号・道路名・方面）
- SE（予告 / 直前 / 通過 / リルート / 到着。合成音）
- 経路外の検出（30 m × 3 秒）と自動リルート、到着の検出
- 画面なしの検証モード（`--display none`、`--record`、`--script`、`--stats`）

β1 に**含まない**もの: Web UI・共有 URL・実 GNSS（UART）・HUD 画面との統合・Zero 2W での確認・日本全域（パイプラインは対応済み、未実行）。

## ディレクトリ構成
```
sidecar/
  README.md            このファイル
  meson.build          アプリ（sidecar）。C++23、既定 buildtype=debugoptimized
  submodules.txt       submod で取り込む依存（cutil, cutil-macros, towl）
  src/                 アプリのソース
    main.cpp, args.hpp       入口・起動オプション
    key-gesture.hpp          キー操作の K1 / K2 / K3 のタップ / 長押し / 中央 + 右の同時押しの判定
    app.*                    出力・メインループ・シミュレーション時刻、共通キー（F P S Q）・画面キー（F1〜F4）、スクリプト、録画、統計
    core/                    HUD・音楽と共有する部品
      display/                 出力: KMS（GBM + EGL、ページフリップ）、Wayland（xdg-shell、frame コールバック）、画面なし（EGL surfaceless）
      render/                  GLES2 の描画（太線・三角形・GeomBatch）、TextCache（FreeType + グリフアトラス）
      sound.*                  音声の出力: 専用スレッドで音楽と SE を混ぜて ALSA へ（SE の間は音楽を下げる）
      spectrum.*               聞こえている音楽のスペクトラム（HUD と音楽画面の背景、docs/music-hu.md）
      colors.hpp, log.hpp
    hud/                     HUD（車両情報画面、docs/hud.md）: hud-screen.*（Select OFF / ON の 2 画面と動き）、gear-estimator.hpp（回転数と車速からギアを推定）
    vehicle/                 車両データ: ftavn-feed.*（ftavnd のソケットから RCN を受ける）、session-log.*（JSONL ログの再生）。
                             RCN の解読とソケットのクライアントは ../ftavn/src/ のものを直接ビルドに入れる（docs/ftavn-daemon.md）
    music/                   音楽: library.*（ogg のタグ・リプレイゲイン・ジャケットの読み込み）、player.hpp（再生範囲・シャッフル・リピート）、stream.*（デコード・リサンプル・ギャップレス）、music-screen.*（HU の音楽画面、docs/music-hu.md）
    nav/                     ナビ固有
      nav-screen.*             ナビ画面: 経路探索（Valhalla を専用スレッドで）、走行・案内・SE、地図と拡大パネルの描画、キー H 1 2 3 D
      nav-ui.*                 情報帯、拡大パネル、矢印アイコン、路線番号の盾、通知
      map/                     地図タイル（format.hpp, FORMAT.md, tile-reader.hpp, renderer.*, projection.hpp）
      valhalla-router.*        Router の Valhalla 実装（libvalhalla を静的リンク）。実行ファイルとは別の libsidecar-valhalla.so に入れ、
                               最初のフレームの後に読み込む（ModuleRouter、router.hpp: 起動時に依存ライブラリ約 90 個を読まないため）
      router.*                 Router インターフェース、StubRouter（探索は App::router_task が coop::Thread で回す）
      dummy-gnss.*             PositionSource のダミー実装、D キーの迂回路の計画
      route-tracker.*          スナップ、残り距離、経路外判定、案内イベント
      map-matcher.*            オンライン map matching の結果の型と MatchWorker（専用スレッド）。本体は valhalla-matcher.cpp（libsidecar-valhalla.so）
      clock.hpp, geo.hpp, map-renderer.hpp, nav-types.hpp, position-source.hpp
    util/, macros/, towl/    submod（cutil, towl）へのリンク
  tools/
    maptile/             OSM → .nmap の変換ツール（libosmium + GDAL、独立した meson プロジェクト）
    mapview/             .nmap を 1 枚の PNG に描く確認ツール（--bench で描画時間）
    routecmp/            同じ 2 点を探索条件ごとに比べる表を出すツール
    mmtest/              オンライン map matching（src/nav/valhalla-matcher.cpp）に軌跡を流す確認ツール
    poseval/             走行の GNSS + RCN の記録で測位（PoseEkf・直線）を比べるツール
    verify/              β1 の総合検証で使ったスクリプト（run.sh, check-log.py）
  valhalla/            Valhalla のフォーク: upstream-commit、patches/、build.sh、build-tiles.sh、
                       valhalla.json.in、default-speeds-japan.json、test/
  scripts/             データ生成（README.md に手順）: build-osmium.sh, extract-region.sh,
                       build-maptiles.sh, find-pois.sh, regions/
  data/                生成物（git に入れない）: src/japan-latest.osm.pbf, japan.osm.pbf,
                       valhalla/, map/japan.nmap, water/
  third_party/         osmium-tool、valhalla のソースとビルド、prefix/（git に入れない）
```

## ビルド

### 1. 依存パッケージ（Arch Linux ARM）
```sh
doas pacman -S --needed meson ninja cmake boost protobuf lz4 curl sqlite libspatialite geos luajit \
    gdal rapidjson libosmium protozero alsa-lib libvorbis libsoxr libjpeg-turbo libpng freetype2 mesa libdrm wayland wayland-protocols noto-fonts-cjk ffmpeg python time clang
```
`osmium-tool` は pacman に無いので `scripts/build-osmium.sh` でソースからビルドする（データ生成にだけ使う）。

### 2. submod（cutil など）
```sh
cd nav
~/build/submod/submod clone        # submodules.txt -> submodules/（src/util, src/macros, src/towl はそこへのリンク）
```

### 3. Valhalla（フォーク）
```sh
./valhalla/build.sh                # 約 32 分（-j2）、コンパイラ 1 プロセス最大 1.5GB
```
- upstream の commit を `valhalla/upstream-commit` に固定し、`valhalla/patches/*.patch`（4 本）を当てて `third_party/valhalla` でビルド、`third_party/prefix` にインストールする（静的ライブラリ `libvalhalla.a`、`valhalla_build_tiles` など）。
  - 0001: spatialite の CLI が無くても cmake を通す / 0002: AutoCost に `winding_factor`・`wide_factor` を追加 / 0003: .pc に libgeotiff / 0004: maxspeed タグの速度を既定速度表で上書きしない
- 何度実行しても同じ結果（適用済みのパッチ・ビルド済みならスキップ）。`JOBS`・`BUILD_TYPE` を環境変数で変えられる。メモリ不足に注意（`-j3` まで）。
- `-fPIC` でビルドする（アプリは ValhallaRouter を共有モジュール `libsidecar-valhalla.so` として最初のフレームの後に読み込む）。Zero 2W ではビルドできないので、x86 のホストで `CROSS=1 JOBS=14 ./valhalla/build.sh`（`valhalla/cross-toolchain.cmake`、sysroot の protoc は qemu-user で動かす）。

### 3b. 最小 Mesa（任意、起動を速くする）
```sh
scripts/build-mesa.sh              # ホストで約 1 分。Pi の /usr/local/lib に入れる
```
- vc4（Zero 2W）+ v3d（Pi 5）だけ、LLVM なしの Mesa。システムの Mesa は libLLVM（171 MB）を読み込むため、コールドブートでの最初のフレームが 3.6 s → 1.6 s になる。
- `/usr/local/lib` は ld.so.conf に無いので、使うのは RUNPATH に入れた sidecar だけ。同じディスクで起動する Pi 5 のデスクトップなどはシステムの Mesa のまま。入れていなければ sidecar もシステムの Mesa を使う。

### 4. アプリ
```sh
meson setup build && ninja -C build -j3       # 約 1 分。実行ファイル build/sidecar（約 22MB）
# ASan / UBSan
meson setup build-asan -Db_sanitize=address,undefined -Db_lundef=false && ninja -C build-asan -j2
```
**Zero 2W 向け（クロスビルド）**: Zero 2W（RAM 413 MB）の上ではメモリが足りず、コンパイラが OOM で落ちる。x86 のホストで、NFS でマウントした Pi の rootfs（`/tmp/mnt/sd`）を sysroot にしてビルドする（clang + lld、`cross/pi.ini`）:
```sh
meson setup build-cross --cross-file cross/pi.ini && ninja -C build-cross   # Pi で ./build-cross/sidecar
```
libvalhalla は `third_party/prefix` から自動で見つける。既定の buildtype は `debugoptimized`（debug の -O0 は地図描画が 20 ms かかり、性能を表さない）。

確認用ツール:
```sh
meson setup tools/routecmp/build tools/routecmp && ninja -C tools/routecmp/build
meson setup tools/mapview/build tools/mapview && ninja -C tools/mapview/build
meson setup tools/mmtest/build tools/mmtest && ninja -C tools/mmtest/build
meson setup tools/poseval/build tools/poseval && ninja -C tools/poseval/build
# x86 ホストでは x86 の libvalhalla を指す: -Dvalhalla_prefix=$HOME/build/s660-work/mapdata/prefix
```
map matching の確認（`tools/mmtest/main.cpp` の先頭に詳細）:
```sh
# drive-121905-1 の推測航法（20〜44 m ずれる）: Valhalla の trace_attributes がジグザグした区間が 1 本の道に乗るか
tools/mmtest/build/mmtest data/valhalla/valhalla.json ../var/drives/drive-1125-1219/route-recon/req.json 30 --expect 445 640 平田北条線
# 経路を GNSS 誤差 10 m（DummyGnss と同じ、30 s でゆっくり動くずれ）で走り、経路から外れたマッチを数える（6 通りの乱数）
tools/mmtest/build/mmtest data/valhalla/valhalla.json --sim 33.835633,132.761567 33.852064,132.786433 10 6
# 経路なしの取締り地点の警告（道なり / 直線距離）を、経路の上の地点と比べる（docs/enforcement.md）
tools/mmtest/build/mmtest data/valhalla/valhalla.json --enf ../var/orbis.tsv 33.835633,132.761567 33.567207,133.543489 10
```
測位の確認（`tools/poseval/main.cpp` の先頭に詳細。fix 間の予測、10 / 30 / 60 s の欠測の模擬。KEY=VALUE で PoseEkf の調整値を変える）:
```sh
tools/poseval/build/poseval ../var/gnss-replay/gnss-1127.log /data/log/drives/drive-085947-2.jsonl
```

### 5. コードの書き方
- swaybarpp と同じ書き方。`class` ではなく `struct`（アクセス指定子なし）、メンバを返す・代入するだけの getter/setter は作らない。ファイル名はハイフン区切り。
- コミット前に `.clang-format` で整形する（vendor・submodule は除く）:
```sh
git ls-files '*.cpp' '*.hpp' '*.cc' | grep -v '^tools/maptile/vendor/' | xargs clang-format -i
```

## データの生成
詳細は `scripts/README.md`。四国の場合の所要時間（Pi 5）:

| 段階 | コマンド | 時間 | 最大メモリ | 出力 |
|---|---|---|---|---|
| 1. ダウンロード | `curl -C - -L -o data/src/japan-latest.osm.pbf https://download.geofabrik.de/asia/japan/japan-latest.osm.pbf` | 回線次第 | — | 2.6 GB |
| 2. 切り出し | `sh scripts/build-osmium.sh && sh scripts/extract-region.sh data/src/japan-latest.osm.pbf shikoku` | 2 分 40 秒 | 4.0 GB | `data/shikoku.osm.pbf` 95 MB |
| 3. 経路探索タイル | `CONCURRENCY=2 sh valhalla/build-tiles.sh data/shikoku.osm.pbf data/valhalla` | 1 分 38 秒 | 673 MB | `data/valhalla/tiles.tar` 152 MiB（+ 同じ内容の `tiles/`） |
| 4. 地図タイル | `sh scripts/build-maptiles.sh` | 20 秒（初回は海のポリゴン約 900MB のダウンロード） | 414 MiB | `data/map/shikoku.nmap` 73 MiB |

アプリは `--data DIR`（既定 `data`。無ければ実行ファイルの `../data`）から `valhalla/valhalla.json`（+ `tiles.tar`）と `music-cache.json`（音楽ライブラリのキャッシュ、自動で作る）と `map/japan.nmap`（無ければ `map/*.nmap` の最初の 1 つ。環境変数 `NAV_MAP` で差し替え）を読む。どちらも無ければ、スタブの経路・格子の地図で動く。

### 日本全域（2026-11-24、x86_64 / 32 GB）
- 入力: Geofabrik の `japan-latest.osm.pbf`（切り出しなし）。手順と数字は `scripts/README.md` の「日本全域」。
- Valhalla タイル: 13 分 32 秒、最大 20.6 GB、`tiles.tar` 3.4 GiB。地図タイル: 3 分 7 秒、最大 6.5 GB、`japan.nmap` 1.85 GiB。
- **リポジトリのディスク（USB の SD アダプタ）はランダムリードが不安定**で、ここで生成すると PBF の読み込みが壊れる。生成は SSD 上の作業ディレクトリで行い、結果だけを `cp` で戻す。

## 実行

### 画面の出し方
内部では常に 480×272 の論理キャンバスに描く。出力に合わせて拡大する:

| 接続先 | 起動 | 表示 |
|---|---|---|
| KMS（DRM に直接。S660 の HU: HDMI、720×480、HU 側を「ワイド」設定） | `--display kms` | 出力全体に引き伸ばす（HU なら 720×480。HU がパネル 480×272 に縮小する）。PC モニタは下の注を参照 |
| Wayland のウィンドウ（sway など） | `--display wayland` | 960×544 のウィンドウ、サイズ変更可、縦横比を保ってウィンドウに合わせる |
| 画面なし | `--display none` | EGL surfaceless + FBO、音なし。固定ステップのシミュレーション（下記「画面なしの検証モード」） |

`--display` を省くと、`WAYLAND_DISPLAY` があれば `wayland`、無ければ `kms`。
どの出力でも描画ループはブロックしない: `swap()` はすぐ戻り、そのフレームが画面に出たこと（KMS のページフリップ完了 / Wayland の frame コールバック）を coop のイベントで待つ。

**sway なし（KMS）で起動する**:
```sh
cat /sys/class/drm/card*-HDMI-A-*/status        # connected になっている出力があるか（HU は HDMI-A-2 で確認済み）
./build/sidecar --display kms   # HU・PC モニタ（sway の外なら --display は省いてよい）
```
- HU の 720×480 より大きいモード（PC モニタ）では、HU のパネルと同じ 480×272 に描き、表示コントローラ（VC4 の HVS）がプライマリプレーンを整数倍（1280×720 なら 2 倍の 960×544）に拡大して中央に出す（GPU を使わない）。
  HU は 720×480 の信号を 480×272 のパネルに縮小して表示する（docs/protocol-spec.md）ので、モニタにもパネルと同じ画素が出る。非整数倍だとパネルの 1 画素が 1, 2, 1, 2 px と不揃いになり、1 画素ずつ動くもの（地図のラベル）が震えて見えた。
  モードの大きさで描くと Zero 2W では 1280×720 でも 30 fps に落ちた（GPU の描画）。描画の負荷は HU（720×480）より軽いので、性能は `NAV_DRM_MODE=720x480` か HU で測る。プレーンの拡大ができないときはモードの大きさで描く（WARN）
- `/dev/dri/card*`（`video` グループ）と、キーボードを読むなら `/dev/input/event*`（`input` グループ）へのアクセス権が要る。
- 他のプロセス（sway、`proto/hud/hud` など）が DRM master を持っていると開けない。先に止める。
- 接続された出力に今設定されているモード（HU なら 720×480@60）をそのまま使う。無ければその出力の推奨モード。カードは `NAV_DRM_CARD=/dev/dri/cardN` で指定できる（既定: 出力がつながっている最初のカード）。
- キーボードは evdev から読む（`Q` / `Esc` で終了。SIGINT / SIGTERM でも終了する）。
- 開けないときは、試した出力・接続されている DRM 出力・対処を ERROR で出して終了する（例: `connected DRM outputs: none (is HDMI plugged in?)`）。

**KMS を sway の動いているホストで試す（vkms）**: vkms を普通に読み込むと sway がその出力を拾って DRM master を取る。別の seat に割り当てると sway（wlroots）は無視する:
```sh
echo 'SUBSYSTEM=="drm", KERNEL=="card*", DEVPATH=="/devices/faux/s660-vkms/*", ENV{ID_SEAT}="seat-s660test"' | doas tee /etc/udev/rules.d/99-s660-vkms-test.rules
doas udevadm control --reload
doas sh -c 'V=/sys/kernel/config/vkms/s660-vkms; mkdir $V $V/planes/plane0 $V/crtcs/crtc0 $V/encoders/encoder0 $V/connectors/connector0
  echo 1 > $V/planes/plane0/type
  ln -s $V/crtcs/crtc0 $V/planes/plane0/possible_crtcs/; ln -s $V/crtcs/crtc0 $V/encoders/encoder0/possible_crtcs/
  ln -s $V/encoders/encoder0 $V/connectors/connector0/possible_encoders/; echo 1 > $V/enabled'
NAV_DRM_CARD=/dev/dri/card2 ./build/sidecar --script scripts/demo/city.txt --display kms --stats   # カード番号は ls /dev/dri で確認
```
vkms には GPU が無いので描画は llvmpipe（CPU）になり、地図の密な所では 60 fps を割る。ページフリップによる進み方の確認用。

**sway の中で起動する**: `./build/sidecar --script scripts/demo/city.txt`（全画面なら sway の `fullscreen` コマンド）。ウィンドウが見えていない（別のワークスペースにある）間は frame コールバックが来ないので、走行も止まる。

**オーディオ（HDMI 音声）**: 音楽と SE を 1 本のステレオ 44.1 kHz のストリームにして ALSA のデバイス（`NAV_ALSA_DEVICE`。無いと鳴らさない。ALSA の `default` と `~/.asoundrc` は使わない）に出す。専用の音声スレッドが書く（ブロックする書き込み。バッファ約 100 ms）。何も鳴らないときも無音を流し続ける。HU は HDMI 音声を鳴らすことを確認済み。
- 起動時のログ `sound: audio device opened (48000 Hz)` / `sound: no audio device (...), continuing silent` で状態が分かる。デバイスが無くても落ちない。
- HDMI をつないだら `cat /proc/asound/cards` に `vc4hdmi` が出るか確認する。
- 車載モードは `/etc/s660/app`（`os/etc/app`）がボードで選ぶ（Zero 2W は `vc4hdmi`、Pi 5 は HDMI0 の `vc4hdmi0`）。通常モードで手で動かすときも指定する: `NAV_ALSA_DEVICE='plug:"hdmi:CARD=vc4hdmi,DEV=0"'`（`aplay -L` に出る名前）。

### キー操作（`--script` でも同じ名前を使う）
| キー | 動作 |
|---|---|
| `H` | ヘディングアップ / ノースアップの切り替え（既定はヘディングアップ） |
| `T` | 有料道路の使用 / 不使用（切り替えると現在地から再探索） |
| `W` | ワインディング優先 オン / オフ（同上） |
| `I` | 広い道優先 オン / オフ（同上） |
| `1`〜`7` | キー操作の割り当て表（`docs/keyboard-control.md`）: `1`〜`2` 左、`3`〜`4` 中央、`5`〜`6` 右の、それぞれタップ / 長押し。`7` 中央 + 右の同時押し |
| `Z` `X` `C` | キー操作の K1 / K2 / K3（左 / 中央 / 右）の既定。スマホから別のキーにできる。押す・離すからタップ / 長押し / 同時押しを判定して上と同じ操作をする（`key-gesture.hpp`。`--script` では `code N`） |
| `F` | 早送り ×1 → ×4 → ×16 |
| `P` | 一時停止 / 再開 |
| `D` | 経路外へ逸脱（次の右左折を曲がり損ねて直進する。リルートの確認用） |
| `Q` / `Esc` | 終了 |
| `F1` / `F2` / `F3` / `F4` | HU の画面: 自動（経路があればナビ、無ければ HUD）/ HUD / ナビ / 音楽（スマホの画面ボタンと同じ） |
| `N` / `B` / `K` | 音楽: 次の曲 / 前の曲 / 再生・一時停止 |
| `G` / `U` / `R` | 音楽: 再生範囲 / シャッフル / リピートを切り替える |
| `V` | HUD: Select スイッチを反転する（車が無くてもスポーツ画面を確認できる） |
| `O` | HUD: オープニングをもう一度流す |

右上の状態表示: `進行↑`/`N↑`（向き）、`有料`・`曲`・`広`（オンの条件が明るい）、`×4`/`×16`、`停止中`。

### 起動オプション
| オプション | 意味 |
|---|---|
| `--display MODE` | 表示モード（上記）: `wayland` / `kms` / `none`（既定: `WAYLAND_DISPLAY` があれば `wayland`、無ければ `kms`） |
| `--speed N` | 最初の早送り（1 / 4 / 16） |
| `--max-sim-time SEC` | シミュレーション時刻 SEC 秒で終了（省略時は画面ありなら無制限、画面なしは 60 秒。長いルートは 9000 程度に） |
| `--fps N` | 画面なしのシミュレーションのフレームレート（既定 30） |
| `--record DIR` / `--record-every N` | N フレームごとに `DIR/frame-NNNNNN.png`（既定 30。最後のフレームは必ず保存） |
| `--script FILE` | 時刻つきのキー操作と API 呼び出し（下記）。出発地・目的地・探索条件もこれで与える（`scripts/demo/*.txt`） |
| `--stats` | 1 秒ごとのフレーム時間の統計と、33 ms を超えたフレームの内訳 |
| `--font PATH` / `--data DIR` | フォント（太字にも使う。既定 Noto Sans CJK JP Regular / Bold）、データディレクトリ |
| `--gnss DEV` / `--gnss-baud N` / `--gnss-log FILE` | ダミー GNSS の代わりにシリアルの GNSS 受信機（NMEA の RMC / GGA）から現在地を取る（既定 9600 baud）。fix が無い間は最後の位置（初めは `POST /debug/position` の位置）に止まる。1 Hz の fix の間は速度と進行方向で進める。`--gnss-log` は受信した行を受信時刻つきで追記する。デバイスが無い・外れたときは 1 秒ごとに開き直す。通常モードではユーザーが `uucp` グループに入っている必要がある。車載モードでは `/data/sidecar/env` の `NAV_GNSS` / `NAV_GNSS_BAUD`（`os/etc/app`） |
| `--enforcement PATH` | 取締り地点の TSV（`scripts/README.md` [5] で作る。git の外に置く）。地図のアイコンと接近の警告（`docs/enforcement.md`）。無ければ機能ごと無効 |
| `--vehicle-log FILE` | HUD の車両データ: ftavnd（または proto/session.py）の JSONL ログを、シミュレーション時刻に合わせて再生する（早送り・一時停止・画面なしでも使える） |
| `--vehicle-socket [PATH]` | HUD の車両データ: ftavnd（`docs/ftavn-daemon.md`）から実時間で受ける（PATH を省くと `/run/ftavn.sock`）。RCN を 100 ms で購読する。ftavnd がいない・再起動したときは 1 秒ごとにつなぎ直す |
| `--http-port N` / `--www DIR` | スマホの Web UI と API のポート（既定 8660、0 でサーバを立てない。`--script` からの API は使える）/ Web UI のファイル（既定 `<repo>/ui/phone`）。`docs/phone-ui.md`「実装」 |

環境変数: `NAV_DRM_CARD`（KMS のカード）、`NAV_DRM_MODE`（KMS のモードを `WxH` で指定。PC モニタで HU の 720x480 を試す）、`NAV_MAP`（地図ファイル）、`NAV_LOGLEVEL`、`NAV_VALHALLA_LOG=1`（Valhalla のログを stderr へ）、`NAV_FPS_CAP=<n>`（画面なしを n fps に抑えて実時間の性能を測る）、`NAV_GNSS_NOISE=<m>`（ダミー GNSS に誤差を足す。σ m のずれが 30 s の時定数でゆっくり動く。map matching の確認用）、`NAV_MATCH=0`（map matching を止める）。

### デモルート（`scripts/demo/*.txt`）
`--script` で読ませる。出発地（`POST /debug/position`）・探索条件（`PUT /settings`）・目的地（`POST /dest`）を 0 秒目に送る。座標はすべて四国の PBF の OSM 地物から取った（`scripts/find-pois.sh`、オンラインのジオコーダは使っていない）。

| 名前 | 出発 → 到着 | 既定の条件 | 見どころ |
|---|---|---|---|
| `city` | 伊予鉄 松山市駅（node 3598694803）→ 道後温泉本館（way 235751036） | なし | 3.9 km、右左折 9 回。`3`（広い道）で国道 11 号経由に変わる |
| `toll` | 松山市駅 → JR 高知駅（node 11576325257） | 有料可 | 有料可で松山道・高知道（154 km、2:02）、`1` で有料回避 → 国道 33 号（120 km、2:20） |
| `winding` | JR 伊予西条駅（node 8599386263）→ 道の駅 天空の郷さんさん（area 1251062182） | ワインディング オン | 山越え（72 km、曲がり具合 609 deg/km）。`2` で切ると松山道経由 |
| `wide` | 伊予鉄 三津駅（node 3634554436）→ 余戸駅（node 3637536523） | 広い道 オン | 国道 196 号・56 号の多車線道路（10.5 km）。`3` で切ると県道（8.6 km） |

## 画面なしの検証モード
```sh
./build/sidecar --display none --script scripts/demo/city.txt --speed 16 --max-sim-time 9000             # 到着の 2 秒後に終了
./build/sidecar --display none --script scripts/demo/toll.txt --speed 4 --record /tmp/rec --record-every 75
NAV_FPS_CAP=30 ./build/sidecar --display none --script scripts/demo/city.txt --max-sim-time 9000 --stats # 実時間（×1）の性能
```
- 画面なしの 1 フレームは `早送り倍率 / fps` 秒のシミュレーション時刻。探索中はシミュレーション時刻を止める（最大 30 秒）ので、同じ入力なら通常ビルドでも ASan でも同じ時刻に同じイベントが出る。ETA の時計は 12:00 起点に固定。
- `--script` の形式: 1 行に `<シミュレーション秒> <キー>` か `<シミュレーション秒> <METHOD> <path> [JSON]`、`#` 以降はコメント。キーは上の表のもの。METHOD（`GET` / `POST` / `PUT` / `DELETE`）の行はスマホの API（`docs/phone-ui.md`）をその時刻に呼ぶ（HTTP は通さないので、画面なしの早送りでも同じ時刻に効く）。同じ時刻の行はファイルの順。
  ```
  # city: 出発地と目的地、30 秒で逸脱 → リルート、120 秒からノースアップ
  0 POST /debug/position {"lat":33.835633,"lon":132.761567}
  0 POST /dest {"lat":33.852064,"lon":132.786433,"name":"道後温泉本館"}
  30 D
  120 H
  ```
  `POST /debug/position {lat, lon}` はダミー GNSS の車をそこに置く（停止状態、案内中の経路は取り消す）。実 GNSS が入るまでの検証用。
- ログ（INFO は stdout、WARN/ERROR は stderr。色を消すには `sed 's/\x1b\[[0-9;]*m//g'`）:
  `route ready: …`、`GUIDE <prenotice|imminent|pass> maneuver=#N type=… dist=…m t=…`、`ENF <first|over> kind=… limit=… dist=…m speed=… mode=<route|road|free> t=…`、`SE <種類> t=…`、`PANEL open/close maneuver=#N`、`DEVIATE …`、`REROUTE reason=offroute|options …`、`ARRIVE t=…`、`stats: <fps>, avg …, max …; map draw …; busy avg …`、`SLOW frame …`。
- `python3 -I tools/verify/check-log.py LOG` で SE と案内イベントの対応・しきい値からの遅れ・拡大パネルの開閉を確かめられる。`python3 -I tools/verify/guide-table.py LOG` は maneuver ごとの表を出す。
- PNG を 2×2 に並べる: `ffmpeg -i a.png -i b.png -i c.png -i d.png -filter_complex "[0][1][2][3]xstack=inputs=4:layout=0_0|w0_0|0_h0|w0_h0" out.png`

## 既知の問題
- **実機（HU・PC モニタ）での表示・vsync・HDMI 音声は未確認**（このホストは HDMI 未接続で検証した）。
- 実時間（×1、画面なしで 30fps に制限）で平均 30 fps を保つが、ランプや高速の入口で縮尺が変わる途中に、GPU 待ちで 40〜94 ms のフレームがまれに出る（toll の 1300 秒で 26 フレーム）。
- 交差点名は、Valhalla に無い一般道では地図の信号機の名前（40 m 以内）から引いているので、近くの別の交差点の名前を拾うことがある。方面看板は OSM にほぼ無い。
- 拡大パネルは案内地点を 20 m 過ぎるまで「0m」で開いている。
- 「ワインディング + 広い道」を両方オンにすると長距離では高速に戻る（`DECISIONS.md` #16）。
- 地図データの範囲外は陸の色で塗られる（四国全体を表示したときに端が見える。`DECISIONS.md` #13）。
- 到着の判定は目的地の約 25 m 手前なので、到着表示の時点ではまだ減速中の車速（20〜30 km/h）が出ている。
- 実 GNSS・Web UI などは β2 以降（`docs/nav.md`）。
