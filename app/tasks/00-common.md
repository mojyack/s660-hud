# ワーカー共通ルール（すべてのタスクで必ず守る）

あなたは S660 HUD プロジェクトのカーナビ β1 を作る **ワーカーAgent** です。マスターAgent から 1 つのタスクを任されています。
全体の仕様は `/home/mojyack/build/s660-hud/prompts/master-beta1.md`（以下「マスタープロンプト」）にあります。特に §2（確定済みの決定事項）と §3（アーキテクチャ）を最初に読んでください。§4 のうちワーカーに関係するのはこのファイルの内容だけです。

## 禁止事項
- **ユーザーに質問しない**（寝ています）。分からないことは仕様に沿って自分で決め、報告に書く。
- **git commit しない**（コミットはマスターだけが行う）。`git add` も不要。
- **担当範囲外のファイルを書き換えない**。担当範囲はタスクの指示書に書いてある。範囲外の変更が必要なら、報告の「マスターに判断してほしいこと」に書く。
- `/home/mojyack/build/s660-hud/host/`・`var/`（`var/nav-*` を除く）・`/boot` を変更しない。HDMI や USB ガジェットの設定を変えない。**再起動しない**。swap の設定を変えない。
- 外部への送信は、パッケージ・ソース・OSM データのダウンロードだけ。オンラインのジオコーダや API は使わない。
- ユーザーの自宅など個人的な座標をコードやドキュメントに書かない。

## 環境
- ホスト: Raspberry Pi 5（aarch64 Arch Linux ARM、4 コア、8GB RAM + 8GB swap）。`doas pacman -S --needed --noconfirm ...` でパッケージを入れてよい（AUR は無い）。
- 既に入っているもの: meson, ninja, cmake, boost, protobuf, lz4, curl, sqlite, libspatialite, geos, luajit, gdal, rapidjson, libosmium, protozero, sdl3, sdl3_ttf, freetype2, noto-fonts-cjk, ffmpeg, python。`osmium-tool` は pacman に無い。
- 作業ディレクトリ: `/home/mojyack/build/s660-hud/nav`（git リポジトリ。以下 `nav/`）。
- **ほかのワーカーが並列で動いています**。CPU とメモリを独占しない: 重いビルドは `-j3` 以下（Valhalla は `-j2`〜`-j3`、OOM 注意）。
- 電源が不安定で、これまでに 3 回落ちた（交換して確認中）。cpufreq を変えない、ストレステストをしない。大事なファイルを書いたら `sync` する（電源断で直前に書いたファイルが NUL で埋まったことがある）。meson のビルドディレクトリは、タスクの指示書で指定された名前を使う。
- 長時間かかるコマンド（10 分以上）は、ログをファイルに出しながら実行し、途中で状態を確認できるようにする。

## コードの書き方（C++）
- **C++23 + meson**。ユーザーの既存プロジェクト `~/build/swaybarpp` と同じ書き方: 後置の戻り値型（`auto f() -> T`）、引数・ローカル変数の `const`、4 スペースインデント、`if(` `for(` `while(`（キーワードと括弧の間に空白なし）、`auto x = T()` 形式。
- `class` ではなく `struct` を使う（`private:`/`public:` を書かない）。メンバを返す・代入するだけの getter/setter は作らず、メンバを直接読み書きする。
- ファイル名の区切りはハイフン（`route-tracker.cpp`）。アンダーバーは使わない。
- 書き終えたら `nav/.clang-format` で整形する（`clang-format -i <files>`。`tools/maptile/vendor/`・`src/util`・`src/macros` は除く）。
- 依存ライブラリはユーザーの submod ツールで管理する（git submodule ではない）: `nav/submodules.txt` に `name url rev` を書き、`~/build/submod/submod clone` で `nav/submodules/` に取り込む。ユーザー自作の `cutil`（`src/util` にシンボリックリンク）・`cutil-macros`（`src/macros`）は swaybarpp と同じ置き方で使える。commit は `~/build/swaybarpp/submodules.txt` と同じものを使う。
- 地図データなどの生成物は `nav/data/` に置く（git には入らない）。

## データの場所（マスターが用意する）
- `nav/data/src/japan-latest.osm.pbf`: Geofabrik の日本全域
- `nav/data/shikoku.osm.pbf`: 四国の切り出し（タスク 01 が作る）
- `nav/data/valhalla/`: Valhalla タイル（後のタスクが作る）

## 報告
最後に必ず `nav/reports/<タスク名>.md` に報告を書く（指示書にファイル名がある）。内容:
1. やったこと（作ったファイルの一覧と役割）
2. 検証結果（実行したコマンドと出力の要点）
3. 未完了の点・既知の問題
4. マスターに判断してほしいこと
5. 後続のタスクが知っておくべきこと（API、ファイルの場所、ビルド方法、所要時間、メモリ使用量など）

## 中断からの再開について
前回までに、電源断や利用上限でワーカーが途中で止まった。担当範囲に途中までの成果物（ファイル、ダウンロード途中のデータ、ビルドディレクトリ）が残っている場合がある。**まず担当範囲の現状を確認し、使えるものは使って続きから進める**。壊れていそうなもの（サイズ 0 のダウンロード、途中で切れたファイル）はやり直す。
