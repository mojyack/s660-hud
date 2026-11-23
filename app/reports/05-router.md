# 05-router 報告: 四国の Valhalla タイル、ValhallaRouter、デモルート

## 1. やったこと

開始時点で、担当範囲に途中の成果物は無かった（`data/valhalla/` なし、`StubRouter` のまま）。

| ファイル | 役割 |
|---|---|
| `data/valhalla/` | 四国のルーティングタイル（`tiles/`、`tiles.tar` 152 MiB、`valhalla.json`、`build-tiles-time.log`） |
| `src/valhalla_router.hpp/.cpp` | **新規** `ValhallaRouter : Router`。`tyr::actor_t` を初回の `solve()` で作り、使い回す。応答は JSON ではなく **`valhalla::Api`（protobuf）から直接読む**（`actor.route(json, nullptr, &api)`）。JSON 形式には交差点名（`sign.junction_names`）が出ないため、また区間ごとの速度を `trace_attributes` なしで取るため（`api.trip()` の edge 属性） |
| `src/nav_types.hpp` | `Maneuver`・`Route`・`RouteRequest` に項目を追加（既存の項目はそのまま。§5） |
| `src/router.hpp/.cpp` | `RouterService::request()` に `heading`（省略可）を追加。`StubRouter` も `id`・`speed_mps` を埋める |
| `src/app.cpp/.hpp` | `<data>/valhalla/valhalla.json` があれば `ValhallaRouter`、無ければ WARN を出して `StubRouter`。プリセットの既定の探索条件、`--cond`。再探索（キー 1/2/3、走行中）とリルートで現在の進行方向を渡す。探索の失敗は、前の経路を保ったまま「経路が見つかりません」を 6 秒表示。`--overview`・`--overview-box`・`--shot`（§2-4） |
| `src/args.hpp` | `--cond LIST`、`--overview`、`--overview-box lat1,lon1,lat2,lon2`、`--shot PATH` |
| `src/presets.hpp` | 4 つのデモルートの座標（OSM の地物）と既定の探索条件 |
| `src/dummy_gnss.hpp` | **最小限の変更**: `set_route(shape, speed_mps)` で区間ごとの速度を受け取り、その速度で走る（以前は 50km/h 一定。toll の 154km が 7200 秒に収まらないため）。カーブ手前の減速などは未対応のまま |
| `meson.build` | `buildtype=debugoptimized` を既定に（マスターの指示）。libvalhalla の依存（pkg-config で見つからなければ `third_party/prefix` から直接）と `src/valhalla_router.cpp` |
| `valhalla/default_speeds_japan.json` | **新規**。maxspeed タグの無い道路の既定速度（日本向け。§3-1） |
| `valhalla/patches/0004-speed-assigner-keep-tagged-speeds.patch` | **新規**。既定速度の設定ファイルが maxspeed タグの速度まで上書きしないようにする（3 行） |
| `valhalla/valhalla.json.in`、`valhalla/build-tiles.sh` | `mjolnir.default_speeds_config` を追加（環境変数 `DEFAULT_SPEEDS` で差し替え可） |
| `tools/routecmp/` | **新規** 比較ツール（独立した meson プロジェクト。アプリと同じ `src/valhalla_router.cpp` を使う） |
| `reports/05-router/` | 条件ごとのスクリーンショット（11 枚 + 失敗表示）、`compare.txt`（全プリセット × 7 条件の表）、`<preset>.geojson`（全条件の経路） |

## 2. 検証結果

### A. タイル生成（`CONCURRENCY=2 sh valhalla/build-tiles.sh data/shikoku.osm.pbf data/valhalla`）
- **1 分 38 秒、ピークメモリ 673 MB**（`/usr/bin/time -v`）、`tiles.tar` **152 MiB**（221 タイル）。他の重い処理とは同時に走らせていない。
- admin DB なし（`use_admin_db` は true のまま。02 の報告どおり左側通行）。
- 既定速度の変更（§3-1）のため 2 回作った。2 回目も同じ時間・メモリ。ログ `logs/05-tiles.log`。

### B. 探索時間・メモリ（Pi 5、アプリは debugoptimized、libvalhalla は Release）
| 区間 | 条件 | 探索時間 |
|---|---|---|
| city 3.9 km | 各条件 | 0.01〜0.12 s（初回はタイルの読み込みを含む） |
| wide 8.6 km | 各条件 | 0.03〜0.14 s |
| winding 72 km | 既定 / winding | 0.09 / 0.08〜0.22 s |
| toll 154 km | 既定 / notoll / wide | 0.17 / 0.09 / 0.09 s |
| toll 119 km | winding（`disable_hierarchy_pruning` あり） | **0.22〜0.31 s**（なしだと 0.20 s。§3-3） |
- actor の初期化（設定の読み込み、tar の mmap）は 0.01 s。
- メモリ（最大 RSS）: `routecmp` で city 1 回 55 MB、toll 7 回 133 MB。アプリ全体（地図・フォント・SDL を含む）で 125〜178 MB（下の走行の結果）。
- ログの例: `route #1: 153.8km 7296s, solved in 0.22s (toll=true wind=false wide=false; toll 144.3km, 16 maneuvers, 2473 points)`
- Valhalla のログは既定で止めた（`NAV_VALHALLA_LOG=1` で stderr に出る）。stdout は汚れない。

### C. デモルート（`src/presets.hpp`、座標は 01 の報告の OSM 地物）
| 名前 | 出発 → 到着 | 既定の条件 | 選んだ理由 |
|---|---|---|---|
| `city` | 松山市駅 (n3598694803) 33.835633,132.761567 → 道後温泉本館 (w235751036) 33.852064,132.786433 | なし | 指定どおり。3.9 km で右左折 9 回 |
| `toll` | 松山市駅 → JR 高知駅 (n11576325257) 33.567207,133.543489 | 有料可 | 有料可で松山道・高知道（154 km、2:02）、有料回避で国道 33 号（120 km、2:20）。経路が丸ごと変わる |
| `winding` | JR 伊予西条駅 (n8599386263) 33.912416,133.187577 → 道の駅 天空の郷さんさん (a1251062182) 33.661507,132.898321 | **ワインディング オン** | 既定は松山道経由。ワインディングで山越え（県道 12 号 黒森峠方面）。曲がり具合 106 → 609 deg/km |
| `wide` | 伊予鉄 三津駅 (n3634554436) 33.863838,132.719728 → 余戸駅 (n3637536523) 33.816035,132.733663 | **広い道 オン** | 松山市内の駅の全組み合わせ（28 駅 × 27）を `routecmp` で総当たりし、広い道で経路の大部分が変わる 8〜10 km の組を選んだ。既定は県道（primary/secondary）、広い道で多車線の国道（trunk 8.3 km） |

### D. 条件ごとの比較（`tools/routecmp/build/routecmp --preset P - notoll winding wide ...`、全体は `reports/05-router/compare.txt`）
`diff km` = 1 行目（既定）の経路から 30 m 以上離れている部分の長さ。`turn` = 形状の方位変化の合計 / km。`min` は Valhalla の所要時間。

**city**（3.9 km）
| 条件 | km | 分 | 有料 km | turn | cost | diff km |
|---|---|---|---|---|---|---|
| 既定 | 3.87 | 6.9 | 0 | 316 | 851 | — |
| 有料回避 | 3.87 | 6.9 | 0 | 316 | 851 | 0.00 |
| winding | 3.87 | 6.9 | 0 | 316 | 1506 | 0.00 |
| **wide** | **4.62** | 7.9 | 0 | 294 | 904 | **1.39** |

**toll**（長距離）
| 条件 | km | 分 | 有料 km | 高速 km | turn | cost | diff km |
|---|---|---|---|---|---|---|---|
| 既定（有料可） | 153.76 | 121.6 | 144.3 | 145.0 | 44 | 7765 | — |
| **有料回避** | **119.62** | 140.5 | **0.0** | 7.9 | 140 | 8623 | **113.07** |
| **winding** | **118.73** | 144.7 | 0.0 | 0.0 | **258** | 15510 | **117.86** |
| wide | 153.76 | 121.6 | 144.3 | 145.0 | 44 | 8009 | 0.00 |
| 有料回避 + wide | 119.62 | 140.5 | 0.0 | 7.9 | 140 | 10647 | 113.07（有料回避と同じ経路） |
| winding + wide | 153.59 | 120.7 | 144.3 | 145.0 | 45 | 18793 | 1.66 |

**winding**
| 条件 | km | 分 | 有料 km | turn | cost | diff km |
|---|---|---|---|---|---|---|
| 既定（ワインディングなし） | 71.77 | 75.7 | 34.6 | 106 | 4857 | — |
| 有料回避 | 68.92 | 86.2 | 0.0 | 115 | 5417 | 36.29 |
| **winding** | **72.38** | 93.9 | 0.0 | **609** | 8665 | **69.73** |
| wide | 75.53 | 73.7 | 44.3 | 92 | 5665 | 14.28 |

**wide**
| 条件 | km | 分 | turn | cost | diff km |
|---|---|---|---|---|---|
| 既定（広い道なし） | 8.63 | 14.2 | 135 | 1446 | — |
| winding | 6.60 | 12.4 | 244 | 2756 | 4.22 |
| **wide** | **10.52** | 16.1 | 125 | 1718 | **10.22** |

まとめ: 3 つの条件それぞれで経路が変わる例がある（有料: toll・winding、ワインディング: winding・toll・wide、広い道: wide・city・winding）。

**スクリーンショット**（`reports/05-router/`、すべて Read で目視確認。プリセットごとに同じ範囲 `--overview-box`、ノースアップ、左下に距離・時間・有料距離・条件、緑=出発・赤=到着）:
- `city-default.png` / `city-wide.png`: 広い道で北へ回り込み、国道 11 号（trunk）経由に変わる
- `toll-toll.png` / `toll-notoll.png` / `toll-winding.png` / `toll-wide.png`: 有料可は新居浜・川之江を回る高速、有料回避と winding は国道 33 号方面の山越え（winding は途中の県道に逸れる）、wide は有料可と同じ
- `winding-toll-default.png` / `winding-winding.png` / `winding-notoll.png`: 既定は東温から松山道、winding は西条から南西に山越えして久万高原へ
- `wide-default.png` / `wide-wide.png`: 既定は西側の県道を南下、wide は東の国道 196 号・56 号の多車線道路へ
- `error-no-route.png`: 四国の外（九州）を目的地にしたときの「経路が見つかりません」

再現: 
```sh
bb=$(awk '/^### toll/{f=1} f&&/^bbox/{print $2; exit}' reports/05-router/compare.txt)
./build-05/s660-nav --headless --preset toll --cond notoll --overview-box $bb --shot out.png --max-sim-time 60
```

**長距離（toll、120〜154 km）で効くか**:
- ワインディング: 効く。既定の高速（turn 44）が、高速 0 km・turn 258 の山道に変わる。`disable_hierarchy_pruning` を付けないと 121.1 km・cost 15740、付けると 118.7 km・cost 15510（より良い解）で、探索は 0.20 → 0.37 s（単体テスト）。遅くないので付けたままにした。
- 広い道: toll の既定経路はもともとほぼ全区間が高速（motorway）なので変わらない（cost は 7765 → 8009 に上がっており、効いてはいる）。有料回避 + 広い道でも国道 33 号（trunk）のままで変わらない（国道 33 号より広い代わりの道が無い）。これは仕様どおりの結果と考える。
- 「winding + wide」を両方オンにすると、toll では高速に戻る（wide が山道の県道・低い種別を減点するため、両方の減点を合わせると高速が最小になる）。組み合わせの仕様としては自然だが、UI で両方オンにしたときの見え方には注意。

### E. 走行の確認（`./build-05/s660-nav --headless --preset P --speed 16 --max-sim-time 7200`）
| プリセット | 探索 | 到着（シミュレーション時刻） | 実時間 | 最大 RSS | SE の回数 |
|---|---|---|---|---|---|
| city | 3.9 km、0.12 s | t=372 s | 9.9 s | 125 MB | 30 |
| toll | 153.8 km、0.22 s | **t=7199 s**（上限 7200 s の直前） | 75 s | 160 MB | 45 |
| winding | 72.4 km、0.22 s | t=5571 s | 194 s | 178 MB | 84 |
| wide | 10.5 km、0.14 s | t=883 s | 26 s | 134 MB | 25 |
- 4 つとも終了コード 0、ERROR なし、落ちずに到着した。toll は 7200 秒ぎりぎり（DummyGnss が制限速度 80〜100 km/h ちょうどで走るため平均 77 km/h）。検証で使うときは `--max-sim-time 9000` にしたほうが安全。
- **`--script`**（toll、`300 1 / 600 2 / 900 3 / 1200 D / 1500 2`）:
  ```
  key 1: use_tolls=false → route #2: 116.7km 8150s (heading 180)     ← 高速 → 国道 33 号
  key 2: winding=true    → route #3: 114.1km 8187s (heading 89)      ← 24 maneuvers（山道）
  key 3: wide=true       → route #4: 110.8km 7869s (heading 174)
  key D → SE reroute → route #5: 108.0km 7715s (heading 173)
  key 2: winding=false   → route #6: 103.5km 7095s (heading 46)      ← 12 maneuvers
  ```
  条件を切り替えるたびに、現在地と進行方向から再探索され、経路が変わる。
- **探索の失敗**: `--from 33.835633,132.761567 --to 33.0,131.2`（九州、タイル外）→ `WARN route #1: no route: No suitable edges near location`、画面に「経路が見つかりません」（`error-no-route.png`）、落ちない。なお東京（35.68,139.76）を目的地にすると、四国の PBF に含まれるフェリー航路（徳島〜東京）経由で 810 km の経路が出る。

## 3. 未完了の点・既知の問題
- **既定速度を日本向けに変えた（§3-1）。タイルの中身（edge.speed）が変わり、02 の報告の比較表の数値とは一致しない**。
- `continue` / `becomes`（道路名が変わるだけ）も `ManeuverType::turn` + `TurnDir::straight` として残している。RouteTracker / Ui は、まっすぐの案内で SE・拡大パネルを出すかどうかを決める必要がある（§5）。
- `--overview` の右上の状態表示は「進↑」（ヘディングアップ）のまま（地図はノースアップ）。比較用の表示なので放置した。
- 交差点名（`junction`）は、高速の JCT/IC 名は入るが、一般道の交差点名（OSM の信号の `name`）は Valhalla のタイルに入らず、空のことがほとんど。必要なら β2 で OSM から交差点名を別に引く。
- 方面（`toward`）は高速の出口で入る程度（例: 「高知」）。一般道の方面看板は OSM にほぼ無い。
- 速度の `speed_mps` は「制限速度（タグ）があればそれ、無ければ Valhalla の推定（既定速度表）」。カーブ手前の減速は DummyGnss の担当（未対応）。
- ASan ビルドでの確認はしていない（タスクの範囲外。libvalhalla は計装なしの静的ライブラリ）。

## 4. マスターに判断してほしいこと
1. **Valhalla の既定速度の変更（担当範囲の `nav/valhalla/` 内で、パッチ 0004 を追加）**。Valhalla の組み込みの既定速度は米国向けで、タグの無い山間部の国道 33 号（trunk、rural）が 90 km/h になっていた。そのため松山 → 高知では、国道 33 号（120 km、97 分と推定）が高速（154 km、115 分）より速いと判断され、**有料可でも高速を使わなかった**（有料可・不可で経路がほぼ同じ）。日本の法定速度（一般道 60 km/h）に合わせた既定速度表 `valhalla/default_speeds_japan.json`（rural: motorway 90、trunk 55、primary 50、secondary 45、tertiary 40 …、urban はさらに低い）を `mjolnir.default_speeds_config` に与えた。ただし upstream では設定ファイルがあると maxspeed タグの速度まで上書きされるので、タグがあればタグを優先するパッチ 0004 を足した（`speed_assigner.h` の 3 行。差分ビルド約 1 分）。結果、松山 → 高知は有料可で高速（2:02）、有料回避で国道 33 号（2:20）になり、実際の所要時間の感覚に近い。値は暫定なので、気になれば調整してほしい（タイルの作り直しは 1 分 38 秒）。`DECISIONS.md` への記録をお願いしたい（担当範囲外なので書いていない）。
2. `DummyGnss` に区間ごとの速度を渡す最小限の変更をした（§1）。次の DummyGnss のタスクで作り直すときは `Route::speed_mps` をそのまま使えばよい。
3. `wide` プリセットは松山市内（三津駅 → 余戸駅）にした。03 の仮の座標は高松だった。
4. 「winding + wide」の両方オンで高速に戻る挙動（§2-D）をこのままにするか。

## 5. 後続のタスクが知っておくべきこと

### ビルド・実行
```sh
cd nav
meson setup build-05 && ninja -C build-05 -j3      # libvalhalla は third_party/prefix から自動で見つける
./build-05/s660-nav --headless --preset toll --speed 16 --max-sim-time 9000
# 比較ツール
meson setup tools/routecmp/build tools/routecmp && ninja -C tools/routecmp/build
tools/routecmp/build/routecmp --preset toll - notoll winding wide [--maneuvers] [--speeds] [--geojson out.json] [--heading DEG]
tools/routecmp/build/routecmp 33.86,132.72 33.81,132.73 - wide           # 任意の 2 点
# タイルの再生成（四国、1 分 38 秒、673 MB）
CONCURRENCY=2 sh valhalla/build-tiles.sh data/shikoku.osm.pbf data/valhalla
```
- 実行ファイルは libvalhalla を静的リンクして約 20 MB。`build-05` のリンクは数秒。
- `valhalla.json` の `tile_extract`・`tile_dir` は、`valhalla.json` と同じディレクトリに `tiles.tar`・`tiles/` があればそちらに置き換える（データディレクトリを移動しても動く）。
- 新しいオプション: `--cond toll|notoll,winding|nowinding,wide|nowide`（プリセットの既定を上書き）、`--overview`（経路全体が入るノースアップ）、`--overview-box lat1,lon1,lat2,lon2`（範囲を固定）、`--shot PATH`（探索が終わって 20 フレーム後に 1 枚保存して終了）。

### リクエスト（`ValhallaRouter::build_request()`）
`costing: auto`、`language: ja-JP`、`units: kilometers`。有料回避 → `exclude_tolls: true`、ワインディング → `winding_factor: 1, disable_hierarchy_pruning: true`、広い道 → `wide_factor: 1`。`RouteRequest::heading` があれば出発地に `heading`・`heading_tolerance: 45`。App は、リルートでは常に、キー 1/2/3 では走行中（速度 > 1 m/s かつ経路あり）のときに進行方向を渡す。

### `Route` の中身（`src/nav_types.hpp`）
- `shape`: WGS84 のポリライン（polyline6 をデコード）。toll で約 2500 点、winding で約 3900 点。
- `maneuvers`: 先頭は必ず `ManeuverType::start`、最後は必ず `destination`（`shape_index` は最後の点）。
  - `type`・`dir`: Valhalla の種類から変換。`kContinue`/`kBecomes` → `turn` + `straight`。ramp/exit → `exit`（左右は `slight_*`）。stay → `fork`。merge → `merge`。roundabout → `roundabout`（向きは `turn_degree`）。U ターン → `turn` + `uturn`。
  - `shape_index`: その maneuver の位置（`begin_shape_index`）。`length_m`: **手前の maneuver からここまで**の長さ（03 の定義どおり）。`after_m`・`after_s`: ここから次の maneuver までの長さ・時間。
  - `road_name`: 入っていく道路の名前（日本語の名前を優先。名前が無ければ ref）。`road_ref`: 路線番号（"56"、"E11"）。Valhalla は日本の ref に `is_route_number` を付けないことがあるので、ASCII だけの値を ref とみなしている。
  - `toward`: 方面（`exit_toward` → `guide_toward` → `exit_onto` → `guide_onto` の順。最大 2 つを「・」でつなぐ）。`junction`: 交差点名・JCT 名（`junction_names`、無ければ `exit_names`）。例: 「松山JCT」「川之江JCT」「高知JCT/IC」。
  - `instruction`: Valhalla の日本語の案内文（例「左方向です。その先松山北条線/20です。」）。
  - `is_highway`: 手前の区間か、入っていく区間が motorway、または `portions_highway`。RouteTracker の 1 km / 300 m のしきい値に使う。`toll`: この先の区間に有料部分がある。`turn_degree`。
- `speed_mps`・`road_class`: 形状の**点ごと**（点 i から i+1 の区間）。速度は maxspeed タグがあればその値、無ければ Valhalla の推定（既定速度表）。最小 5 km/h。`road_class` は Valhalla の RoadClass（0 motorway, 1 trunk, 2 primary, 3 secondary, 4 tertiary, 5 unclassified, 6 residential, 7 service）。
- `length_m`・`duration_s`（Valhalla の推定。右左折・信号の時間を含む）・`toll_m`・`highway_m`・`has_toll`・`cost`・`solve_s`・`id`。
- `error`: 空でなければ失敗（`shape` は空）。App は前の経路を保ったまま、画面に「経路が見つかりません」を出す。

### その他
- `valhalla/midgard/logging.h` は自前の `LOG_*` マクロを定義する。cutil の `log.hpp` と一緒に include するときは、`valhalla_router.cpp` のように `#undef` してから `log.hpp` を include すること。valhalla のヘッダは `-Wpedantic` で警告が出るので `#pragma GCC diagnostic` で囲んでいる。
- `actor_t` はスレッドセーフでないので、`ValhallaRouter` は `RouterService` のワーカースレッドだけで使う。探索中の中断（`interrupt`）は使っていない（最長でも 0.3 s 程度のため）。
