# TODO

プロジェクト全体の未実装・未決定の一覧。機能ごとにまとめる。終わったら消す（経緯は git と各 docs に残す）。
ナビの未決事項は `nav-roadmap.md` §6 にある。

## キー操作（`keyboard-control.md`）
- 割り当ては決定（2026-12-02）。アクションの層（キー `1`〜`9`）、Z / X / C での模擬、HU の表示と音（「Feedback」）、共有の 60 秒での失効とその表示（2026-12-03）は実装済み。Zero 2W での確認（60 fps・`var/regress/`・`tests/key-control`）が残り。実機の Free3 は未着

## 音楽
- 音声: Zero 2W で HU の HDMI に長く（1 曲以上）鳴らして音切れが無いか（Zero 2W の画面なしでは約 70 秒で 0 回。
  Pi 5 の車載モードでは 2026-11-29 に約 17 分、案内の SE と重ねても underrun の警告 0 回: `/data/log/9/dmesg.log`）

## FTAvn デーモン（`ftavn-daemon.md` §9）
- link の作りを変えた（2026-12-02: 「HU 側から始まった link を捨てる」をやめ、どの link も使って hello・最初の要求を 300 ms で見る。若い link が死んだら次の link を 2 s 空ける。spec §1.2 の起動窓）。
  実車で確かめる: 車載モードの起動から RCN までの時間（`/data/log/N/ftavnd.log`。前の作りは bind から 2.4 / 8.7 / 3.9 / 3.9 / 2.4 s、新しい作りの見込みは約 3.1 s、HU が窓に入らなければ約 1.1 s）、
  死んだ link が 2 本続かないこと（起動窓の終わりが最初の link の 2 s 後より遅ければ `link_spacing` を延ばす）、HU が点いたままの ftavnd の起動し直し（最初の link をそのまま使う。前の購読の RCN とすれ違わないか）、
  hello の連打が 2 本続けて hello に答えないときに出て回復すること

## ナビの測位（`nav-roadmap.md` Phase 4）
- 実 GNSS（記録・11-27 の走行は `nav-roadmap.md` Phase 4）の残り:
  - EKF（`src/nav/pose-ekf.hpp`、`tools/poseval`、`nav-roadmap.md` Phase 4）: 曲がったトンネル・長いトンネルを走ったら poseval で見る（記録の中の欠測を出す）。
    峠道の 60 s の欠測は地図に乗せないと使えない大きさ（トンネルの多い峠道を走ったら確かめる）
  - 受信機を替えたら（ATGM336H）遅れを測り直す（`poseval lag_pos_s=… lag_course_s=…`）
  - ATGM336H は 10 Hz: EKF の観測の重み（`pose-ekf.hpp` の `sigma_per_hdop`・`r_*`）は 1 Hz のテスト用受信機で合わせたもの。10 倍の観測を同じ分散で入れると、
    相関のある誤差を信じすぎる。ATGM336H の走行記録を poseval で見て合わせ直す
  - 2026-12 の ATGM336H の記録（`/data/log/15`・`16`）は全メッセージのせいで 3〜5 Hz（UART に載らない）。2026-12-05 に GGA + RMC だけにし、車載の cmdline に `console=tty1`
    （それまでカーネルのコンソールが ttyS0 だった）。次の走行で 10 Hz（受信機の UTC で 0.1 s 間隔）と `gnss.log` に NMEA 以外が混ざらないことを確かめる。
    起動直後に 26〜38 s 何も来ない区間があった（16・18・19）: コンソールを外して直るか見る。直ったら上の 2 つ（遅れ・重み）を 10 Hz の記録でやる
    （3〜5 Hz の 16 では EKF が位置の fix の半分を gate で捨て、リセット 314 回）

## ナビの到着予定
経緯と今の補正（`src/nav/eta-pace.hpp`）は `nav-roadmap.md` Phase 6。走行記録が増えたら `var/eta-analysis/1129/pace2.py` で再生して調整する。
- 探索時の予測を現実的にする（走行速度の係数、交差点の待ち時間、時間帯）。道路の種類ごとの係数は使わない（同じ種類でも速度がまちまち、地図の情報の正確さも分からない）

## Zero 2W（2026-11-25 の測定から）
- SD イメージ（`os/`、`docs/os-image.md`）: 新 SD の実機で動いた（カーネルの起動から最初のフレームまで 5.3 s、内訳は os-image.md）。短縮する（アプリ側は最初のフレーム 1.5〜1.8 s、HUD のオープニング終了 3.1〜3.4 s: 2026-11-25、HU、ページキャッシュなし。最小 Mesa・valhalla のモジュール化・一時的な読み込みを後回し）。HU で確かめる。`start_cd.elf`・fbdev_emulation=0 の効果を確かめる（late の優先度を最低にして 5.52 → 5.02 s、2026-11-27）
- KMS（`--display kms`）: HU の実機で 60 fps を確かめる（PC モニタ・1024×768 では 2026-12-02 に確認: `nav-roadmap.md` Phase 2）
