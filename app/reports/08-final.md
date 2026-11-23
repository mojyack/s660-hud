# 08-final 報告: β1 の総合検証・README・最終報告

## 1. やったこと

開始時点で担当範囲に途中の成果物は無かった（`build-08*`、`reports/08-final*`、`README.md`、`var/nav-beta1*` なし）。

| ファイル | 役割 |
|---|---|
| `README.md` | **新規**。概要、ディレクトリ構成、ビルド（依存・submod・Valhalla・アプリ）、データ生成（時間・メモリ・日本全域の注意）、実行（HU / PC モニタ / KMSDRM / sway / HDMI 音声）、キー・オプション・環境変数・プリセット、画面なしの検証モード、既知の問題 |
| `scripts/README.md` | [3] Valhalla タイル・[4] 地図タイルの節を書いた（「後続タスクが追記」のままだった）。全体図の出力名を `data/map/*.nmap` に直し、四国のまとめの表を足した |
| `tools/verify/run.sh` | `s660-nav` を `/usr/bin/time -v` で実行し、色を消したログ・終了コード・壁時計・最大 RSS を `reports/08-final/NAME.{log,time}` に残す（`NAV_BIN` でバイナリを替える） |
| `tools/verify/check_log.py` | ログの検査: 案内イベント（GUIDE / REROUTE / ARRIVE）と `SE` が 1 対 1・同時刻か、しきい値からの遅れ（一般道 / 高速）、拡大パネルが案内 maneuver ごとに開き、通過前に閉じていないか |
| `tools/verify/fps_summary.py` | `--stats` の集計（fps、処理時間、33 ms 超えのフレーム数。シミュレーション時刻の範囲を指定できる） |
| `reports/08-final/` | 全ログ（`drive-*`、`city-d`、`toll-d`、`wide-d`、`winding-rec`、`fps-*`、`asan-*`、`cond-*`）、`compare.txt`・`*.geojson`（routecmp）、`se-panel-check.txt`、`fps-summary.txt`、条件ごとの PNG（`cond-*.png`）、`shikoku-toll.png`、録画（`rec-*/`）、2×2 の確認用（`view/`）、スクリプト（`script-*.txt`） |
| `../var/nav-beta1-report.md` | **新規**。ユーザー向けの最終報告 |
| `../var/nav-beta1/` | スクリーンショット 13 枚（01〜13）と `city.mp4`（4.3 MB） |
| `../var/nav-roadmap.md` | Phase 1・2・3・4・5・6 の末尾に「β1（2026-11-23）: …」を 1 行ずつ追記（既存の文章は変えていない） |
| `src/app.cpp` | **小さな修正（4 行）**: `--record DIR` のディレクトリが無いと、PNG を 1 枚も保存できず WARN を出し続けていた（`SDL_SavePNG` が失敗）。`App::init()` で `std::filesystem::create_directories` する |

## 2. 検証結果

`meson setup build-08 --buildtype=debugoptimized && ninja -C build-08 -j3`（クリーンビルド 52 秒、警告 0）。ASan は `meson setup build-08-asan -Db_sanitize=address,undefined -Db_lundef=false`（-j2）。上記の修正の後に両方を差分ビルドし、録画を使う検証（3〜5、8）は修正後のバイナリでやり直した。

### 1. 4 プリセットの走行 — 合格
`tools/verify/run.sh drive-P --headless --preset P --speed 16 --max-sim-time 9000`

| プリセット | 経路 | 探索 | 到着 t | Valhalla の推定 | SE（予告/直前/通過/到着） | 実時間 | 最大 RSS | 終了 / ERROR・WARN |
|---|---|---|---|---|---|---|---|---|
| city | 3.9 km、11 | 0.16 s | 377.1 s（22 m） | 415 s | 25（7/9/8/1） | 3.2 s | 122 MB | 0 / 0 |
| wide | 10.5 km、10 | 0.20 s | 868.8 s（24 m） | 968 s | 16（4/6/5/1） | 13.8 s | 128 MB | 0 / 0 |
| toll | 153.8 km、16 | 0.57 s | 7189.9 s（23 m） | 7296 s | 43（13/15/14/1） | 90 s | 159 MB | 0 / 0 |
| winding | 72.4 km、29 | 0.41 s | 6146.1 s（24 m） | 5636 s | 78（24/27/26/1） | 73 s | 145 MB | 0 / 0 |

到着時刻は 06 の報告と ±0.5 s で一致（toll と winding は並列で 2 本、city と wide は単独で実行）。

### 2. 探索条件ごとの経路 — 合格
`tools/routecmp/build/routecmp --geojson … --preset P toll notoll toll,winding toll,wide notoll,winding notoll,wide toll,winding,wide`（routecmp を最新のソースで再ビルド）→ `compare.txt`。**距離・時間・cost・違う部分の長さは 05 の表と全項目で一致**（探索時間だけ違う）。
- 有料: toll 153.76 → 119.62 km（有料 144.3 → 0 km、違う部分 113.07 km）、winding 71.77 → 68.92 km（36.29 km）
- ワインディング: winding 106 → 609 deg/km（69.73 km）、toll 44 → 258 deg/km（117.86 km）、wide 8.63 → 6.60 km
- 広い道: wide 8.63 → 10.52 km（10.22 km）、city 3.87 → 4.62 km（1.39 km）、winding 71.77 → 75.53 km
- routecmp の最大 RSS: 56 MB（city）〜133 MB（toll 7 回）。

スクリーンショット（`--overview-box <compare.txt の bbox> --shot`、`cond-<preset>-<cond>.png`、9 枚とも目視確認）: toll（toll / notoll / winding）、winding（nowinding / winding）、wide（nowide / wide）、city（nowide / wide）。経路の違いが一目で分かる。左下に距離・時間・有料距離・条件。

### 3. `D` → リルート → 到着 — 合格
| 実行 | 逸脱 | リルート | 新しい経路 | 到着 |
|---|---|---|---|---|
| city（`30 D`、`120 H`、×4） | #2 右折を `straight-25` で直進（計画 0.09 s） | t=54.93、52 m 外れ、SE reroute | 3.4 km、探索 0.02 s | t=379.60 |
| toll（`1200 D`、`2400 H`、×16） | #7 川之江JCT の分岐を `straight`（本線に残る、計画 0.02 s） | t=4104.53、116 m | 87.1 km、0.05 s | t=8225.60 |
| wide（`200 D`、×4） | #5 右折を `straight` | t=384.00、60 m | 6.1 km、0.03 s | t=909.47 |

PNG（`rec-city-d/`）: 曲がり損ねた直後に「ルートを外れました」・パネルが閉じ・情報帯「--」（frame 52）、新経路で「新しいルートで案内します」と 230m の右折パネル（frame 54）。

### 4. 向きと文字の正立 — 合格
`H` をスクリプトで切り替えた（city t=120、toll t=2400、winding t=3000）。確認した PNG: city のノースアップ（`rec-city-d/frame-000122`、自車は中央で東向き、地名・路線番号は正立）、toll の高速のノースアップ（`rec-toll-d/frame-000141`・`000192`、パネルの「川之江JCT」も正立）、winding の山道（`rec-winding/frame-000103`・`000120`）。ヘディングアップは city・toll・wide の各フレーム。地図が回っても文字はすべて水平。

### 5. 拡大パネル — 合格
`check_log.py`（`se-panel-check.txt`）: 6 本の実行の全ルートで、案内対象の maneuver（目的地を除く）はすべて `PANEL open` され、通過イベントより前に閉じた（または次に切り替わった）ものは 0 件。PNG で 1 つの交差点の流れを確認（city #5 左折「勝山」: t=160 パネルなし 350m → t=170 パネル 230m → t=190 0m → t=195 閉じて次 590m。`view/panel5.png`）。中身（白い輪の位置・矢印の向き・交差点名・路線番号 [20]）は案内地点と一致。

### 6. SE のタイミング — 合格
`se-panel-check.txt` の要約（×16 / ×4 の実行。「遅れ」はしきい値を走って越えたときの、イベント時点でのしきい値との差）:

| 種類 | しきい値 | 発火の距離 | 回数 |
|---|---|---|---|
| 一般道 予告 | 300 m | 0〜7 m 遅れ | 41 |
| 一般道 直前 | 100 m | 0〜7 m 遅れ | 57 |
| 高速 予告 | 1 km | 0〜9 m 遅れ | 7 |
| 高速 直前 | 300 m | 0〜13 m 遅れ | 16 |
| 通過 | 地点 + 20 m | 20〜31 m 後 | 一般道 64・高速 17 |
| リルート | 経路外 30 m × 3 s | city・toll・wide で 1 回ずつ | 3 |
| 到着 | 残り 25 m | 21.7〜24.5 m 手前 | 各 1 |

- すべての実行で、案内イベント 1 つに SE が 1 回、同じシミュレーション時刻に出ている（「one SE per event: OK」）。
- 遅れは 1 フレームで進む距離以内（×16 で 1 フレーム 0.53 s、100 km/h で 15 m）。×4 の city-d では 0〜1 m。
- 「次の案内になった時点で、すでにしきい値の内側」のものは表から除いた（連続する交差点、経路が届いた直後。06 の仕様どおり直前だけ / 予告だけ鳴る）。

### 7. 実時間で 30fps — 合格（offscreen、`NAV_FPS_CAP=30`、×1）
07 の方法（`NAV_FPS_CAP=30 --stats`、1×1 の読み戻しで GPU を待つ）。`fps-summary.txt`。

| 実行 | 秒数 | fps（平均 / 1 秒窓の最小） | 処理時間（平均 / 1 秒平均の最悪） | 最大フレーム | 33 ms 超え |
|---|---|---|---|---|---|
| city 全体 | 371 | 30.01 / 29.6 | 2.51 / 6.22 ms | 41.8 ms（起動直後） | 1 / 11,132 |
| toll 市街（t<350） | 343 | 30.01 / 29.2 | 5.21 / 8.99 ms | 41.0 ms | 10 / 10,292 |
| toll ランプ・外環（350〜600） | 245 | 30.00 / 29.6 | 5.33 / 15.15 ms | 65.1 ms | 8 / 7,350 |
| toll 高速（700〜1300） | 590 | 30.00 / 29.9 | 3.10 / 5.53 ms | 21.6 ms | **0** / 17,700 |
| toll 全体（0〜1300） | 1276 | 30.00 / 28.2 | 4.28 / 24.33 ms | 94.4 ms | 26 / 38,277 |

- 33 ms 超えの内訳（`SLOW frame`）は、起動直後の 2 フレーム（地図の CPU 25 ms）を除いてすべて **GPU 待ち**。市街では L0 で 3.5〜5 万頂点のとき 34〜40 ms。最悪は t=658〜664（松山道に入って縮尺が広域へ変わる途中で、L1 を 15 万頂点で通過 → 直後の L2 でも GPU 待ちが 75〜94 ms）。1 秒平均で 28.2 fps になった秒が 1 つある。#21 の回避（6.5〜10.5 m/px に留めない）は効いているが、通過中の約 1 秒は残る。
- 07 の報告の「1 秒に 1 回 34〜40 ms」は、今回の city では出なかった（toll の市街で 343 秒に 10 回）。
- 実機（KMSDRM + vsync）では未測定。

### 8. ASan / UBSan — 合格
`NAV_BIN=./build-08-asan/s660-nav tools/verify/run.sh asan-city-d --headless --preset city --speed 4 --script script-city-d.txt --record rec-asan --record-every 60 --max-sim-time 9000`（`30 D`・`120 H`、録画 50 枚）→ 終了コード 0、実時間 51 s、最大 RSS 504 MB。`AddressSanitizer`・`runtime error`・`LeakSanitizer` は 0 件。GUIDE / SE / PANEL / DEVIATE / REROUTE / ARRIVE の列は通常ビルドの `city-d.log` と**完全に一致**（DEVIATE の計画時間を除く）。修正前のバイナリでの 1 回目（`asan-city-d.prefix.*`、録画先が無かった）も 0 件。

### その他の測定
- 起動（画面なし）: ログの時刻で、SDL・音・地図の mmap・Router の準備まで 0.10 s、Valhalla の actor 0.01 s、最初の経路 0.26 s（city）。
- 探索: 初回（タイルの読み込み込み）city 0.15〜0.16 s、wide 0.17〜0.20 s、winding 0.41 s、toll 0.25〜0.57 s（ばらつきはページキャッシュ）。routecmp での 2 回目以降 0.02〜0.45 s。リルート 0.02〜0.05 s。`D` の計画 0.02〜0.05 s（ASan で 0.14 s）。
- 最大 RSS: 走行 122〜159 MB、toll + D + 録画 187 MB、ASan 504 MB。
- mp4: `ffmpeg -framerate 15 -i rec-city/frame-%06d.png -vf scale=960:544:flags=neighbor -c:v libx264 -crf 26` → `var/nav-beta1/city.mp4`（48 s、8 倍速、4.3 MB）。

### PNG の目視（すべて Read で確認、2×2 に並べて `view/`）
`view/cond-a.png`・`cond-b.png`（条件比較 8 枚）、`panel5.png`、`city-misc.png`、`cityd.png`、`tolld.png`、`winding.png`、`wide.png`、`shikoku-toll.png`。気づいた点:
- 文字の欠け・ラベルの重なり・細すぎる線は見当たらなかった。パネルの中身は案内地点と一致。
- 到着表示の時点で車速が 20〜30 km/h のまま（到着の判定が 25 m 手前、画面なしは到着の 2 秒後に終了するため）。表示上の違和感だけ。
- `--overview-box` / `--shot` の画面では、走り出し前なので車速が「3 km/h」、情報帯の距離が「0m」のこともある（比較用の画面なので害は無い）。
- 四国全体の表示（`shikoku-toll.png`）は、データ範囲外が陸の色（#13 のとおり）。
- 拡大パネルは通過して 20 m まで「0m」で開いている（07 の既知の問題どおり）。

## 3. 未完了の点・既知の問題
- 実機（HU / PC モニタ、KMSDRM / Wayland、vsync、HDMI 音声）は確認できない（HDMI 未接続、`/proc/asound/cards` が空）。README には手順だけ書いた。KMSDRM で HU 以外のモニタが同時につながっているときにどちらの出力が選ばれるかは未確認。
- 高速の入口での 94 ms のフレーム（§7）。根本対策は地図レベル 1 の分割・間引き（#21、β2）。
- 日本全域のデータ生成は未実行（README に見込みだけ書いた）。

## 4. マスターに判断してほしいこと
1. **`src/app.cpp` の 4 行の修正**（`--record` のディレクトリを作る）。担当範囲の「小さな修正」として直した。
2. **`reports/08-final/rec-*/` は合計約 56 MB の PNG**（rec-city 23 MB、rec-city-d 11 MB ほか）。コミットに含めるかどうか。含めないなら `.gitignore` に `reports/08-final/rec-*/` を足すか削除してほしい（どれも `tools/verify/run.sh` とスクリプトで再現できる。代表のフレームは `var/nav-beta1/` にコピー済み）。
3. `var/nav-beta1-report.md` の「作業中に起きたこと」の電源断の回数・時刻は `DECISIONS.md` から書いた（#6・#7・#10 を合わせると 3〜4 回に読める）。正確な記録があれば直してほしい。
4. `DECISIONS.md` には何も書いていない（担当範囲外）。08 で新しく決めたことは無い。

## 5. 後続のタスクが知っておくべきこと
```sh
cd nav
meson setup build-08 && ninja -C build-08 -j3
tools/verify/run.sh NAME --headless --preset city --speed 16 --max-sim-time 9000     # -> reports/08-final/NAME.{log,time}
python3 -I tools/verify/check_log.py reports/08-final/NAME.log                       # SE・しきい値・パネル
NAV_FPS_CAP=30 tools/verify/run.sh fps-x --headless --preset toll --max-sim-time 1300 --stats
python3 -I tools/verify/fps_summary.py reports/08-final/fps-x.log 700 1300           # 区間を指定
```
- 所要時間（Pi 5、単独）: city ×16 3 s、wide ×16 14 s、toll / winding ×16 1.2〜1.5 分（2 本並列）。×1 の性能測定は city 6.3 分、toll 1300 秒で 21.7 分。ASan の city ×4 は 51 s（504 MB）。
- `--record` の PNG の番号とシミュレーション時刻: 1 枚 = `record-every × 倍率 / 30` 秒。ただし画面なしでは探索中に時刻を止めるので、探索の分だけずれる（長いルートでは数フレーム）。
- `routecmp` の条件はカンマ区切り（`toll,winding`）。`+` は不可（表の中の表示だけ `+`）。
