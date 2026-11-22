# β1 判断記録（マスターAgent）

マスタープロンプト §2 に無いことを決めたときに、理由と一緒に記録する。

| # | 日時 | 決定 | 理由 |
|---|---|---|---|
| 1 | 2026-11-22 19:10 | 8GB のスワップファイル `/swapfile` を作成して有効化（fstab には書いていない。再起動で外れる） | Valhalla のビルドとタイル生成での OOM を避けるため（§4-2） |
| 2 | 2026-11-22 19:10 | `osmium-tool` は pacman に無いので `nav/third_party/` にソースからビルドする | Arch Linux ARM のリポジトリに無い |
| 3 | 2026-11-22 19:10 | Valhalla のフォークは「upstream の commit を固定 + `nav/valhalla/patches/` のパッチ」で管理し、`nav/valhalla/build.sh` で取得・ビルドする。submod は使わない | Valhalla は git submodule（third_party）を再帰的に持ち、submod では取得できない。変更点がパッチで一覧できる |
| 4 | 2026-11-22 19:10 | 投影は Web メルカトル（球面）。アプリ内の受け渡しは WGS84 緯度経度、投影は `src/map/projection.hpp` に集約 | 地図タイル・経路・自車の描画で同じ変換を使うため |
| 5 | 2026-11-22 19:10 | テキストは SDL3_ttf（既存 HUD と同じ）を使う | β1 ではサブセット化不要（§2-8）。将来 FreeType 直接に替えるときは描画層だけ差し替える |
