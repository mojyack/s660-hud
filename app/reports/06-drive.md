# 06-drive 報告: DummyGnss・RouteTracker・リルート

## 1. やったこと

開始時点で、担当範囲に途中の成果物は無かった（`build-06*` なし、DummyGnss / RouteTracker は 03 のスタブ + 05 の最小変更のまま）。

| ファイル | 役割 |
|---|---|
| `src/dummy-gnss.hpp/.cpp` | **作り直し**。`DummyGnss`（経路に沿った走行シミュレーション）と `plan_detour()`（`D` キーの「曲がり損ね」の計画） |
| `src/route-tracker.hpp/.cpp` | **作り直し**。スナップ、残り距離・時間、経路外の判定、案内イベント |
| `src/geo.hpp` | 追加: `angle_diff_deg`、`offset`（方位と距離で移動）、`segment_distance_m`（点と線分の距離）、`cumulative_lengths`、`point_at`（累積長からの二分探索） |
| `src/nav-types.hpp` | 追加: `is_guided(Maneuver)`（案内対象か）、`maneuver_type_name`・`turn_dir_name`・`guidance_kind_name`（ログ用）、`GuidanceEvent::dist_m`、`TrackState::off_route_m`・`rerouting` |
| `src/app.cpp/.hpp` | `D` キー（`App::deviate()`。迂回路は 2 つ目の Router `detour_router` で同期探索）、`gnss.set_route(Route)`、一時停止中の車速 0、ログ（`GUIDE`・`REROUTE`・`ARRIVE`・`DEVIATE`・`PANEL`・`DRIVE`）、環境変数 `NAV_GNSS_NOISE`・`NAV_DRIVE_LOG`、**画面なしでは探索中にシミュレーション時刻を止める**（§3 の注意を参照） |
| `meson.build` | `src/dummy-gnss.cpp`・`src/route-tracker.cpp` を追加 |
| `reports/06-drive/` | PNG（`deviate-1..4`、`paused.png`）、イベントのログ（`<preset>-events.log`）、表（`guide-tables.md`）、ログから表を作るスクリプト `guide-table.py` |

### DummyGnss（`src/dummy_gnss.*`）
- **目標速度**: `Route::speed_mps`（区間ごと。05 の制限速度または Valhalla の推定）。無ければ `road_class` ごとの既定値（motorway 80 / trunk 60 / primary・secondary 50 / tertiary 40 / unclassified・residential 30 / service 20 km/h）。どちらも無ければ 40 km/h。
- **速度プロファイル**（経路を受け取ったときに 5 m 間隔の格子で作る）:
  - カーブ: 格子点ごとに、20 m と 60 m の窓の方位変化から曲率半径 R を求め、`v = √(2.5 m/s² × R)`（下限 3.5 m/s）。
  - 右左折: maneuver 地点の前後 8 m を、左右折 20 km/h・急な右左折 15・U ターン 10・緩い右左折 30・ラウンドアバウト 20 km/h に制限。
  - 終点で 0。
  - 後ろから前へ `v[k] = min(v[k], √(v[k+1]² + 2·2.0·5))` で伝播 → 減速度 2 m/s² で手前から減速する。
  - 走行: 加速 1.5 m/s²（発進は 0 から）、プロファイルに沿って減速。0.1 s 刻みで積分（画面なし ×16 の 1 フレーム 0.53 s でも粗くならない）。
- 方位: 現在位置の前後 ±4 m の 2 点から（頂点で急に変わらない）。
- **一時停止**: `set_paused(true)` の間は `Fix::speed = 0`（内部の速度は保ち、再開で続きから）。
- **経路の乗り換え**（`set_route(const Route&)`、シグネチャを変えた）: 現在位置が新しい経路の先頭 3 km 以内の区間から 40 m 以内（かつ方位が 90° 以内）なら、その地点から**今の速度のまま**続ける（リルート・条件変更の再探索）。そうでなければ始点から停止状態で始める。
- ノイズ: `set_noise(σ m)`。既定はオフ。App は環境変数 `NAV_GNSS_NOISE=<m>` で有効にする（`args.hpp` は担当範囲外なので起動オプションにはしていない）。
- **`D` キー**（`plan_detour()` + `divert()`）:
  1. 現在地から制動距離（`v²/(2·2) + 30`、最低 60 m）より先にある、最初の右左折系の案内 maneuver（ラウンドアバウト・目的地を除く）を選ぶ。
  2. その 30 m 手前を出発地（進行方向 `heading` 付き）、maneuver 地点から進入方向に 400 m / 250 m 先（直進）、±25° 方向 350 m 先、反対側に曲がる方向 300 m / 150 m 先、の順に目的地を変えて Router に探索させる。
  3. 結果が「maneuver 地点の手前 20 m 〜 後 150 m（ランプ・分岐・緩い右左折は 700 m）で計画経路から 25 m 以上離れ、その後も 60 m 以上続く」なら採用。
  4. どれもだめなら、maneuver 地点から直進方向に 400 m の直線（道路外、30 km/h）を作る（`how=synthetic`）。
  5. `divert()` で、出発地より手前の走行済みの形状に迂回路をつなぐ。曲がり損ねる maneuver の減速（20 km/h）は外す。
  - 探索は `App::detour_router`（2 つ目の `ValhallaRouter`。actor も別）でメインスレッドから同期的に行う。city で 0.02〜0.12 s。

### RouteTracker（`src/route_tracker.*`）
- **スナップ**: 前回の位置の 30 m 手前〜`max(250 m, 速度×6 s)` 先の区間だけを探す（経路が交差・近接していても後戻りや先飛びをしない）。移動中（> 2 m/s）は、方位が 100° 以上違う区間に 40 m のペナルティ。経路が届いた最初の 1 回は先頭 3 km から探す（リルートの結果が遅れて届いても、先に進んだ位置を見つける）。経路外のときは、窓より先で 15 m 以内・同じ向きの区間があればそこへ移る（後ろへは戻らない）。
- **残り距離** = 形状の累積長 − 現在地。**残り時間** = 区間ごとの速度で積算した時間の比率 × `Route::duration_s`（右左折・信号の時間を含む Valhalla の推定を按分）。
- **案内対象**（`is_guided()`）: 右左折（緩い・急な・U ターンを含む）、分岐（fork）、合流（merge）、ランプ（exit）、ラウンドアバウト、目的地。`start` と `turn + straight`（continue / becomes）は案内しない。
- **イベント**:
  - 予告・直前: 一般道 300 m・100 m、高速 1000 m・300 m（`Maneuver::is_highway`）。
  - 通過: maneuver 地点を 20 m 過ぎたとき（目的地を除く）。
  - 到着: 経路上の残り 25 m 以内、経路の末端、または目的地まで直線 25 m 以内（経路上の残りが 200 m 未満のとき）。到着後はイベントを出さない。
  - **すでに過ぎたしきい値は出さない**: maneuver が「次の案内」になった時点で直前の距離の内側なら直前だけ、予告の内側なら予告だけ。
  - **通過の直後の予告は 1.5 s 待つ**（通過と予告の SE が同じフレームで重なるため）。直前は待たない（急ぐ）。
  - 「次の案内」になった時点で 5 m 以内に迫っている maneuver（同じ交差点で maneuver が連続する場合）は案内しない（通過も出さない）。
  - 経路から 30 m 以上離れている間は案内イベントを出さない。
- **`approaching`**（拡大パネル）: 次の案内 maneuver（目的地を除く）まで予告の距離（300 m / 1 km）以内になってから、通過（+20 m）まで。経路外（3 s 判定後）・到着後は false。
- **経路外**: 30 m 超が 3 s（シミュレーション時刻）続いたら `reroute` を 1 回出す。新しい経路が届くまで（`set_route()`）は出さない。15 s たっても新しい経路が無く、まだ経路外なら再要求する（探索の失敗時）。

### App（GNSS・リルート・ログの部分）
- リルート: `reroute` イベントで SE `reroute`、`REROUTE reason=offroute`、現在地・現在の方位から再探索。届いたら `gnss.set_route()`・`tracker.set_route()`（DummyGnss は今の位置・速度から続ける）。
- キー 1/2/3: 03/05 の実装どおり現在地から再探索する（走行中は方位付き）。経路があるときは `REROUTE reason=options` を出す。
- **画面なしモードでは、探索中（`routing`）はシミュレーション時刻を進めない**（最大 30 s の実時間まで）。それまでは、探索に掛かった実時間のあいだ ×16 のフレームが進み、ASan ビルドでは初回の探索中に 30 s 以上経過して、`--script` の `30 D` が「経路なし」になった。いまは同じ入力なら通常ビルドと ASan ビルドで同じ時刻にイベントが出る（下の D の結果は完全に一致）。画面ありの実時間モードは変えていない（探索中も走り続ける）。
- ログ（`--headless` の検証用）:
  - `GUIDE <prenotice|imminent|pass> maneuver=#N type=<type>/<dir>[ hw] dist=<m>m t=<s>`
  - `REROUTE reason=offroute t=... off=<m>m`、`REROUTE reason=options t=...`
  - `ARRIVE t=... dist_to_dest=<m>m`
  - `DEVIATE maneuver=#N type=... how=<straight|straight±25|opposite|synthetic> dist=<m>m detour=<m>m planned in <s>s t=...`
  - `PANEL open maneuver=#N dist=... t=...` / `PANEL close maneuver=#N t=...`（`approaching` の変化。開いたまま次の maneuver に切り替わるときも `open` を出す）
  - `NAV_DRIVE_LOG=<秒>` を付けると `DRIVE t= speed= target= limit= next=#N next_maneuver_dist= off= remaining= eta=[ diverted]` を一定間隔で出す。

## 2. 検証結果

`nav/` で実行。ビルドは `meson setup build-06 && ninja -C build-06 -j2`（debugoptimized、警告 0）。

### A. 4 プリセットの走行（`NAV_DRIVE_LOG=1 ./build-06/s660-nav --headless --preset P --speed 16 --max-sim-time 9000`）
| プリセット | 経路 | 到着（シミュレーション時刻） | Valhalla の推定 | 実時間 | 最大 RSS | SE | 終了コード / ERROR |
|---|---|---|---|---|---|---|---|
| city | 3.9 km、11 maneuvers | t=377 s（目的地まで 22 m） | 415 s | 29 s | 126 MB | 25 | 0 / 0 |
| wide | 10.5 km、10 | t=869 s（24 m） | 968 s | 71 s | 134 MB | 16 | 0 / 0 |
| toll | 153.8 km、16 | t=7190 s（23 m） | 7296 s | 151 s | 160 MB | 43 | 0 / 0 |
| winding | 72.4 km、29 | t=6146 s（24 m） | 5636 s | 287 s | 175 MB | 78 | 0 / 0 |
- winding は山道のカーブで減速するので Valhalla の推定より 9% 遅い（05 の一定速度では 5571 s だった）。toll は 05 の 7199 s から、ランプ・JCT で減速しても、加速・カーブ以外では制限速度で走るのでほぼ同じ。
- 4 本とも、`GUIDE`（と `ARRIVE`）の列と `SE` の列が種類・時刻とも完全に一致した（スクリプトで照合）。
- 実時間は 4 本を並列に走らせたときの値（他のワーカーも動いている）。

### B. 案内イベントの列（maneuver ごと。`dist` はイベントが出たときの maneuver までの距離、`@` はシミュレーション時刻）
全プリセットの表は `reports/06-drive/guide-tables.md`（`python3 reports/06-drive/guide-table.py LOG` で作れる）。代表として city と toll:

**city**（一般道のみ、300 m / 100 m）
| # | type | 予告 | 直前 | 通過 |
|---|---|---|---|---|
| 1 | turn/left | 213 m @ 0.0（経路が届いた時点で予告の内側） | 98 m @ 16.5 | -23 m @ 32.5 |
| 2 | turn/right | 120 m @ 34.1（#1 通過の 1.6 s 後） | 97 m @ 36.8 | -22 m @ 51.7 |
| 3 | turn/left | —（#2 通過時に 34 m 先） | 34 m @ 51.7 | -22 m @ 59.7 |
| 4 | turn/slight_right | 258 m @ 61.3 | 98 m @ 80.5 | -22 m @ 94.9 |
| 5 | turn/left | 299 m @ 163.7 | 99 m @ 179.7 | -23 m @ 193.1 |
| 6 | turn/right | 294 m @ 221.3 | 99 m @ 238.9 | -20 m @ 252.8 |
| 7 | turn/slight_right | 300 m @ 315.7 | 98 m @ 333.9 | -24 m @ 346.1 |
| 8 | turn/left | —（#7 通過時に 93 m 先） | 93 m @ 346.1 | -23 m @ 359.5 |
| 9 | turn/slight_right | 169 m @ 361.1 | 98 m @ 367.5 | —（通過前に到着） |
| 到着 | | | | ARRIVE @ 377.1（22 m） |

**toll**（高速区間は 1 km / 300 m）
| # | type | 予告 | 直前 | 通過 |
|---|---|---|---|---|
| 1–3 | turn/left（一般道） | 257 / 295 / 297 m | 98 / 95 / 95 m | -21 / -22 / -21 m |
| 4 | exit/slight_right hw（ランプ） | 896 m（#3 通過後） | 300 m | -22 m |
| 5 | exit/slight_left hw | 617 m（#4 通過後） | 294 m | -22 m |
| 6 | fork/slight_left hw | 967 m | 300 m | -20 m |
| 7 | exit/slight_left hw | 1000 m | 288 m | -24 m |
| 8 | fork/slight_left hw | 991 m | 296 m | -21 m |
| 9 | exit/slight_left hw | 999 m | 300 m | -27 m |
| 10 | fork/slight_left hw | 648 m（#9 通過後） | 295 m | -25 m |
| 11 | fork/slight_right | —（#10 通過時に 62 m 先） | 62 m | -21 m |
| 12–14 | 一般道の右左折 | 296 / 296 / 297 m | 96 / 96 / 97 m | -21 / -22 / -22 m |
| 15 | destination | — | 52 m（#14 通過時） | ARRIVE（23 m） |

- **しきい値とのずれ**（しきい値を走って越えたときだけを数える。「次の案内になった時点ですでに内側」は除く）: 一般道は予告 0〜6 m・直前 0〜6 m 遅れ。高速は予告 0〜9 m・直前 0〜12 m 遅れ。ずれは画面なし ×16 の 1 フレーム（0.53 s）に進む距離以内（100 km/h で 15 m）。×1 なら 1 m 程度になるはず。
- 通過は -20〜-27 m（しきい値 20 m + 1 フレーム分）。
- `wide` では、出発直後の #1（出発地から 4 m）と、#2 から 25 m の #3（同じ交差点の連続）が「5 m 以内」で案内されない。winding では #9・#11・#12 が前の通過時点で直前の内側のため直前だけになった（表のとおり）。

### C. `D`（曲がり損ね → 経路外 → リルート → 到着）
`printf '30 D\n' > d30.txt; ./build-06/s660-nav --headless --preset city --speed 16 --max-sim-time 9000 --script d30.txt --record DIR --record-every 2`（ログ `reports/06-drive/city-d-events.log`）
```
route ready: 3.9 km, 415 s, 11 maneuvers
GUIDE imminent maneuver=#1 type=turn/left dist=98m t=16.53
DEVIATE maneuver=#2 type=turn/right how=straight-25 dist=151m detour=669m planned in 0.124s t=30.40
GUIDE pass maneuver=#1 type=turn/left dist=-23m t=32.53
GUIDE prenotice maneuver=#2 type=turn/right dist=120m t=34.13
GUIDE imminent maneuver=#2 type=turn/right dist=97m t=36.80
REROUTE reason=offroute t=55.47 off=55m          ← #2 で右折せず直進、30 m 超が 3 s
PANEL close maneuver=#2 t=55.47
route ready: 3.4 km, 349 s, 9 maneuvers          ← 現在地・方位 1°（北）から
GUIDE prenotice maneuver=#1 type=turn/right dist=229m t=55.47
...（新しい経路の案内 7 回）
ARRIVE t=379.73 dist_to_dest=24.9m
```
- #1 は D を押した時点で 40 m 先（制動距離内）なので、その次の #2（右折）を曲がり損ねた。「真っすぐ 400/250 m」の 2 つは、計画経路と分かれる位置が条件に合わず不採用、「+25°」の候補（同じ道を直進して北へ）を採用。曲がり損ねた #2 の通過イベントは出ない。
- PNG（`reports/06-drive/`、Read で目視確認）:
  - `deviate-1-at-turn.png`: 右折地点。拡大パネルに「0m」と右折の矢印、自車は交差点。
  - `deviate-2-missed.png`: 拡大パネルの中で、自車が経路（右へ曲がる）から外れて北へ直進している。
  - `deviate-3-rerouting.png`: 左上に「探索中」、拡大パネルは閉じ、自車は経路の西側の並行する道。
  - `deviate-4-new-route.png`: 新しい経路（北へ進んで右折）。情報帯「230m」・拡大パネル「国道56号」。
- **toll（高速）**: `1200 D` → 72 km 先の `exit/slight_left hw`（JCT の分岐）を選び、`how=straight`（本線をそのまま直進。25 km 先の IC まで）。分岐で本線に残る → `REROUTE reason=offroute t=4149 off=116m` → 87.1 km の新しい経路 → `ARRIVE t=8270`（ログ `toll-d-events.log`。このログだけは「探索中に時刻を止める」変更の前のビルド）。最初は、分岐がゆるやかに分かれる（424 m 先でやっと 25 m 離れる）ため候補が全部不採用で `synthetic` になっていたので、ランプ・分岐・緩い右左折では 700 m まで許すようにした。
- **wide**: `200 D` → 2.4 km 先の #5 右折を `how=straight` で直進 → `REROUTE` → 6.1 km の新しい経路 → 到着（t=922）。

### D. カーブ・右左折の手前の減速（`NAV_DRIVE_LOG=1`）
右左折（city #5、左折、制限 45 km/h）:
```
t=181.3 speed=45.0km/h target=45.0km/h limit=45km/h next=#5 next_maneuver_dist=79m
t=183.5 speed=45.0km/h target=45.0km/h limit=45km/h next=#5 next_maneuver_dist=52m
t=185.1 speed=38.9km/h target=38.4km/h limit=45km/h next=#5 next_maneuver_dist=33m
t=187.2 speed=23.4km/h target=22.8km/h limit=45km/h next=#5 next_maneuver_dist=14m
t=189.3 speed=19.5km/h target=19.5km/h limit=45km/h next=#5 next_maneuver_dist=2m
t=191.5 speed=24.9km/h target=32.6km/h limit=40km/h next=#5 next_maneuver_dist=0m
t=193.1 speed=33.4km/h target=33.5km/h limit=40km/h next=#6 next_maneuver_dist=607m
t=195.2 speed=40.0km/h target=40.0km/h limit=40km/h next=#6 next_maneuver_dist=585m
```
山道のヘアピン（winding、県道、制限 55 km/h、次の maneuver は 6.7 km 先。カーブだけで減速）:
```
t=3305.1 speed=50.8 target=54.2 limit=55
t=3306.1 speed=47.0 target=46.5 limit=55
t=3307.2 speed=39.3 target=38.7 limit=55     ← 約 2 m/s² で減速
t=3308.3 speed=31.5 target=31.0 limit=55
t=3309.3 speed=26.1 target=26.0 limit=55
t=3310.4 speed=22.2 target=22.1 limit=55
t=3311.5 speed=19.9 target=19.9 limit=55     ← ヘアピン（R ≈ 12 m）
t=3313.1 speed=23.0 target=23.3 limit=55     ← 約 1.5 m/s² で加速
t=3315.2 speed=29.7 target=30.5 limit=55
t=3318.4 speed=46.9 target=55.0 limit=55
```
- winding の山間部（t=2800〜3900）の平均は 38.9 km/h（制限 55 km/h）。走行全体の 20%（6149 サンプル中 1228）で、maneuver から 150 m 以上離れた場所で制限より 10 km/h 以上遅い（カーブでの減速）。
- 高速（toll の t=700〜4000）は 70〜100 km/h（本線のカーブは R が大きく、ほぼ減速しない）。ランプ（制限 25〜35 km/h、Valhalla の推定）では遅い。

### E. 拡大パネル（`approaching`）
`PANEL open/close` のログで、案内 maneuver ごとに開き、通過（+20 m）で閉じる（次の maneuver がすでに予告の距離内なら、閉じずに次の maneuver に切り替わる）。open / close の回数: city 9 / 4、wide 8 / 5、toll 14 / 9、winding 27 / 19（open の多い分は「開いたまま次へ切り替え」と到着時の close）。リルート判定（経路外 3 s）で閉じる（C のログ）。

### F. 一時停止
`40 P / 46 S / 52 P` のスクリプトで、一時停止中のスクリーンショット `reports/06-drive/paused.png` の情報帯が「0 km/h」、右上に「停止中」。再開すると停止前の速度（30 km/h）から続く。

### G. ASan / UBSan（`meson setup build-06-asan -Db_sanitize=address,undefined -Db_lundef=false && ninja -C build-06-asan -j2`）
`./build-06-asan/s660-nav --headless --preset city --speed 16 --max-sim-time 9000 --script d30.txt --record DIR --record-every 60` → 終了コード 0、AddressSanitizer / LeakSanitizer / `runtime error` は 0 件。`DEVIATE`（同期の迂回探索）→ `REROUTE` → 新しい経路 → `ARRIVE t=379.73` まで。イベントの時刻は通常ビルドと完全に一致（`city-d-asan-events.log` と `city-d-events.log` が同一）。実時間 28 s、最大 RSS 434 MB。

## 3. 未完了の点・既知の問題
- **画面なしで探索中にシミュレーション時刻を止めるようにした**（§1 App）。画面なしでは「探索は一瞬で終わる」扱いになる。実時間の画面ありモードは変えていない（探索中も車は走る。リルートの探索 0.1 s 程度の間に進んだ分は、DummyGnss と RouteTracker が新しい経路の上で今の位置を探すので問題ない）。
- 高速の分岐・ランプを曲がり損ねたとき、本線とランプがゆっくり分かれるので、経路から 30 m 離れる前に「通過」のイベントが出ることがある（toll の D で確認。その後リルートは正しく起きる）。
- 同じ交差点で maneuver が連続する（間隔 < 約 25 m）と、後ろの maneuver は案内しない（5 m ルール）。Valhalla が 1 つの交差点を 2 つの maneuver に分けることがある（wide の #3）。
- `D` の迂回探索は、App の 2 つ目の `ValhallaRouter` をメインスレッドで同期的に呼ぶ（0.02〜0.12 s、画面ありでは 1 フレームが少し引っかかる）。Valhalla のログの設定（`midgard::logging::Configure`、グローバル）を初回の探索で 2 つの actor が別々のスレッドから呼ぶ可能性がある（ログは止めてあるので実害は無いはず。ASan では何も出ない。TSan は試していない）。
- 迂回路が届いた後の経路の末端（直進の迂回路の終わり）までに経路外判定が起きない場合は、末端で停止して待つ。今回の検証では起きていない。
- 到着後: RouteTracker は「到着」の状態を保ち（`active()` は true のまま。Ui の到着表示のため）、イベントを出さない。DummyGnss は経路の終点で止まる。
- `--gnss-noise` は起動オプションにしていない（`args.hpp` は担当範囲外）。環境変数 `NAV_GNSS_NOISE=<σ m>` で使える（ノイズありでの検証はしていない）。
- 方位の制約は `heading_tolerance: 45`（05 の実装）。

## 4. マスターに判断してほしいこと
1. **画面なしモードで探索中にシミュレーション時刻を止める変更**（`App::run()` の `clock.advance_fixed()` の条件。最大 30 s の実時間まで）。再現性のため（ASan で `--script` の時刻がずれて D が効かなかった）。このままでよいか。
2. 通過直後の予告を 1.5 s 遅らせる（SE が重ならないように）・5 m 以内に迫った maneuver は案内しない、という 2 つの追加ルール（§1 RouteTracker）。
3. 目的地は予告・直前の SE を出す（拡大パネルは開かない）。到着の SE は別にある。目的地の予告・直前を出さないほうがよければ `is_guided()` から外すだけ。
4. `args.hpp` に `--gnss-noise M` を足すなら、`gnss.set_noise(M)` を呼ぶだけ（いまは環境変数）。`NAV_DRIVE_LOG` も同様。
5. `TrackState` に `off_route_m`・`rerouting` を足した。Ui（07）で「経路外」「探索中」の表示に使える。

## 5. 後続のタスクが知っておくべきこと
### ビルドと実行
```sh
cd nav
meson setup build-06 && ninja -C build-06 -j2
NAV_DRIVE_LOG=1 ./build-06/s660-nav --headless --preset city --speed 16 --max-sim-time 9000 [--script s.txt]
python3 reports/06-drive/guide-table.py LOG     # 案内イベントの表（maneuver ごと）
meson setup build-06-asan -Db_sanitize=address,undefined -Db_lundef=false && ninja -C build-06-asan -j2
```
- 所要時間（×16、画面なし、並列実行時）: city 29 s、wide 71 s、toll 2.5 分、winding 4.8 分。ASan の city は 28 s（RSS 434 MB）。
- 画面なしでは探索中に時刻が止まるので、同じ入力なら毎回同じ時刻にイベントが出る。

### API
- `DummyGnss`: `set_route(const Route&)`（**引数が Route に変わった**）、`divert(Detour)`、`set_paused(bool)`、`set_noise(σ)`、`sample(t)`、`distance_along()`、`is_diverted()`、`target_speed()`・`limit_speed()`（ログ用）、`at_end()`。定数 `accel_mps2 = 1.5`、`decel_mps2 = 2.0`、`lat_acc_mps2 = 2.5`。
- `plan_detour(Router&, const Route&, along, speed, SearchOptions) -> optional<DetourPlan>`（`dummy-gnss.hpp`）。Router を同期的に何回か（最大 6 回）呼ぶ。
- `RouteTracker`: `set_route(Route)`、`update(fix, t, events) -> TrackState`、`active()`。定数（`off_dist_m` 30、`off_time_s` 3、`reroute_retry` 15、`arrive_m` 25、`pass_m` 20、`pass_gap_s` 1.5、`skip_m` 5、`prenotice_m(hw)`・`imminent_m(hw)`）は public。
- `TrackState::next_maneuver` は**次の案内対象の** maneuver（continue / becomes は飛ばす）。`dist_to_next_m` もその maneuver まで。Ui の矢印・拡大パネルはこれを使えばよい。
- `GuidanceEvent::dist_m`: イベントが出たときの maneuver までの距離（到着では目的地までの直線距離、リルートでは経路からの距離）。
- `is_guided(const Maneuver&)`（`nav-types.hpp`）: 案内対象かどうか。Ui で使うときも同じ判定にすると揃う。
