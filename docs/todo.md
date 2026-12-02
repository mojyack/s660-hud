# TODO

プロジェクト全体の未実装・未決定の一覧。機能ごとにまとめる。終わったら消す（経緯は git と各 docs に残す）。
ナビの未決事項は `nav-roadmap.md` §6 にある。

## 音楽
- 音声: Zero 2W で HU の HDMI に長く（1 曲以上）鳴らして音切れが無いか（Zero 2W の画面なしでは約 70 秒で 0 回。
  Pi 5 の車載モードでは 2026-11-29 に約 17 分、案内の SE と重ねても underrun の警告 0 回: `/data/log/9/dmesg.log`）

## 取締り地点（`enforcement.md`）
- 経路が無いとき（road モード、2026-11-27）: 地点を map matcher で道なりに測るようにした（並行する別の道路は警告しない）。分岐の先の地点は道なりに届けば警告する。
  分岐の手前で鳴るのが邪魔でないかを実車で確かめる（Zero 2W で測る時間は `enforcement.md`「Zero 2W での測定」）

## FTAvn デーモン（`ftavn-daemon.md` §9）
- こちらから再列挙した link（使う link）が hello を読まずに止まった（2026-11-29 の `/data/log/10/ftavnd.log`: 最初の link を捨てた後の 2 本目。
  hello の書き込みが 5 s でタイムアウト → 再列挙 → 3 本目で RCN。bind から RCN の購読の ACK まで 8.7 s、log 9 は 2.4 s）。これまでの IG の入れ直し（§8.1）では 2 本目は止まらなかった。
  使う link でも hello の書き込みが 300 ms ほどで終わらなければ（HU が読んでいない）すぐ再列挙するか決める（書き込みは終わって応答だけ来ない、固まった HU の連打とは分ける）
- `proto/`（session.py、drive_logger.sh、hu_sim.py など）を消すか決める（実車での確認はそろった）

## ナビの測位（`nav-roadmap.md` Phase 4）
- 実 GNSS（記録・11-27 の走行は `nav-roadmap.md` Phase 4）の残り:
  - EKF（`src/nav/pose-ekf.hpp`、`tools/poseval`、`nav-roadmap.md` Phase 4）: 曲がったトンネル・長いトンネルを走ったら poseval で見る（記録の中の欠測を出す）。
    峠道の 60 s の欠測は地図に乗せないと使えない大きさ（トンネルの多い峠道を走ったら確かめる）
  - 受信機を替えたら（ATGM336H）遅れを測り直す（`poseval lag_pos_s=… lag_course_s=…`）
  - ATGM336H は 10 Hz: EKF の観測の重み（`pose-ekf.hpp` の `sigma_per_hdop`・`r_*`）は 1 Hz のテスト用受信機で合わせたもの。10 倍の観測を同じ分散で入れると、
    相関のある誤差を信じすぎる。ATGM336H の走行記録を poseval で見て合わせ直す

## ナビの到着予定
経緯と今の補正（`src/nav/eta-pace.hpp`）は `nav-roadmap.md` Phase 6。走行記録が増えたら `var/eta-analysis/1129/pace2.py` で再生して調整する。
- 探索時の予測を現実的にする（走行速度の係数、交差点の待ち時間、時間帯）。道路の種類ごとの係数は使わない（同じ種類でも速度がまちまち、地図の情報の正確さも分からない）

## Zero 2W（2026-11-25 の測定から）
- ナビの地図が 60 fps を保てない: 画面なし `NAV_FPS_CAP=60` で city 58.5 fps（1 フレーム平均 16 ms）、松山市内を北へ 6.7 km で 48〜49 fps（平均 20 ms、地図の描画 14 ms）。
  ロードマップの完了条件（30 fps 以上）は満たす。60 fps にするか、地図だけ 30 fps で描くか決める
- 記録（`/data/log/N`）は電源断で末尾が NUL になる（2026-11-29 の 9・10: gnss.log・drives・dmesg.log とも。最後の書き込み（ファイルの mtime）から 20〜30 s 分が消えた。ext4 の遅延割り当てと思われる）。走行の分析には足りている。
  読むときは `tr -d '\0'` で落とす。要るなら停車時に fsync する
- SD イメージ（`os/`、`docs/os-image.md`）: 新 SD の実機で動いた（カーネルの起動から最初のフレームまで 5.3 s、内訳は os-image.md）。短縮する（アプリ側は最初のフレーム 1.5〜1.8 s、HUD のオープニング終了 3.1〜3.4 s: 2026-11-25、HU、ページキャッシュなし。最小 Mesa・valhalla のモジュール化・一時的な読み込みを後回し）。HU で確かめる。`start_cd.elf`・fbdev_emulation=0 の効果を確かめる（late の優先度を最低にして 5.52 → 5.02 s、2026-11-27）
- KMS（`--display kms`、city、PC モニタ）: 720×480（`NAV_DRM_MODE=720x480`）で 60 fps・CPU 1 フレーム約 11 ms。GPU を待つと 16 ms 前後で余裕が無い
  （CPU と GPU が直列: フリップを待ってから次のフレームを描き始める）。モードの大きさで描くと 1280×720・1920×1080 では 30 fps に落ちたので、大きいモードでも 720×480 に描いてプレーンで拡大するようにした（1280×720 で 60 fps）。HU の実機で 60 fps を確かめる
