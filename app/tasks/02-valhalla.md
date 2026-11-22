# タスク 02-valhalla: Valhalla のフォーク・ビルド・AutoCost の拡張

まず `nav/tasks/00-common.md`（共通ルール）とマスタープロンプト §2-3・§2-4・§4-2 を読むこと。

## 目的
Valhalla をソースからビルドし、ライブラリ（libvalhalla）としてアプリに組み込めるようにする。あわせてタイル生成用のツール（`valhalla_build_config`、`valhalla_build_tiles` など）も使えるようにする。AutoCost に 2 つの探索条件を追加する。

## 方針（マスターの決定）
- **フォークの管理方法**: upstream（https://github.com/valhalla/valhalla ）の master の最新 commit を 1 つ選んで固定し、`--recursive` で clone する（Valhalla は git submodule を持つので、submod ツールではなくスクリプトで取得する）。自分の変更は **パッチファイル** `nav/valhalla/patches/NNNN-*.patch`（`git format-patch` か `git diff` 形式）で管理する。
- 取得・パッチ適用・ビルド・インストールを行うスクリプト `nav/valhalla/build.sh` を作る。固定する commit は `nav/valhalla/UPSTREAM_COMMIT` に書く。
  - ソース: `nav/third_party/valhalla/`、ビルド: `nav/third_party/valhalla/build/`、インストール先: `nav/third_party/prefix/`（`CMAKE_INSTALL_PREFIX`）。
  - CMake: Release（`-O2`）、テストは無効でよい（ビルド時間を減らすため）。data tools（タイル生成）は有効、Python バインディング・HTTP サービス（prime_server）は無効。`ENABLE_SINGLE_FILES_WERROR` などで落ちるなら無効化する。
  - **`-j2` か `-j3` でビルドする（OOM 注意）**。ビルドログは `nav/logs/valhalla-build.log`。ビルドは 1 時間以上かかる可能性がある。
- 足りないパッケージは pacman で入れる。

## AutoCost の拡張（§2-4）
`src/sif/autocost.cc`（と必要ならヘッダ・`costing_options` の protobuf 定義・パラメータ解析）に、次の 2 つのパラメータを追加する。JSON リクエストの `costing_options.auto.winding_factor` / `wide_factor`（0〜1、既定 0）で指定できること:
1. **`winding_factor`**: `DirectedEdge::curvature()`（0〜15）が高いエッジのコストを下げる。例: `factor = 1 - winding_factor * k * curvature/15` を、エッジのコスト（秒）に掛ける。k は 0.5 程度から始め、極端な遠回りにならない値を選ぶ。curvature が低い（直線的な）道を相対的に高くする形でもよい。
2. **`wide_factor`**: `lanecount() >= 2` を優遇し、低い道路種別（`classification()` が `kTertiary` 以下、`kResidential`・`kServiceOther` など）と 1 車線を減点する。
- 有料道路は標準の `use_tolls` / `exclude_tolls` を使う（変更不要。動作することだけ確認）。
- 実装の詳細（係数）は自分で決め、根拠を報告に書く。`curvature` がタイルに入っていない（すべて 0）といった可能性があるので、実データで値の分布を確認すること。
- 長距離の探索では、Valhalla の階層化（hierarchy limits）で下位道路に降りなくなり、ワインディングが効かない可能性がある。これを確かめ、必要なら対処方法を報告に書く（例: `hierarchy_limits` の調整、`shortest` 以外のオプションなど）。

## 検証
- 四国のタイルは後のタスクで作る。このタスクでは **小さな地域のタイル** で確かめる: `nav/data/shikoku.osm.pbf` がタスク 01 によってできていれば、それを `osmium extract`（タスク 01 が `nav/third_party/osmium-tool/` にビルドする）で松山市周辺だけ切り出したものでよい。まだ無ければ、Geofabrik の小さな地域を別途ダウンロードするか、待ってもよい。小さなタイルは `nav/data/valhalla-test/` に置く。**四国全体のタイル生成はこのタスクではやらない**（後のタスクの担当）。
- `valhalla_service`（または `valhalla_run_route`）か、小さな C++ テストプログラム（`nav/valhalla/test/`）で、松山市内の 2 点の経路を `winding_factor` / `wide_factor` / `use_tolls` の有無で探索し、経路（距離・時間）が変わるか確認する。小さな地域で変わらなくても、コードが値を受け取ってコストに反映されていることを示す（例: 同じ経路でも所要コストが変わる）。
- **アプリへの組み込み方法を確認する**: インストール先の `lib/pkgconfig/libvalhalla.pc`（あれば）や、ヘッダ・ライブラリの場所。C++ から `valhalla::tyr::actor_t` を使って JSON のリクエストで route を呼ぶ最小のプログラムを `nav/valhalla/test/` に作り、meson か cmake でビルドして動かす。アプリ（meson、C++23）から使うときに必要なコンパイルオプション・リンクするライブラリを報告に書く。
- `valhalla_build_config` で作る設定ファイルのテンプレートを `nav/valhalla/valhalla.json.in` などとして残し、タイル生成用のスクリプト `nav/valhalla/build-tiles.sh <input.pbf> <outdir>` を作る（四国全体での実行はしなくてよい。小さな地域で動作確認する。タイルは tar にまとめる方式 `valhalla_build_extract` も確認する）。admin・timezone のデータベースは任意（無くても動くなら省いてよい。省いた場合の影響を報告に書く）。

## 担当範囲
- `nav/valhalla/`、`nav/third_party/valhalla/`、`nav/third_party/prefix/`、`nav/data/valhalla-test/`、`nav/logs/valhalla-*.log`、`nav/reports/02-valhalla.md`
- `nav/scripts/` は別タスクの担当なので触らない（読むのはよい）。

## 完了条件
- `nav/valhalla/build.sh` で、何も無い状態から取得・パッチ適用・ビルド・インストールが再現できる（実際に一度通っていること）。
- 2 つのパラメータの実装がパッチとして `nav/valhalla/patches/` にあり、ビルド済みのライブラリに入っている。
- 小さな地域でタイル生成と route が動き、パラメータの効果を確認した。
- 報告 `nav/reports/02-valhalla.md` を書いた（ビルド時間・ピークメモリ・アプリからのリンク方法・パラメータの設計を含む）。
