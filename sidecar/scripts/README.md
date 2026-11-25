# nav データパイプライン

地図データを OSM の生 PBF から、ナビが使う成果物（経路探索タイル・地図描画タイル）まで
変換する手順。すべての生成物は `sidecar/data/` 以下に置き、git には入れない。

入力の PBF を差し替え、対応する領域ファイル（`scripts/regions/<name>.geojson`）を足すだけで
別の地域・日本全域に広げられるように作ってある。

## 全体の流れ

```
[1] ダウンロード        japan-latest.osm.pbf        (Geofabrik 日本全域, 約 2.6GB)
        |
[2] 領域の切り出し      shikoku.osm.pbf             (osmium extract, 四国)
        |
        +--> [3] 経路探索タイル  data/valhalla/      (Valhalla)
        |
        +--> [4] 地図描画タイル  data/map/*.nmap     (自前の変換ツール)
```

## [1] ダウンロード

Geofabrik の日本全域 PBF を `sidecar/data/src/japan-latest.osm.pbf` に置く。

```sh
mkdir -p sidecar/data/src
curl -C - -L -o sidecar/data/src/japan-latest.osm.pbf \
    https://download.geofabrik.de/asia/japan/japan-latest.osm.pbf
```

`curl -C -` で中断からの再開ができる。

## [2] 領域の切り出し

`osmium extract` で四国を切り出す。osmium-tool は pacman に無いのでソースからビルドする。

```sh
# osmium-tool をビルド（済みなら何もしない）
sh sidecar/scripts/build-osmium.sh
# バイナリ: sidecar/third_party/osmium-tool/build/osmium

# 四国を切り出す
sh sidecar/scripts/extract-region.sh \
    sidecar/data/src/japan-latest.osm.pbf shikoku sidecar/data/shikoku.osm.pbf
```

- 領域の定義: `sidecar/scripts/regions/shikoku.geojson`（四国4県を囲むポリゴン。海峡の中を通して
  本州・九州の本土を含まない。瀬戸内の島、しまなみ海道の島（向島まで）、瀬戸大橋の島、小豆島、
  淡路島は大鳴門橋のたもとだけ含む）。
- strategy は `smart`（既定）。ウェイは境界をまたいでも全ノードを含める。multipolygon の補完は
  描画に使うキー（landuse, natural, water, ...）を持つものだけに絞る（`SMART_TAGS` で変更、
  空にすると osmium の既定＝全部）。絞らないと「本州」(place=island) や「瀬戸内海」(place=sea)
  の巨大なリレーションで 50 万ノードほど余計に入る。
- 出力は一時ファイルに書いてから rename する（読み込み中のツールや中断で壊れない）。
- 所要時間: 日本全域 → 四国で約 2 分 40 秒、最大 RSS 約 4GB（Pi 5）。
- 引数を `japan` にすると切り出さず、入力 PBF をそのまま出力にリンクする
  （日本全域で後続の生成を試すとき用）。
- 再実行すると、出力が入力・領域ファイルより新しければスキップする。`FORCE=1` で強制再生成。

出力: `sidecar/data/shikoku.osm.pbf`。

### デモ用の地点を探す

```sh
sh sidecar/scripts/find-pois.sh            # 既定の入力: sidecar/data/shikoku.osm.pbf
```

駅・役場・温泉・道の駅・IC・名前付きの信号交差点を `sidecar/data/pois.geojson` に書き出し、
デモルートの候補（名前と座標）を表示する（`pick-pois.py`）。オフラインで動く。

## [3] 経路探索タイル（Valhalla）

前提: `sidecar/valhalla/build.sh` で Valhalla のフォークをビルド済み（約 32 分。`third_party/prefix/bin/valhalla_build_tiles` ができる）。

```sh
CONCURRENCY=2 sh sidecar/valhalla/build-tiles.sh sidecar/data/shikoku.osm.pbf sidecar/data/valhalla
```

- 出力: `data/valhalla/valhalla.json`（`valhalla/valhalla.json.in` から生成）、`tiles/`、`tiles.tar`（アプリはこちらを mmap する）、`build-tiles-time.log`。
- 四国: **1 分 38 秒、最大 RSS 673 MB、`tiles.tar` 152 MiB**（221 タイル）。
- 道路の既定速度は日本向けの `valhalla/default-speeds-japan.json`（環境変数 `DEFAULT_SPEEDS` で差し替え）。maxspeed タグがあればタグを優先する（パッチ 0004）。
- admin / timezone の DB は作らない。`use_admin_db: true` のまま DB が無いと全ノードが左側通行になり、日本では正しい（**false にしないこと**）。
- `service_limits.max_distance_disable_hierarchy_culling` を 300 km にしてある（ワインディング優先で `disable_hierarchy_pruning` を使うため。四国内は収まる）。
- Valhalla のビルドと同時に走らせない（メモリ）。日本全域ではおよそ 20 倍の時間・メモリになる見込みで、`CONCURRENCY` を下げる。

## [4] 地図描画タイル（自前の変換ツール `tools/maptile`）

```sh
sh sidecar/scripts/build-maptiles.sh                                  # data/shikoku.osm.pbf -> data/map/shikoku.nmap
sh sidecar/scripts/build-maptiles.sh sidecar/data/foo.osm.pbf foo         # 別の範囲 -> data/map/foo.nmap
FORCE=1 sh sidecar/scripts/build-maptiles.sh                          # 強制的に作り直す
```

1. `tools/maptile` をビルド（meson、libosmium + GDAL）
2. 初回だけ海のポリゴン（osmdata.openstreetmap.de の `water-polygons-split-4326`、約 900 MB の zip）を `data/water/dl/` にダウンロード
3. 入力 PBF のヘッダの bbox で海のポリゴンを切り出す（`ogr2ogr` → `data/water/<name>-water.shp`）
4. `maptile` で `.nmap` を生成（一時ファイルに書いてから rename）

- 四国: **約 20 秒、最大 RSS 414 MiB、`shikoku.nmap` 73 MiB**（ラベル 9,059 個。ログは `var/logs/maptile-<name>.log`）。
- 形式は `src/nav/map/FORMAT.md`。ズーム 6 レベル（0–4 / 4–6.5 / 6.5–10 / 10–30 / 30–120 / 120– m/px）、座標は Web メルカトルで事前に投影・簡略化・量子化。
- 日本全域: 変換ツールは全地物をメモリに持つので数 GB になる見込み。ノード位置は `INDEX=sparse_file_array,data/map/nodes.idx` でディスクに逃がせる。8 GB に収まるかは未確認。
- 確認: `tools/mapview/build/mapview --map data/map/shikoku.nmap --center 33.836,132.763 --mpp 3 --out out.png`

## [5] 取締り地点（オービスガイド）

オービス・N システム・ネズミ捕り・検問などの地点を、オービスガイドのアプリ（`com.pasoya.orbis.free`）の
APK に同梱されたデータから作る。**運営者の許可は「再配布しない」条件付き**なので、APK と TSV は git に入れない
（`~/build/s660-mapdata/` など、リポジトリの外に置く）。

```sh
D=~/build/s660-mapdata/orbis-guide
sh sidecar/scripts/fetch-orbis-apk.sh $D/orbis-guide.apk          # APKPure から最新版を取得
python3 sidecar/scripts/orbis-tsv.py $D/orbis-guide.apk $D/orbis.tsv
```

- 出力の列と値の意味は `orbis-tsv.py` の先頭のコメント。1 行 = 1 地点（2.6.9 で 15,071 地点。うちオービス 334・移動式 2,589）。
- APK の `assets/tsv/*.tsv` の各行は「base64 → 1 バイトずつ XOR 7」で難読化されている（アプリの `k8.a0.e`）。
  アプリの更新で形式が変わると、`orbis-tsv.py` の列数チェックで止まる。

## まとめ（四国、Pi 5）

| 段階 | 時間 | 最大メモリ | 出力 |
|---|---|---|---|
| [2] 切り出し | 2 分 40 秒 | 4.0 GB | 95 MB |
| [3] Valhalla タイル | 1 分 38 秒 | 673 MB | 152 MiB |
| [4] 地図タイル | 20 秒 | 414 MiB | 73 MiB |

## 日本全域（x86_64、32 GB、SSD）

**このホストでは、リポジトリのディスク（USB の SD アダプタ）の上で生成しないこと。** ランダムリードが不安定で、
PBF の解凍エラーや Valhalla の `NodeInfo index out of bounds` で落ちる。入力・バイナリを SSD 上の作業ディレクトリ
（例: `~/build/s660-mapdata`）へ `cp` し、そこで生成して、成果物を `cp` で `sidecar/data/` へ戻す（`cp` の順次読み書きは問題ない）。

```sh
W=~/build/s660-mapdata
# 入力は Geofabrik から直接 $W へ（.md5 で確認）。切り出しはしない
curl -fL -o $W/japan.osm.pbf https://download.geofabrik.de/asia/japan-latest.osm.pbf
# 地図タイル（海のポリゴンは data/water/japan-water.* を $W/water へコピー）
maptile --water $W/water/japan-water.shp --index sparse_file_array,$W/nodes.idx \
    --bbox 122.5607,20.08228,154.4709,45.815403 $W/japan.osm.pbf $W/map/japan.nmap
# Valhalla: valhalla.json.in を build-tiles.sh と同じ置換で $W/valhalla/valhalla.json にし（concurrency 4）
valhalla_build_tiles -c $W/valhalla/valhalla.json $W/japan.osm.pbf
valhalla_build_extract -c $W/valhalla/valhalla.json -v
```

| 段階 | 時間 | 最大メモリ | 出力 |
|---|---|---|---|
| 地図タイル | 3 分 7 秒 | 6.5 GB（ノード位置はファイル） | `japan.nmap` 1.85 GiB（レベル 0 が 1.25 GiB） |
| Valhalla タイル（4 スレッド） | 13 分 32 秒 | 20.6 GB | `tiles.tar` 3.4 GiB（1503 タイル、中間の `tiles/` は最大 13 GB） |

経路探索（x86_64、tiles.tar を mmap）: 東京→大阪 503 km 0.21 秒、青森→鹿児島 2071 km 0.18 秒、札幌→函館 0.09 秒、
有料なし 東京→大阪 0.23 秒。ワインディング優先は 300 km までしか階層の切り捨てを止めない（`max_distance_disable_hierarchy_culling`）。
