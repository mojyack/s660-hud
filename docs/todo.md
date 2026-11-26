# TODO

プロジェクト全体の未実装・未決定の一覧。機能ごとにまとめる。終わったら消す（経緯は git と各 docs に残す）。
ナビの未決事項は `nav-roadmap.md` §6 にある。

## 音楽
- 実際のライブラリ（2000 曲以上）で、キャッシュありの起動時の読み込み時間を測る（306 曲で 0.14〜0.17 s、`music-hu.md`）
- 音声: HU の HDMI で、長く（1 曲以上）鳴らして音切れが無いか（Zero 2W の画面なしでは約 70 秒で 0 回）
- 出力を 48 kHz にした（HU は 44.1 kHz を鳴らさない）。ほとんどの曲がリサンプルになる: Zero 2W で音声スレッドの CPU と音切れを測り直す（44.1 kHz の曲は今まで約 6%）
- Pi 5 の通常モードで、ユーザーで動かすとアプリが `/data/sidecar/settings.json` を書けない（ディレクトリが root:root 755）。持ち主を決める（車載モードは root で動かすか）
- アプリが SIGTERM で終わらないことがある（2026-11-25、Pi 5: ALSA の設定が壊れて音声デバイスなし、HTTP ポートが使用中のとき。メインと disk スレッドが futex で待ったまま）。
  2026-11-26 Zero 2W では再現しない（KMS・画面なし、音声デバイスなし、ポート使用中、経路探索あり、送る時刻 0〜8 s で 8 回とも終わった）。Pi 5 で再現したら `/proc/PID/task/*/stack` を取る

## 取締り地点（`enforcement.md`）
- 経路が無いときの誤報: 並行する別の道路（新東名と東名など）の地点も警告する。地点を前もって道路（Valhalla のエッジ）に結びつければ防げる
- 拡大パネルの地図にはアイコンを出していない。出すか決める

## スマホの UI
- 目的地の確認の地図プレビュー: 今はダミーの絵。Pi が描いた画像にするか決める（`phone-ui.md`）

## FTAvn デーモン（`ftavn-daemon.md` §9）
- 実車（2026-11-25、Pi 5、full-speed、ACC・エンジン停止）: AOA → hello → up（bind から 1.0 s）→ RCN 10 Hz、値も妥当（12.0 V、水温 62 °C、ブレーキ圧が動く）。
  残り: RCN → HUD（HDMI）、エンジンをかけた状態、HU の電源の入り切りへの追従、10 分以上
- 実車: HU が自分でリセットした後（起動直後も?）の最初の link は止まる（spec §1.2）。ftavnd は早めに見つけて再列挙するようにした（2026-11-25）。
  HU の起動直後の最初の link で本当に同じことが起きるか、IG ON からの時間で確かめる
- 要求を RCN とすれ違わないように送る（RCN の ACK の直後に回す。spec §2.4）。送り直しで同じ要求が 2 回処理されると困るもの（IMG の断片など）がある
- hu-sim に「CON で購読が消える」「自分でリセットした後の link が止まる」を入れる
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
- 推測航法の前後誤差: 曲がった瞬間（ヨー・操舵のピーク、ウインカー）を交差点に合わせる補正を map matching に入れる（drive-121905-1 で 196 号の左折時に約 130 m 先行した）
- yaw バイアスは走行中に推定する（停車中の値 −0.03 deg/s と走行中の −0.165 deg/s が違う）

## Zero 2W（2026-11-25 の測定から）
- ナビの地図が 60 fps を保てない: 画面なし `NAV_FPS_CAP=60` で city 58.5 fps（1 フレーム平均 16 ms）、松山市内を北へ 6.7 km で 48〜49 fps（平均 20 ms、地図の描画 14 ms）。
  ロードマップの完了条件（30 fps 以上）は満たす。60 fps にするか、地図だけ 30 fps で描くか決める
- 起動時間（Zero 2W、HU、ページキャッシュなし、2026-11-25）: 最初のフレーム 1.5〜1.8 s、HUD の文字 1.6〜1.9 s、HUD のオープニング終了 3.1〜3.4 s
  （最小 Mesa・valhalla のモジュール化・一時的な読み込みを後回し）。`--vehicle-log` はログを init で同期で読むので約 1 s 遅れる（製品には無関係）
- SD イメージ（`os/`、`docs/os-image.md`）: 新 SD の実機で動いた（カーネルの起動から最初のフレームまで 5.3 s、内訳は os-image.md）。短縮する。HU で確かめる。GPIO26 の切り替え・`start_cd.elf`・fbdev_emulation=0 の効果を確かめる。アプリが 1 フレーム目を知らせて、`/etc/s660/late` はそれを待つようにする
- 車載モードの dmesg の保存（`/etc/s660/late` の `/data/log`、7c6fdf0）は Pi 5 の車載モードを実車で試すための一時的なもの。試し終わったら `git revert 7c6fdf0` して `/etc/s660/late` を入れ直す
- KMS（`--display kms`、city、PC モニタ）: 720×480（`NAV_DRM_MODE=720x480`）で 60 fps・CPU 1 フレーム約 11 ms。GPU を待つと 16 ms 前後で余裕が無い
  （CPU と GPU が直列: フリップを待ってから次のフレームを描き始める）。モードの大きさで描くと 1280×720・1920×1080 では 30 fps に落ちたので、大きいモードでも 720×480 に描いてプレーンで拡大するようにした（1280×720 で 60 fps）。HU の実機で 60 fps を確かめる
- この PC モニタは 720×480（60 / 59.94 Hz とも）だとアプリなしの modetest の静止画でもちらつく。HU では起きないか確かめる
  （2026-11-25: 新 SD の車載モードでもこのモニタでちらついた。車載モードの設定に画面の信号に関わる差はない: `os-image.md`）
- Zero 2W の `~/.asoundrc` は Pi 5 用（vc4hdmi1）。Zero 2W のカードは vc4hdmi（`NAV_ALSA_DEVICE='plug:"hdmi:CARD=vc4hdmi,DEV=0"'` で鳴る）

