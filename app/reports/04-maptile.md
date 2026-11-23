# 04-maptile 報告

## 1. やったこと

前回までの試行（コミット `bdae936`・`b513df3`）で、変換ツール・描画・アプリへの組み込みの大部分ができていた。今回は、壊れていないかを確かめ、足りないもの（`FORMAT.md`・確認用 PNG の作り直し・組み込みの検証・報告）を仕上げた。
- ソースに NUL バイトは無かった。`tools/maptile`・`tools/mapview`・`build-04` は、今のソースでビルドが通る。
- `data/map/shikoku.nmap` は 02:46 の生成。新しい PBF（01:13）より新しく、maptile のバイナリより新しいことも確かめた（`build-maptiles.sh` が "up to date" と判定）。

### ファイル
| ファイル | 役割 |
|---|---|
| `src/map/format.hpp` | `.nmap` 形式の定義（固定長・リトルエンディアン・オフセット参照）。変換ツールとアプリの両方で使う |
| `src/map/FORMAT.md` | 形式の仕様書（**今回新しく書いた**） |
| `src/map/projection.hpp` | 球面 Web メルカトル（R=6378137）。`to_merc`/`to_latlon`/`merc_scale`、`ViewTransform`（中心・地上 m/px・回転・アンカー → スクリーン。`project`/`unproject`）、`visible_rect`。SDL に依存しない |
| `src/map/tile-reader.hpp` | `nmap::TileReader`: mmap、ヘッダ・インデックスの検査（壊れた・途中で切れたファイルを拒否）、`pick_level(mpp)`、`tile(level,col,row)`、`str(ref)` |
| `src/map/renderer.hpp/.cpp` | `TileMap : MapRenderer`。水域の三角形、太線の三角形分割（丸い結合部・端、casing）、橋・トンネル、正立ラベルと衝突判定、道路番号の盾。`SDL_RenderGeometry` のみ |
| `tools/maptile/` | 変換ツール（独立した meson プロジェクト。libosmium + GDAL + earcut を同梱 `vendor/mapbox/earcut.hpp`）。`collector.hpp`（OSM の読み込み・タグの選別）、`tiler.hpp`（レベルごとの簡略化・タイル分割・量子化）、`geometry.hpp`（DP・クリップ）、`water.hpp`（海のポリゴンの読み込み） |
| `tools/mapview/` | 確認用: 中心・縮尺・回転を指定して 480×272 の PNG を書き出す。`--bench N` で描画時間を測る |
| `scripts/build-maptiles.sh` | maptile のビルド → 海のポリゴンのダウンロード・切り出し → `.nmap` の生成までを 1 本で行う |
| `data/water/` | `dl/water-polygons-split-4326/`（osmdata.openstreetmap.de）、`shikoku-water.shp`（PBF の bbox で切り出したもの） |
| `data/map/shikoku.nmap` | 生成物（76 MB） |
| `meson.build`、`src/app.cpp`・`app.hpp` | 組み込み: `src/map/renderer.cpp` をビルドに追加。`App::open_map()` で地図を開き、開けなければ `PlaceholderMap` に戻す。`--stats` に地図の描画時間を追加 |
| `reports/04-maptile/` | 確認用 PNG と `bench.txt` |

## 2. 検証結果

### 地図の生成（`sh scripts/build-maptiles.sh`、四国、`logs/maptile-shikoku.log`）
- 所要時間 **18.9 秒**（壁時計）、ピークメモリ **417 MiB**、出力 **76.4 MB**。
- 内訳: OSM の読み込み 5.1 秒（線 355,757 本、面 13,452、ラベル 7,797、点 469 万）、隣どうしの way をつなげて 232,636 本に、海のポリゴン 39 個。

| レベル | 地上 m/px | グリッド | タイル数 | 線 | サイズ |
|---|---|---|---|---|---|
| 0 | 0–4 | 318×269 | 72,696 | 360,453 | 44.7 MiB |
| 1 | 4–10 | 80×68 | 4,927 | 241,767 | 22.1 MiB |
| 2 | 10–30 | 21×17 | 331 | 16,338 | 4.2 MiB |
| 3 | 30–120 | 6×5 | 30 | 9,177 | 1.4 MiB |
| 4 | ≥120 | 2×2 | 4 | 439 | 0.2 MiB |

### mapview の PNG（`reports/04-maptile/*.png`、Read ツールで目視した）
`tools/mapview/build/mapview --map data/map/shikoku.nmap --center LAT,LON --mpp M [--heading DEG] --bench 50 --out X.png`

| ファイル | 内容 | 所見 |
|---|---|---|
| `matsuyama-3mpp.png` | 松山市駅付近、3 m/px、北が上 | 町名・道路名・国道の盾が読める。ラベルの重なりなし |
| `matsuyama-3mpp-rot30.png` | 同じ場所を 30° 回転 | 地図だけが回り、文字は正立 |
| `matsuyama-9mpp-rot30.png` | 9 m/px、30° 回転 | 細い道が密集しても読める |
| `expressway-25mpp.png` / `expressway-40mpp.png` | 松山道（東温付近）・高知道付近の広域 | 高速（橙）・国道・E11 の盾が目立つ |
| `shikoku-650mpp.png` | 四国全体（最大ズームアウト） | 瀬戸内海・太平洋が海の色、陸地が塗れている。市名を表示 |
| `matsuyama-port-6mpp.png`、`kochi-port-6mpp.png`、`kochi-port-12mpp.png` | 松山港・高知港 | 海岸線・埠頭が正しく塗れている |

描画時間（Pi 5、opengl、リリースビルド、50 フレームの平均。`bench.txt`）:

| 表示 | レベル | 頂点数 | CPU（分割 + 送信） | GPU 込み |
|---|---|---|---|---|
| 松山 3 m/px | 0 | 17k | 0.51 ms | 1.69 ms |
| 松山 3 m/px 30° | 0 | 18k | 0.59 ms | 1.86 ms |
| 松山 9 m/px 30°（いちばん重い） | 1 | 143k | 4.48 ms | 10.9 ms |
| 広域 25 m/px | 2 | 30k | 0.64 ms | 1.78 ms |
| 広域 40 m/px | 3 | 60k | 1.44 ms | 3.14 ms |
| 四国全体 650 m/px | 4 | 88k | 1.38 ms | 4.39 ms |
| 松山港 6 m/px | 1 | 26k | 1.14 ms | 2.47 ms |

### アプリへの組み込み（`build-04`）
```sh
meson setup build-04 && ninja -C build-04 -j3
./build-04/s660-nav --headless --preset city --speed 4 --record /tmp/rec04 --record-every 60 --max-sim-time 300 --script s.txt --stats
```
- ログ: `map: data/map/shikoku.nmap (lat 32.550..34.600, lon 131.960..134.880)`。経路（スタブの L 字）・案内音（prenotice/imminent/pass）は 03 と同じように動いた。
- 確認した PNG（`reports/04-maptile/app-*.png`）:
  - `app-headingup-north.png`: ヘッディングアップ（北へ走行中）。地図の上に経路・自車。
  - `app-headingup-turning.png`・`app-headingup-east.png`: 右折後のヘッディングアップ（東が上）。地図が 90° 回り、**文字は正立**。経路の線が道路とぴったり重なる（`project()` がタイルと同じ投影）。
  - `app-northup-east.png`: ノースアップ、東へ走行中。文字は正立。
  - `app-panel-headingup.png`・`app-panel-northup.png`: 拡大パネルを開いた状態。パネル内（1.5 m/px）にも地図が描かれ、メイン地図の中心が右半分（`anchor_x = w*0.75`）に寄っている。
- `--stats` の地図描画時間（メイン + パネル、1 フレーム）:
  - **リリースビルド**（`build-04-release`、`-Dbuildtype=release`）: 平均 **2.3〜3.0 ms**、最大 3.8〜4.3 ms（新しいラベルの文字を作るフレームでときどき 20 ms）。フレーム全体は平均 8〜10 ms（GPU 待ち込み）。
  - `build-04` は meson の既定（debug、-O0）なので、平均 18〜22 ms と遅い。性能はリリースビルドで見ること。

## 3. 未完了の点・既知の問題
- **日本全域での生成は試していない**。四国で 417 MiB。変換ツールは全地物をメモリに持つので、日本全域（PBF が約 20 倍）では数 GB になる見込み。ノードの位置のインデックスは `INDEX=sparse_file_array,data/map/nodes.idx sh scripts/build-maptiles.sh data/src/japan-latest.osm.pbf japan` でディスクに逃がせるが、8GB に収まるかは未確認。収まらなければ、地物をレベルごとにディスクへ書き出す作りに変える必要がある。
- データの範囲（PBF の bbox）の外は陸の色で塗られる。四国全体の表示では、左右の端（本州・九州側）が陸の色の帯になる。範囲外を別の色（暗い灰色など）にするかは未対応。
- 9 m/px 前後の市街地（レベル 1、細い道が多い）がいちばん重い（CPU 4.5 ms、GPU 込み 11 ms）。Zero 2W では間引き（レベル 1 で minor を細く、もしくはレベルの境目を 8 m/px に下げる）が必要になるかもしれない。
- 道路名は道路に沿わせず、水平のラベル（仕様どおり）。公園などの面（`AreaKind::park`）は形式にあるが生成していない。
- 画面上部の状態表示・下部の情報帯の下にもラベルが置かれる（UI が上に描くので読めない位置になるだけで、害はない）。

## 4. マスターに判断してほしいこと
- `build-04` を debug のままにした（アプリの既定どおり）。性能の確認用に `build-04-release` を作った（不要なら消してよい）。アプリの `meson.build` の既定を `buildtype=release` か `debugoptimized` にするかどうか。
- 範囲外の塗り方（上の既知の問題）。

## 5. 後続のタスクが知っておくべきこと

### 地図の作り方
```sh
cd nav
sh scripts/build-maptiles.sh                       # data/shikoku.osm.pbf -> data/map/shikoku.nmap
sh scripts/build-maptiles.sh data/foo.osm.pbf foo  # 別の範囲 -> data/map/foo.nmap
FORCE=1 sh scripts/build-maptiles.sh               # 強制的に作り直す
```
- 初回だけ海のポリゴン（約 900 MB の zip）をダウンロードする。範囲は PBF のヘッダの bbox（`third_party/osmium-tool/build/osmium fileinfo`）から取る。
- ログは `logs/maptile-<name>.log`。形式を変えたら `nmap::version` を上げる（古いファイルは開けなくなり、アプリは格子の地図に戻る）。

### アプリへの組み込み（済み）
- `meson.build` の `executable` に `'src/map/renderer.cpp'` を追加済み（依存は sdl3・sdl3-ttf のみ。mmap は POSIX）。
- `App::open_map()`（`src/app.cpp`）: 環境変数 `NAV_MAP` → `<data>/map/shikoku.nmap` → `<data>/map/*.nmap` の最初の 1 つ、の順に開く。開けなければ WARN を出して `PlaceholderMap`。
- API（`src/map/renderer.hpp`）:
  ```cpp
  auto map = std::make_unique<TileMap>();
  if(!map->open(path)) { LOG_WARN(..., map->error()); /* fallback */ }
  map->set_text(&text);                 // App の TextCache（ラベル用。null なら描かない）
  map->draw(renderer, view, w, h);      // 毎フレーム。(0,0,w,h) 全体を塗る。クリップ矩形を見て間引く
  map->project(view, w, h, latlon);     // タイルと同じメルカトル投影で画面座標へ（経路・自車用）
  map->stats();                         // 直前の draw のレベル・タイル数・頂点数・時間
  map->set_new_label_budget(n);         // 1 フレームで新しく文字を作るラベルの上限（既定 6。描画の引っかかり防止）
  ```
- `MapView`（`src/map-renderer.hpp`）: `center`（中心の緯度経度）、`heading_deg`（北=0、時計回り）、`zoom_mpp`（中心での**地上の** m/px。メルカトルの 1/cosφ は内部で補正）、`north_up`、`anchor_x/anchor_y`（中心を置く画面座標。負なら既定: 横は中央、縦はノースアップで中央・ヘッディングアップで 0.62）。`TileMap` は必ず `view.anchor(w,h)` を中心に使う。
- 縮尺からレベルを自動で選ぶ（0–4 / 4–10 / 10–30 / 30–120 / 120– m/px）。連続値で渡してよい。道路の太さも m/px から連続的に決まる（最小 3 px、線は 2 px 以上、文字は 12 px 以上）。
- ラベルは毎フレーム、優先度（rank）の順に正立の矩形で衝突判定して置く。文字の大きさはキャッシュするので、フレームごとの確保はほぼ無い（作業用の vector は使い回す）。
- 配色は `src/map/renderer.cpp` の先頭（陸 `{11,18,31}`、海 `{22,46,82}`、道路は種別ごとの `road_styles`）。経路の色（水色）より控えめにしてある。

### 確認用ツール
```sh
meson setup tools/mapview/build tools/mapview && ninja -C tools/mapview/build -j3
tools/mapview/build/mapview --map data/map/shikoku.nmap --center 33.836,132.763 --mpp 3 [--heading 30] [--anchor X,Y] [--car] [--bench 50] --out out.png
```
（zsh で引数を変数に入れて渡すときは `${=args}` で分割すること）
