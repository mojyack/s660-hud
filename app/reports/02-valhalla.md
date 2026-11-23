# 02-valhalla 報告: Valhalla のフォーク・ビルド・AutoCost の拡張

## 1. やったこと

今回の再開時点で、前回までの試行（電源断・利用上限で中断）の成果物が残っていた。ソース・パッチ・.o を検査し（`readelf -h`、末尾の NUL 埋め検査。壊れたものは無し）、続きからビルドして動作を確かめた。そのうえで **`third_party/valhalla` と `third_party/prefix` を退避して、`build.sh` を何も無い状態から通した**（clone → パッチ 3 本 → cmake → build → install、31.7 分）。結果は退避前と同じだったので、退避したものは削除した。

| ファイル | 役割 |
|---|---|
| `valhalla/UPSTREAM_COMMIT` | 固定した upstream commit `999bbcc6a3edc1c008a7ef56f5c6fd7c177d79c9`（valhalla master、version 3.9.3） |
| `valhalla/build.sh` | 取得（`git clone` + `submodule update --init --recursive`）、パッチ適用（適用済みならスキップ）、cmake（Release、Ninja）、`-j2` でのビルド、`third_party/prefix` へのインストール。何度実行しても同じ結果になる。ログは `logs/valhalla-build.log`、時間とピークメモリは `logs/valhalla-build-time.log` |
| `valhalla/patches/0001-build-relax-spatialite-tools-requirement.patch` | CMake: spatialite の CLI ツール（`spatialite_tool`・`spatialite`）が無いと FATAL になる処理を WARNING に変える。Arch には libspatialite しか無い。CLI は `valhalla_build_timezones` だけが使う |
| `valhalla/patches/0002-autocost-winding-wide-factor.patch` | **本題**。`options.proto` に `winding_factor`（101）・`wide_factor`（102）を追加。`autocost.cc` で JSON を解析し、`EdgeCost` に反映する（§4） |
| `valhalla/patches/0003-pkgconfig-add-libgeotiff.patch` | `libvalhalla.pc` の `Requires.private` に `libgeotiff` を追加。tyr の isochrone serializer が GTIF* を呼んでいるのに .pc に書かれていなかった（upstream の不備） |
| `valhalla/valhalla.json.in` | `valhalla_build_config` の出力から作った設定のテンプレート。`@TILE_DIR@`・`@TILE_EXTRACT@`・`@CONCURRENCY@`・`@ADMIN_DB@`・`@TZ_DB@` を置換する。`service_limits.max_distance_disable_hierarchy_culling` は 0 から **300000** に変えた（§5） |
| `valhalla/build-tiles.sh <input.pbf> <outdir>` | 設定の生成、`valhalla_build_tiles`、`valhalla_build_extract`（tar）。出力は `<outdir>/valhalla.json`、`tiles/`、`tiles.tar`、`build-tiles-time.log`。環境変数 `CONCURRENCY`（既定 2） |
| `valhalla/test/meson.build` | アプリと同じ構成（meson、C++23）で libvalhalla をリンクする例 |
| `valhalla/test/nav_route_test.cc` | `valhalla::tyr::actor_t` に JSON を渡して route を呼ぶ最小のプログラム。距離・時間・cost・has_toll・形状の曲がり具合（turniness、deg/km）・shape を出力する。`NAV_ROUTE_TEST_RAW=1` で応答の JSON をそのまま出す |
| `valhalla/test/edge_stats.cc` | タイル内のエッジ属性（curvature・lanecount・classification・density・toll）の分布を、階層ごと・距離の重み付きで出す。ノードの drive_on_right も数える |
| `valhalla/test/compare.sh <config> <from> <to> [extra]` | 同じ 2 点を、探索条件 8 通りで探索して比べる |
| `data/valhalla-test/` | 松山周辺の切り出し（`matsuyama.osm.pbf`、前回の試行で作成）、そのタイル（`tiles/`、`tiles.tar` 19MB）、`valhalla.json` |
| `logs/valhalla-*.log` | ビルドのログ（`valhalla-build.log` は今回の一からのビルド、`*.resumed.log` は再開時のビルド）、タイル生成（`valhalla-tiles-test.log`）、エッジの分布（`valhalla-edge-stats.log`）、比較結果（`valhalla-compare.log`） |

## 2. 検証結果

### 2-1. ビルド（何も無い状態から）
```
$ ./valhalla/build.sh          # logs/valhalla-buildsh.scratch.log
--- cloning https://github.com/valhalla/valhalla ---
--- applying patch: 0001-build-relax-spatialite-tools-requirement.patch ---
--- applying patch: 0002-autocost-winding-wide-factor.patch ---
--- applying patch: 0003-pkgconfig-add-libgeotiff.patch ---
--- configuring (cmake) ---
=== done. prefix: .../nav/third_party/prefix ===
TOTAL 1899.17 s                     # 合計 31.7 分（clone 約 1 分 + build 30.5 分 + install）
Elapsed (wall clock): 30:31         # ninja 261 ステップ、-j2、nice 10
Maximum resident set size: 1466880 kB   # コンパイラ 1 プロセスの最大。-j2 なので同時に最大でも約 3GB
```
- 必要なパッケージは既に入っていた（追加なし）。`/usr/bin/time`（`time` パッケージ）も入っていた。
- cmake のオプション: `ENABLE_DATA_TOOLS=ON`、`ENABLE_SERVICES=OFF`（prime_server 不要）、`ENABLE_HTTP=OFF`、`ENABLE_PYTHON_BINDINGS=OFF`、`ENABLE_TESTS=OFF`、`ENABLE_BENCHMARKS=OFF`、`ENABLE_SINGLE_FILES_WERROR=OFF`。
- インストールされるもの: `prefix/lib/libvalhalla.a`（静的、37MB）、`prefix/include/valhalla/`、`prefix/lib/pkgconfig/libvalhalla.pc`、`prefix/bin/valhalla_*`（build_tiles、build_extract、build_admins、service など 22 個）。
- autocost.cc だけを変えたときの差分ビルドは約 25 秒。options.proto を変えると、ほぼ全体の再ビルドになる（約 30 分）。

### 2-2. タイル生成（松山周辺）
```
$ ./valhalla/build-tiles.sh data/valhalla-test/matsuyama.osm.pbf data/valhalla-test
Elapsed 0:13.0, Max RSS 227 MB, 104 タイル, tiles.tar 19MB
```
`tile_dir` を存在しないパスにして `tiles.tar` だけで route が通ることも確かめた（`Tile extract successfully loaded with tile count: 104`）。

### 2-3. 実データでの属性の分布（`logs/valhalla-edge-stats.log`）
- **curvature はタイルに入っている**。分布は 0 と 15 の二つの山（level 0: 0 が 40%、15 が 12%。level 2: 0 が 28%、15 が 48%）。0 は形状点が 2 つだけのエッジで必ず 0 になるため。15 は「3 点で作る円の半径の平均が 100m 未満」で頭打ちになる。
- 道路種別ごとの平均 curvature: motorway 0.3、trunk 5.4、primary 5.8、secondary 10.1、tertiary 3.7、unclassified 9.1、**residential 9.4**。
- density（0〜15）ごとの平均 curvature（level 2）: 0〜4 で 13〜14、7〜9 で 8 前後、15 で 4.5。**住宅地の短いエッジ（角の取り付けがギザギザ）や田畑の農道も高い値になる**。この結果を見て、ワインディングの対象を絞った（§4）。
- lanecount: level 0 は 2 車線以上が 20%、level 1 は 1.6%、level 2 は 0%（未タグは 1）。
- 有料: motorway 130km のうち 103km が toll（松山自動車道）。
- ノード: すべて drive_on_left（§3 の admin DB の項を参照）。

### 2-4. 探索条件ごとの比較（`logs/valhalla-compare.log` から抜粋）
`turn` は形状から計算した、1km あたりの方位変化の合計（5m 未満の区間はまとめる）。cost は Valhalla の cost（秒に近い単位）。

| 区間 | 条件 | 距離 km | 時間 s | cost | 有料 | turn deg/km |
|---|---|---|---|---|---|---|
| 松山IC 付近 → 川内IC 付近 (33.7900,132.7820 → 33.7950,132.9120) | 既定 | 16.29 | 731 | 1001 | あり | 81 |
| | `use_tolls=0` / `exclude_tolls` | **14.09** | **842** | 1101 | **なし** | 110 |
| 松山IC 付近 → 中山スマートIC 付近 (→ 33.6760,132.6900) | 既定 | 21.93 | 938 | 1156 | あり | 80 |
| | `use_tolls=0` | 26.90 | 1296 | 1398 | なし | 416 |
| | `winding_factor=0.5` / `1` | **26.90** | 1296 | 1817 / 2236 | なし | **416**（峠道） |
| 松山市駅 → 久万高原方面 (33.8357,132.7630 → 33.6550,132.9030) | 既定 | 32.43 | 1857 | 2185 | なし | 136 |
| | `winding_factor=0.5` | 34.21 | 2071 | 3198 | なし | **211** |
| | `winding_factor=1` | 34.20 | 2077 | 4040 | なし | **214** |
| (33.8900,132.7400 → 33.8000,132.8800) | 既定 | 22.53 | 1345 | 1811 | なし | 90 |
| | `winding_factor=1` | 23.14 | 1568 | 3707 | なし | **253** |
| 松山市駅 → 伊予方面 (→ 33.7550,132.6950) | 既定 | 13.37 | 856 | 1188 | なし | 132 |
| | `wide_factor=0.5` / `1` | 13.39 | 850 | 1281 / 1360 | なし | **112**（別経路） |
| 松山市駅 → 川内方面 (→ 33.7890,132.9050) | 既定 | 19.62 | 1137 | 1534 | なし | 140 |
| | `wide_factor=1` | 19.05 | 1111 | 1774 | なし | 148（別経路） |
| 松山市駅 → 道後温泉 (→ 33.8521,132.7865) | 既定 | 3.73 | 347 | 730.5 | なし | 385 |
| | `winding_factor=1` | 3.73 | 347 | **1269.5** | なし | 同じ経路 |
| | `wide_factor=1` | 3.73 | 347 | **771.7** | なし | 同じ経路 |

- 有料道路: 標準の `use_tolls=0`・`exclude_tolls=true` が効く（変更なし）。
- ワインディング: 経路が変わり、曲がり具合が 1.5〜2.8 倍になる。代わりに距離は +3〜23%、時間は +12〜38% 増える。極端な遠回りはしていない。
- 広い道: 市街地で経路が変わる。経路が同じでも cost が上がっており、値を受け取ってコストに反映していることが分かる。
- 探索時間: 34km の route で約 0.17 秒、最大 RSS 63MB（プロセス全体。設定の読み込みと tar の mmap を含む）。

### 2-5. 応答の例（日本語の案内文）
`"language":"ja-JP"` で、案内文と道路名が日本語になる。
```
1  0.108 ['松山市道 花園町線']  松山市道 花園町線を東方向です。
15 0.071 ['松山市停車場線','191'] 左方向です。その先松山市停車場線/191です。
9  1.151 ['11','33','379','440','494','国道11号'] 右方向です。...
6  0.0   None  目的地は左側です。
```
`street_names` には ref（数字）と名前が混ざって入る。`sign`（方面看板）はこの区間では空だった。

## 3. 未完了の点・既知の問題

- **長距離での階層化の影響は、四国のタイルができるまで確かめられない**（§5）。40km 以下の松山周辺では、階層の制限をきつくしても緩めても、ワインディングの経路はほとんど変わらなかった。
- **admin・timezone の DB は作っていない**。影響は次のとおり:
  - 走行側: 設定の `use_admin_db: true` のまま DB が無いと、`drive_on_right[admin_index]` が既定値の false になり、**すべてのノードが左側通行になる**（日本では正しい。edge_stats で確認）。`use_admin_db` を false にすると、way ごとの既定（右側通行）になり誤るので、**false にしないこと**（`build-tiles.sh` の冒頭にも書いた）。
  - 国・県の名前、国ごとのアクセスの上書き（`apply_country_overrides`）、国境のペナルティは無し。日本国内では問題にならない。
  - timezone が無いので、`depart_at`・`arrive_by` の時刻つき探索と、応答の現地時刻は使えない。到着予定時刻はアプリが `time` から計算すればよい。
  - admin DB は `valhalla_build_admins`（C++、libspatialite だけで動く。ビルド済み）で作れる見込み。ただし日本の国境リレーションが要るので、四国の切り出しではなく日本全域から境界だけ（`osmium tags-filter r/boundary=administrative`）を取り出して入力することになる。β1 には不要と判断して作っていない。
- Valhalla はロガーの既定の出力先が **stdout** で、INFO・WARN を出す。アプリでは最初に `valhalla::midgard::logging::Configure({{"type", ""}})`（何も出さない）か `{{"type","std_err"}}` を呼ぶこと。
- 起動時に `Traffic tile extract could not be loaded` の WARN が出る（traffic を使わないので無害）。
- 既定（条件なし）でも cost が時間の約 2 倍ある（例: 347 秒で 730）。Valhalla の右左折・信号・密度などのペナルティのため。

## 4. AutoCost の拡張の設計（patch 0002）

どちらも **掛ける係数が 1 以上（ペナルティだけ）** になるようにした。AutoCost の A* のヒューリスティック（`AStarCostFactor`）は「最高速度で走ったときのコスト」を下限としているので、係数が 1 未満になると下限ではなくなり（許容的でなくなり）、最短の経路が見つからなくなる恐れがある。「曲がった道を安くする」代わりに「直線的な道を高くする」形にしたので、相対的な効果は同じになる。

JSON は `costing_options.auto.winding_factor` / `wide_factor`。範囲は 0〜1、既定は 0（範囲外は丸めて warning を出す。`JSON_PBF_RANGED_DEFAULT`）。protobuf は `Costing.Options` の 101・102 番（upstream の最大は 100 の `use_curvature`）。

### winding_factor
```
c     = 対象のエッジなら curvature()（0〜15）、それ以外は 0
s     = (15 - c) / 15                        # 直線度。0（曲がっている）〜1（直線）
factor *= 1 + winding_factor * 1.5 * s^2
```
- 対象のエッジ: `use()==kRoad`、link・ラウンドアバウト・交差点内のエッジでない、種別が trunk〜unclassified、`density() < 7`（郊外）。motorcycle の costing の `kCurvatureUrbanDensity = 7` と同じしきい値。
- 対象外（residential・service、市街地、link など）は、直線の道と同じ扱いで最大のペナルティを受ける。§2-3 のとおり、市街地の住宅地や農道も curvature が高く出るので、そこへ迷い込ませないため。
- `winding_factor=1` のとき、直線の道は 2.5 倍、curvature 15 の道は 1 倍になる。1.5 という係数は、試した区間で距離 +3〜23%・時間 +12〜38% に収まる値として選んだ。s を 2 乗しているのは、少し曲がっている道（c=5 で 1.67 倍）をすでに優遇するため。
- upstream にも汎用の `use_curvature` があるが、反映しているのは motorcycle の costing だけで、AutoCost では使われない。別のパラメータとして足した。

### wide_factor
```
p = class_penalty[classification]   # motorway/trunk/primary/secondary 0, tertiary 0.4,
                                    # unclassified 0.8, residential 1.2, service 1.5
if lanecount() <= 1: p += 0.3       # 車線数が未タグのエッジも 1 として数える
factor *= 1 + wide_factor * p       # link は対象外
```
- 2 車線以上の secondary 以上の道は 1 倍、1 車線の residential は `wide_factor=1` で 2.5 倍になる。
- 日本の OSM では車線数のタグが主要道路にしか付いていないので（§2-3: level 1 で 1.6%）、車線数よりも道路種別のほうを重くした。

### 有料道路
標準の `use_tolls`（0〜1、0 で避ける）と `exclude_tolls`（true で使わない）。どちらも変更なしで効く（§2-4）。

## 5. 長距離探索での階層化（hierarchy limits）について

- Valhalla の bidirectional A* では、`max_up_transitions` を超え、**かつ** 出発地・目的地から `expand_within_distance` より遠いときだけ、その階層の展開をやめる。既定は level 1（secondary・tertiary）が 20km、level 2（unclassified・residential）が 5km（`thor.bidirectional_astar.hierarchy_limits`）。
- 松山周辺（40km 以下）では制限にかからず、制限の値を変えても経路はほぼ変わらなかった。ワインディングの経路は、主に level 0・1 の国道・県道の山道を通っていた。
- 四国の長距離（例: 松山→高知 100km 超）では、途中区間で level 1・2 に降りなくなり、ワインディングが効きにくくなる可能性がある。対処方法（どれもリクエストだけで指定でき、設定 `service_limits.hierarchy_limits.allow_modification: true` が前提。テンプレートは true）:
  1. `costing_options.auto.hierarchy_limits` で制限を緩める:
     `{"1":{"max_up_transitions":100000,"expand_within_distance":100000000},"2":{"max_up_transitions":100000,"expand_within_distance":200000}}`
     （上限は `service_limits.hierarchy_limits.bidirectional_astar.max_*`。level 2 は 200km まで）
  2. `costing_options.auto.disable_hierarchy_pruning: true` で階層の枝刈りを止める。直線距離が `service_limits.max_distance_disable_hierarchy_culling` 以下のときだけ効くので、テンプレートでこの値を **300km** にした（四国内は収まる）。松山周辺では動作を確かめた（結果は同じ）。
- 推奨: Router は `winding_factor > 0` のときだけ 2 を付けるとよい。探索時間とメモリは増えるので、四国のタイルで測ること（後続タスク）。

## 6. マスターに判断してほしいこと

- admin DB を作るか（§3）。β1 では不要と考える（左側通行は正しく入っている）。
- `max_distance_disable_hierarchy_culling` を 300km にした（§5）。四国のタイルで探索時間を測った結果によっては、Router 側で使わない判断もありうる。
- 係数（winding 1.5、wide の種別ごとの値）は松山周辺だけで決めた。四国のデモルート（`winding`・`wide`）で効きが足りなければ、`autocost.cc` の定数を変える（差分ビルドは約 25 秒。パッチは `git -C third_party/valhalla diff proto src/sif > valhalla/patches/0002-...patch` で作り直す）。

## 7. 後続のタスクが知っておくべきこと

### ビルド・再生成
- 一から: `nav/valhalla/build.sh`（約 32 分、-j2）。消して作り直すときは `third_party/valhalla` と `third_party/prefix` を消してから実行する。`JOBS`・`BUILD_TYPE` は環境変数で変えられる。
- パッチを変えたら: `third_party/valhalla` で `git diff` してパッチを作り直し、`cmake --build third_party/valhalla/build -j2 && cmake --install third_party/valhalla/build`。
- タイル: `nav/valhalla/build-tiles.sh <input.pbf> <outdir>`（`CONCURRENCY` で並列数）。松山周辺は 13 秒・227MB。四国全体はまだ測っていない（Valhalla のビルドと同時に走らせないこと）。アプリは `<outdir>/valhalla.json` を読み、`tiles.tar`（`mjolnir.tile_extract`）を使う。

### アプリ（meson、C++23）からの使い方
```meson
valhalla_dep = dependency('libvalhalla')     # PKG_CONFIG_PATH=nav/third_party/prefix/lib/pkgconfig
valhalla_private_deps = [
    dependency('protobuf'), dependency('zlib'), dependency('liblz4'),
    dependency('libtiff-4'), dependency('libgeotiff'), dependency('threads'),
]
```
- libvalhalla は**静的ライブラリ**。`dependency(..., static: true)` にすると meson が `libstdc++.a` まで静的にリンクするので使わず、必要な共有ライブラリを上のように並べる（`valhalla/test/meson.build` と同じ）。`tyr::actor_t` を使うだけなら spatialite・sqlite3・luajit・geos はリンク不要だった（mjolnir の一部だけが使う）。
- インクルードは `-I prefix/include -I prefix/include/valhalla/third_party`（.pc の Cflags に入っている）。rapidjson・boost（property_tree）はシステムのものを使う。Valhalla 自体は C++20 でビルドされているが、アプリ側は C++23 で問題なかった。`boost::property_tree` の完全な型が要るときは `<boost/property_tree/ptree.hpp>` を自分で include する。
- 最小の使い方（`valhalla/test/nav_route_test.cc`）:
  ```cpp
  valhalla::midgard::logging::Configure({{"type", ""}});      // stdout に出させない
  const auto& config = valhalla::config("<outdir>/valhalla.json");
  auto actor = valhalla::tyr::actor_t(config, true);           // 第 2 引数: auto_cleanup
  const auto json = actor.route(request_json);                 // 例外: valhalla::valhalla_exception_t など
  ```
  `actor_t` はスレッドセーフではない。探索用のワーカースレッドに 1 つ持たせる（タイルのキャッシュも actor ごと）。
- リクエストの例:
  ```json
  {"locations":[{"lat":..,"lon":..},{"lat":..,"lon":..}],
   "costing":"auto",
   "costing_options":{"auto":{"use_tolls":1,"exclude_tolls":false,"winding_factor":0,"wide_factor":0}},
   "language":"ja-JP","units":"kilometers"}
  ```
  経路外からの再探索では、出発地に `"heading": <度>, "heading_tolerance": 45` を付けると、進行方向に沿った経路になる（Valhalla 標準）。
- 応答: `trip.summary.{length(km), time(s), cost, has_toll}`、`trip.legs[i].shape`（polyline6。デコードの例は nav_route_test.cc の `decode_polyline6`）、`trip.legs[i].maneuvers[]`（`type`、`instruction`、`street_names`、`begin_shape_index`・`end_shape_index`、`length`、`time`、`sign`、`toll`、`highway` など）。
- ビルド済みのテスト: `valhalla/test/build/`（`cd valhalla/test && PKG_CONFIG_PATH=$PWD/../../third_party/prefix/lib/pkgconfig meson setup build && meson compile -C build`）。
- 実行ファイルのサイズ: nav_route_test は 9.4MB（静的リンク分）。
