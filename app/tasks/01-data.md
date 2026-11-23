# タスク 01-data: 地図データのパイプライン（ダウンロード → 四国の切り出し）

まず `nav/tasks/00-common.md`（共通ルール）とマスタープロンプト §2-2 を読むこと。

## 目的
Geofabrik の日本全域 PBF から四国を切り出し、以降のタイル生成に使える `nav/data/shikoku.osm.pbf` を作る。入力の PBF を差し替えるだけで日本全域に広げられる、再現可能なスクリプトにする。

## 現状
- マスターが `nav/data/src/japan-latest.osm.pbf` のダウンロードを curl でバックグラウンド実行中（約 2.6GB）。完了しているか確認すること（`pgrep -f japan-latest` で curl が動いていないこと、`osmium fileinfo` または libosmium で読めること）。動いている間は待つ（`sleep 60` を繰り返してよい）。途中で止まっていたら `curl -C -` で再開してよい。
- `osmium-tool` は pacman に無い。**ソースからビルドする**（https://github.com/osmcode/osmium-tool 、最新リリースのタグ。libosmium・protozero・boost は pacman で入っている。足りない依存は pacman で入れる）。ソースとビルドは `nav/third_party/osmium-tool/` に置き、バイナリのパスをスクリプトから使う。ビルドは `-j2`。

## 担当範囲（書き換えてよい場所）
- `nav/scripts/`（新規作成）
- `nav/third_party/osmium-tool/`
- `nav/data/`（生成物）
- `nav/reports/01-data.md`

## やること
1. `nav/scripts/build-osmium.sh`: osmium-tool を取得・ビルドする（済みなら何もしない）。
2. `nav/scripts/extract-region.sh`: 入力 PBF と領域名を引数に取り、`osmium extract` で切り出す。四国は 4 県の範囲（ポリゴンか bbox。bbox なら本州側・九州側を極力含まない形に。瀬戸内の島や橋の取り付け部は含まれてもよい）。`--strategy=smart` か `complete_ways` を使い、道路が境界で切れても参照が壊れないようにする。領域の定義ファイルは `nav/scripts/regions/shikoku.geojson`（または .poly）として置く。`japan` を指定したら切り出さずにそのまま使えるようにする。
3. 出力: `nav/data/shikoku.osm.pbf`。`osmium fileinfo -e` の要約（ノード・ウェイ数、bbox）を報告に書く。
4. `nav/scripts/README.md`（短くてよい）: パイプラインの手順。後で Valhalla タイル・地図タイルの生成が追記される前提で、全体の流れの章立てだけ用意する。
5. ついでに、デモルート用の地点の候補を四国の PBF から探して報告に書く（`osmium tags-filter` + `osmium export` などで、名前と座標を抽出）:
   - 松山市駅（伊予鉄道）、道後温泉（駅または本館）
   - 松山市内の地点と高知市内の地点（例: 高知駅、はりまや橋）
   - 西条市・久万高原町周辺の山間部の地点（例: 道の駅、役場、駅）
   - 松山市内の主要交差点・駅など
   座標は小数 6 桁。

## 完了条件
- `nav/data/shikoku.osm.pbf` が存在し、osmium で読める。
- スクリプトを再実行しても壊れない（済みの工程は飛ばすか、上書きする）。
- 報告 `nav/reports/01-data.md` を書いた。
