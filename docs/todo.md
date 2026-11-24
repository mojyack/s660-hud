# TODO

プロジェクト全体の未実装・未決定の一覧。機能ごとにまとめる。終わったら消す（経緯は git と各 docs に残す）。
ナビの未決事項は `nav-roadmap.md` §6 にある。

## 音楽
- Zero 2W の実機での確認: 起動時のライブラリの読み込み時間（このホストで 306 曲 70 ms、キャッシュあり）、ジャケットの読み込み（別スレッド）にかかる時間、60 fps、音声スレッドの CPU（96 kHz の曲のリサンプルを含む）と音切れ、HDMI 音声（vc4hdmi）で 44.1 kHz が出るか

## 取締り地点（`enforcement.md`）
- Zero 2W の実機での確認: TSV の読み込み時間（Pi 5 で 9 ms）、経路への吸着の時間、警告中・アイコンが多い市街地のフレーム時間（Pi 5 では機能なし 1.73 ms → あり 1.76 ms）
- 経路が無いときの誤報: 並行する別の道路（新東名と東名など）の地点も警告する。地点を前もって道路（Valhalla のエッジ）に結びつければ防げる
- 拡大パネルの地図にはアイコンを出していない。出すか決める

## スマホの UI
- 目的地の確認の地図プレビュー: 今はダミーの絵。Pi が描いた画像にするか決める（`phone-ui.md`）

## FTAvn デーモン（`ftavn-daemon.md` §9）
- 実車での確認: vehicle モード（HDMI）で RCN 10 Hz → HUD、HU の電源の入り切りへの追従、full-speed で 10 分以上
- 実車: 止め方。SIGTERM で HU が固まるか、PSN(停止) を先に送れば固まらないか（それまでは IG OFF の後に止める）
- 実車: phone モード（PDI/PSN/CDR、IMR が来ないときの PSN(2)、画像）
- systemd のユニット（`ftavn/ftavnd.service`）を入れるか決める。ログの置き場所（今は /var/lib/ftavn/drives）
- 未試験メッセージ（音声 SND/SCK/PLY/SER/BEP/SSR/SSN/SEN/ASR、リスト LMN/LTN/LEN/LNN、目的地 SLR、HW1、AKR）を実機で試し、spec §8 に書く
- `proto/`（session.py、drive_logger.sh、hu_sim.py など）を消すか決める（実車で確認した後）

## HUD
- 実車での確認: `--vehicle-socket`（ftavnd）で、ギアの推定・オープニング（エンジン始動）・Select の切り替えを見る
- Zero 2W の実機での確認: 60 fps（Pi 5 の画面なしで 1 フレーム約 1.2 ms）
- G の最大値とパワーカーブの点は、アプリを起動している間だけ残る。リセットや保存をするか決める
- CVT の SPORT ボタンも RCN の bit5 になるかは未確認
