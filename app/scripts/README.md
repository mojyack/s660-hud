# nav データパイプライン

地図データを OSM の生 PBF から、ナビが使う成果物（経路探索タイル・地図描画タイル）まで
変換する手順。すべての生成物は `nav/data/` 以下に置き、git には入れない。

入力の PBF を差し替え、対応する領域ファイル（`scripts/regions/<name>.geojson`）を足すだけで
別の地域・日本全域に広げられるように作ってある。

## 全体の流れ

```
[1] ダウンロード        japan-latest.osm.pbf        (Geofabrik 日本全域, 約 2.6GB)
        |
[2] 領域の切り出し      shikoku.osm.pbf             (osmium extract, 四国)
        |
        +--> [3] 経路探索タイル  data/valhalla/      (Valhalla, 後続タスク)
        |
        +--> [4] 地図描画タイル  data/tiles/         (自前の変換ツール, 後続タスク)
```

## [1] ダウンロード

Geofabrik の日本全域 PBF を `nav/data/src/japan-latest.osm.pbf` に置く。

```sh
mkdir -p nav/data/src
curl -C - -L -o nav/data/src/japan-latest.osm.pbf \
    https://download.geofabrik.de/asia/japan/japan-latest.osm.pbf
```

`curl -C -` で中断からの再開ができる。

## [2] 領域の切り出し（このタスクの範囲）

`osmium extract` で四国を切り出す。osmium-tool は pacman に無いのでソースからビルドする。

```sh
# osmium-tool をビルド（済みなら何もしない）
sh nav/scripts/build-osmium.sh
# バイナリ: nav/third_party/osmium-tool/build/osmium

# 四国を切り出す
sh nav/scripts/extract-region.sh \
    nav/data/src/japan-latest.osm.pbf shikoku nav/data/shikoku.osm.pbf
```

- 領域の定義: `nav/scripts/regions/shikoku.geojson`（四国4県を囲むポリゴン。本州側・九州側を
  極力含まない。瀬戸内の島・橋の取り付け部は含まれてよい）。
- strategy は `smart`（既定）。関係・参照が境界で壊れないように、参照されるノード/ウェイを含める。
- 引数を `japan` にすると切り出さず、入力 PBF をそのまま出力にリンクする
  （日本全域で後続の生成を試すとき用）。
- 再実行すると、出力が入力・領域ファイルより新しければスキップする。`FORCE=1` で強制再生成。

出力: `nav/data/shikoku.osm.pbf`。

## [3] 経路探索タイル（後続タスク: Valhalla）

（Valhalla のフォークで `data/shikoku.osm.pbf` からタイルを生成する手順を後で追記）

## [4] 地図描画タイル（後続タスク: 自前の変換ツール）

（libosmium ベースの変換ツールで `data/shikoku.osm.pbf` から描画用タイルを生成する手順を後で追記）
