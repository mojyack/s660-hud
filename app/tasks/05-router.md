# タスク 05-router: 四国の Valhalla タイルと Router の組み込み、デモルート

まず `nav/tasks/00-common.md`（共通ルール）とマスタープロンプト §2-3・§2-4・§5 を読むこと。次に、前のタスクの報告を読むこと:
- `nav/reports/02-valhalla.md`（Valhalla のビルド、パラメータ、アプリからのリンク方法、階層化の対処。**特に §3・§5・§7**）
- `nav/reports/03-skeleton.md`（アプリの構造、`Router` インターフェース、メインループ）
- `nav/reports/04-maptile.md`（地図の組み込み。04 が meson.build と app.cpp を変えている）
- `nav/reports/01-data.md`（デモルートの地点の候補）

## 目的
1. 四国全体の Valhalla タイルを作る。
2. libvalhalla を使う `ValhallaRouter` を作り、アプリのスタブ（`StubRouter`）と置き換える。
3. 4 つのデモルート（`--preset`）の座標を決め、3 つの探索条件それぞれで経路が変わることを示す。

## 担当範囲
- `nav/data/valhalla/`（生成物）
- `nav/src/router.hpp`・`router.cpp`、新規の `nav/src/valhalla_router.hpp/.cpp`、`nav/src/presets.hpp`、`nav/src/nav_types.hpp`（Route・Maneuver に項目を足す場合。既存の項目は消さない）
- `nav/meson.build`（libvalhalla の依存の追加だけ）、`nav/src/app.cpp`・`args.hpp`（Router の生成、探索条件の受け渡し、探索の失敗の表示に関係する部分だけ）
- `nav/valhalla/`（係数の調整が必要な場合だけ。パッチを作り直したら `valhalla/patches/` を更新）
- `nav/tools/routecmp/`（任意: 探索条件の比較用のコマンドラインツール）
- ビルドディレクトリ `nav/build-05/`
- `nav/reports/05-router.md`、`nav/reports/05-router/`（スクリーンショット）
- `DummyGnss`・`RouteTracker`・`Ui`・`src/map/` は次以降のタスクの担当なので、必要最小限の変更に留める（変えたら報告に書く）。

## やること
### A. 四国のタイル
- `nav/valhalla/build-tiles.sh data/shikoku.osm.pbf data/valhalla` を実行する。**他の重い処理と同時に走らせない**（メモリ。前回、同時実行でメモリが足りなくなった）。`CONCURRENCY=2` から。所要時間・ピークメモリ・`tiles.tar` のサイズを報告に書く。
- admin DB は作らない（02 の報告どおり、左側通行は正しく入る。`use_admin_db` を false にしない）。

### B. ValhallaRouter
- `Router::solve(const RouteRequest&) -> Route` を実装する。ワーカースレッドから呼ばれる。`valhalla::tyr::actor_t` は Router の中で 1 つ作って使い回す（初回は遅延初期化でよい）。Valhalla のログは stderr に出すか止める（stdout を汚さない）。
- 設定は `data/valhalla/valhalla.json`（`--data` からの相対）。
- リクエスト: `costing: auto`、`language: ja-JP`、`units: kilometers`。探索条件:
  - 有料道路を使わない → `exclude_tolls: true`（使う → 何も付けない）
  - ワインディング → `winding_factor: 1`（強さは調整してよい）。長距離でも効くように `disable_hierarchy_pruning: true` を付ける（02 §5）。探索時間を測り、遅すぎる（数秒以上）なら代わりに `hierarchy_limits` を緩める方法にする
  - 広い道 → `wide_factor: 1`
  - 3 つは独立にオン・オフできること
- リルートでは、現在の進行方向を `heading` / `heading_tolerance` で出発地に与え、逆走して U ターンするような経路を避ける。
- 応答の変換: 形状（polyline6 をデコード）、maneuver 列（種類・左右・形状上のインデックス・距離・道路名（`street_names`、ref と名前が混ざるので名前を優先）・方面（`sign` の `exit_toward` / `exit_branch` など）・交差点名（`sign` の junction name があれば）・高速道路かどうか（`highway` フラグ、または区間の道路種別））、全体の距離・時間。先頭は `ManeuverType::start`、最後は `destination`（03 の報告の前提）。日本語の案内文（`instruction`）も保持しておくと UI で使える。
- **区間ごとの速度**: ダミーGNSS が制限速度程度で走るために、形状の各点（または区間）の目安の速度が要る。maneuver ごとの `length / time` か、`trace_attributes`（`edge.speed`・`edge.speed_limit`・`edge.road_class`）を使う。`Route` に `std::vector<float> speed_mps`（形状の点ごと）などとして入れる。
- 探索に失敗したとき（経路なし、タイル外など）は、`Route` にエラーを入れてログに出し、画面にも短く表示する（「経路が見つかりません」）。落ちないこと。
- 探索時間をログに出す（`route #N: 12.3km 845s, solved in 0.17s`）。

### C. デモルート（`src/presets.hpp`）
01 の報告の候補から選ぶ（オンラインのジオコーダは使わない。ユーザーの自宅などの個人的な場所は使わない）:
- `city`: 松山市駅 → 道後温泉（市街地の右左折が多い）
- `toll`: 松山市内 → 高知市内（有料あり / なしで経路が変わる）
- `winding`: ワインディング優先で経路が変わる 2 点（西条市・久万高原町周辺の山間部など）
- `wide`: 市街地で、広い道優先にすると細い道を避けて経路が変わる 2 点
- プリセットごとに既定の探索条件を持たせてよい（例: `winding` はワインディング オンで始まる）。

### D. 経路が変わることの証明（マスタープロンプト §5 完了条件 2）
- 各プリセットで、条件のオン・オフの組み合わせ（少なくとも該当する条件のオン / オフ）で探索し、距離・時間・有料の有無・経路の違い（形状が一致しない区間の長さなど）を表にして報告に書く。比較用のツール（`nav/tools/routecmp/` か、アプリの `--route-only` のようなオプション）を作ってよい。
- 同じ場所を写したスクリーンショット（地図の上に経路。ノースアップで経路全体が入る縮尺）を、条件ごとに `reports/05-router/` に出力し、Read ツールで開いて確認する。経路全体を 1 枚に収める表示（例: `--overview` オプションで、経路の外接矩形に合わせた縮尺のノースアップ）が無ければ作ってよい（App の描画に関係する最小限の変更）。
- 長距離（`toll`、100km 以上）でワインディング・広い道が効くかも確かめる。効かなければ原因を調べ、対処するか、報告に書く。

### E. 走行の確認
- `./build-05/s660-nav --headless --preset <各プリセット> --speed 16 --max-sim-time 7200` で、4 つすべてが探索 → 走行 → 到着まで落ちずに走ること（DummyGnss・RouteTracker はスタブのままでよい）。
- `--script` で `1`・`2`・`3` を送り、再探索されて経路が変わること。

## 完了条件
A〜E が通り、報告 `nav/reports/05-router.md` を書いた（タイル生成の時間とメモリ、探索時間（短距離・長距離・各条件）、プロセスのメモリ、プリセットの座標と根拠、条件ごとの比較表、後続タスク向けの `Route` の中身の説明）。

## 追記（マスター）
- `nav/meson.build` の `default_options` に `buildtype=debugoptimized` を足す（マスターの決定。04 の報告 §4）。
- 04 の組み込みでは、ビルドの既定が debug だと地図描画が遅い。性能を見るときは `build-05`（debugoptimized）で見ること。
