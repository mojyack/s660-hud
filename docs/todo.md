# TODO

プロジェクト全体の未実装・未決定の一覧。機能ごとにまとめる。終わったら消す（経緯は git と各 docs に残す）。
ナビの未決事項は `nav-roadmap.md` §6 にある。

## 音楽
- 音声: HU の HDMI で、長く（1 曲以上）鳴らして音切れが無いか（Zero 2W の画面なしでは約 70 秒で 0 回）
- アプリが SIGTERM で終わらないことがある（2026-11-25、Pi 5: ALSA の設定が壊れて音声デバイスなし、HTTP ポートが使用中のとき。メインと disk スレッドが futex で待ったまま）。
  2026-11-26 Zero 2W では再現しない（KMS・画面なし、音声デバイスなし、ポート使用中、経路探索あり、送る時刻 0〜8 s で 8 回とも終わった）。Pi 5 で再現したら `/proc/PID/task/*/stack` を取る

## 取締り地点（`enforcement.md`）
- 経路が無いときの誤報: 並行する別の道路（新東名と東名など）の地点も警告する。地点を前もって道路（Valhalla のエッジ）に結びつければ防げる。
  自車のエッジは map matching（「ナビの測位」、`NavScreen::match`）で分かるようになった
- 拡大パネルの地図にはアイコンを出していない。出すか決める

## スマホの UI
- 目的地の確認の地図プレビュー: 今はダミーの絵。Pi が描いた画像にするか決める（`phone-ui.md`）

## FTAvn デーモン（`ftavn-daemon.md` §9）
- 実車（2026-11-25、Pi 5、full-speed、ACC・エンジン停止）: AOA → hello → up（bind から 1.0 s）→ RCN 10 Hz、値も妥当（12.0 V、水温 62 °C、ブレーキ圧が動く）。
  残り: RCN → HUD（HDMI）、エンジンをかけた状態、HU の電源の入り切りへの追従、10 分以上
- 実車: HU が自分でリセットした後（起動直後も?）の最初の link は止まる（spec §1.2）。ftavnd は早めに見つけて再列挙するようにした（2026-11-25）。
  HU の起動直後の最初の link で本当に同じことが起きるか、IG ON からの時間で確かめる
- 実車: 要求を RCN の直後に回すようにした（spec §2.4、2026-11-26。ループバックで確認）。実車で ACK の取りこぼしが無くなったか確かめる
- 実車: 止め方。HU が点いたまま SIGTERM → 約 3 s 後に起動し直したら、HU は AOA からやり直して RCN も戻った（1 回）。
  HU の固まり（HU の送信中に USB が消えたとき）は hello の連打で戻せるようになった（spec §1.2、2026-11-25）。止めたまま長く置いた場合を確かめる
- Pi 5 の通常モードでは dwc2 が host（`config.txt` の `[gpio26=1]`）で UDC が無い。HU と試すときは実行中に peripheral に切り替えた
  （configfs の device-tree overlay。手順は `ftavn-daemon.md` §9「Pi 5 の通常モードで UDC を出す」）。
  スクリプトにするか、通常モードも peripheral（または otg）にするか決める
- 実車: phone モード（PDI/PSN/CDR、IMR が来ないときの PSN(2)、画像）
- systemd のユニット（`ftavn/ftavnd.service`）を入れるか決める。ログの置き場所（今は /var/lib/ftavn/drives）
- 未試験メッセージ（音声 SND/SCK/PLY/SER/BEP/SSR/SSN/SEN/ASR、リスト LMN/LTN/LEN/LNN、目的地 SLR、HW1、AKR）を実機で試し、spec §8 に書く
- `proto/`（session.py、drive_logger.sh、hu_sim.py など）を消すか決める（実車で確認した後）

## HUD
- 実車での確認: `--vehicle-socket`（ftavnd）で、ギアの推定・オープニング（エンジン始動）・Select の切り替えを見る
- G の最大値とパワーカーブの点は、アプリを起動している間だけ残る。リセットや保存をするか決める
- CVT の SPORT ボタンも RCN の bit5 になるかは未確認

## ナビの測位（`nav-roadmap.md` Phase 4）
- オンライン map matching（2026-11-27、`nav-roadmap.md` Phase 4）: 自車の描画（経路外・経路なし）に使い始めた。描画の動き（経路のスナップ・道路への移り）を実機の HU で見て OK をもらう
  （デモ: `var/map-matching-demo.mp4`、NAV_GNSS_NOISE=15 で D キー）。残り:
  - 経路外のとき、次のマッチまで（10 m）ずれを据え置くので曲がり角で角を削る。気になれば毎フレーム、マッチしたエッジに投影する
  - 実 GNSS・推測航法での確認（今はダミー GNSS と drive-121905-1 の推測航法だけ）。σ 20 m 級のずれでは平行する細い道に移る
  - 取締り地点の並行道路の誤報（`MatchResult::way_id` / `edge_id` が使える）
- 実 GNSS（2026-11-27、`--gnss`、`src/nav/nmea-gnss.*`）: テスト用の受信機（PL2303 の USB シリアル、4800 baud、NMEA 1 Hz）で動くようにした。室内で fix はまだ取れていない
  （偽の NMEA を pty に流して、現在地が動くのは確認した）。屋外で `--gnss-log` で記録し、揺らぎを実測する。精度は HDOP × 4 m の仮の値。
  fix の間は直線で進めているだけ（EKF で置き換える）。
  2026-11-27: 静止で標準偏差 0.7〜0.8 m（受信機が静止中に位置を止める）。
  実車の記録の設定済み（Pi 5 の車載モード、`/data/sidecar/env` の `NAV_GNSS`）: GNSS は `/data/log/gnss.log`、RCN は `/data/log/drives/`（ftavnd `--log-dir`）、
  時刻は両方 CLOCK_MONOTONIC（ftavnd の記録の "open" イベント・gnss.log の "# open" 行）。Zero 2W では USB が HU 用なので受信機をつなげない
  2026-11-27 の走行（Pi 5 の通常モード、7.5 km、`/data/log/gnss.log` と `/data/log/drives/drive-085947-2.jsonl`）: 全区間 fix（衛星 6〜9、HDOP 中央値 1.1）、
  GNSS の速度は RCN の speed と RMS 1.3 km/h（GNSS が約 1 s 遅れ）、受信機の UTC で見た fix 間の移動は速度と 1 m 以内で一致。残り:
  - 起動時、保存済みの目的地の探索が最初の fix より前に既定の位置（34.0, 133.5）から走る（91 km の経路 → fix で 30950 m 外れてリルート）。
    `--gnss` のときは最初の fix を待ってから探索する
  - 受信時刻の揺れ: 4800 baud では行が遅れて届く（中央値 0.13 s、GSV が前に来ると 0.6〜0.7 s）。fix の間を受信時刻で進めているので、
    70 km/h で最大約 10 m の段差になる。RMC の UTC（受信機の時刻）で進める。受信機が設定を受け付けるなら GSV を止めるかボーレートを上げる
- 推測航法の前後誤差: 曲がった瞬間（ヨー・操舵のピーク、ウインカー）を交差点に合わせる補正を map matching に入れる（drive-121905-1 で 196 号の左折時に約 130 m 先行した）
- yaw バイアスは走行中に推定する（停車中の値 −0.03 deg/s と走行中の −0.165 deg/s が違う）

## Zero 2W（2026-11-25 の測定から）
- ナビの地図が 60 fps を保てない: 画面なし `NAV_FPS_CAP=60` で city 58.5 fps（1 フレーム平均 16 ms）、松山市内を北へ 6.7 km で 48〜49 fps（平均 20 ms、地図の描画 14 ms）。
  ロードマップの完了条件（30 fps 以上）は満たす。60 fps にするか、地図だけ 30 fps で描くか決める
- 起動時間（Zero 2W、HU、ページキャッシュなし、2026-11-25）: 最初のフレーム 1.5〜1.8 s、HUD の文字 1.6〜1.9 s、HUD のオープニング終了 3.1〜3.4 s
  （最小 Mesa・valhalla のモジュール化・一時的な読み込みを後回し）。`--vehicle-log` はログを init で同期で読むので約 1 s 遅れる（製品には無関係）
- SD イメージ（`os/`、`docs/os-image.md`）: 新 SD の実機で動いた（カーネルの起動から最初のフレームまで 5.3 s、内訳は os-image.md）。短縮する。HU で確かめる。GPIO26 の切り替え・`start_cd.elf`・fbdev_emulation=0 の効果を確かめる（late の優先度を最低にして 5.52 → 5.02 s、2026-11-27）
- 車載モードの dmesg の保存（`/etc/s660/late` の `/data/log`、7c6fdf0）は Pi 5 の車載モードを実車で試すための一時的なもの。試し終わったら `git revert 7c6fdf0` して `/etc/s660/late` を入れ直す
- KMS（`--display kms`、city、PC モニタ）: 720×480（`NAV_DRM_MODE=720x480`）で 60 fps・CPU 1 フレーム約 11 ms。GPU を待つと 16 ms 前後で余裕が無い
  （CPU と GPU が直列: フリップを待ってから次のフレームを描き始める）。モードの大きさで描くと 1280×720・1920×1080 では 30 fps に落ちたので、大きいモードでも 720×480 に描いてプレーンで拡大するようにした（1280×720 で 60 fps）。HU の実機で 60 fps を確かめる
- この PC モニタは 720×480（60 / 59.94 Hz とも）だとアプリなしの modetest の静止画でもちらつく。HU では起きないか確かめる
  （2026-11-25: 新 SD の車載モードでもこのモニタでちらついた。車載モードの設定に画面の信号に関わる差はない: `os-image.md`）

