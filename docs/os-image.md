# SD イメージ（高速起動）

作成 2026-11-25。Pi Zero 2W 用の Arch Linux ARM イメージ。カーネルの起動から UI の 1 フレーム目までを 5 秒以内にする（`nav-roadmap.md` Phase 0-1 / Phase 8）。
ファイルは `os/`。現状は QEMU での試作で、実機では未確認。

## 構成
- **rootfs**: Arch Linux ARM の公式パッケージだけ（`pacstrap`、`linux-rpi`、mesa など）。init は daemonfs の barebone-init（`os/submodules/daemonfs`、submod で取得、静的リンク）と、その stage のシェルスクリプト（`os/etc/init/`）
- **パーティション**（MBR、ディスク ID `5660c0de`）:

  | # | 用途 | FS | 車載モード | 通常モード |
  |---|---|---|---|---|
  | 1 | `/boot`（ファームウェア・カーネル・`config.txt`） | vfat | マウントしない | rw |
  | 2 | `/` | ext4 | **ro**（ACC OFF で電源が切れても壊れない） | rw |
  | 3 | `/data`（設定・登録地点・ログ・地図。アプリの `--data` は `/data/sidecar`） | ext4 | rw | rw |

- **モードの切り替え**: Pi のファームウェアの `[gpio26=1]` 条件（`os/boot/config.txt`）。ファームウェアが選ぶので、init にバグがあっても通常モードには入れる（Zero 2W でジャンパの有無の両方を確認、2026-11-28）
  - GPIO26（ピン 37）を開放 → **車載モード**: `cmdline.txt`（`init=/usr/lib/s660/barebone-init ro quiet`、initramfs なし）、dwc2 は peripheral（HU）
  - GPIO26 を 3V3（ピン 17）につないで電源を入れる → **通常モード**: `cmdline-normal.txt`（systemd、rw、initramfs あり）、dwc2 は host。メンテナンス・`pacman -Syu`・地図の更新用。root はパスワードなし（ネットワークのサービスは有効にしていない）
  - GPIO26 を読むのは Zero 2W（`[pi02]`）だけ。Pi 5（`[pi5]`、開発用）はジャンパなしで常に通常モード（Pi 5 はジャンパをつけるとブートローダが赤 LED で止まる）。Pi 5 で車載モードを試すときは tryboot（下の「デバッグ」）
- **車載モードの init**: barebone-init が `/etc/init/1` → `2` → `3` を順に実行する（前の stage が終わったら次）
  1. `/etc/init/1`: `/etc/s660/fstab`（proc・sys・run・tmp・devpts と `PARTUUID=5660c0de-03` の `/data`）を `mount -a`。
     最初のフレームに要るモジュールを `modprobe -d /usr/lib/s660/modroot` で入れる（Zero 2W は `i2c_bcm2835` と `vc4`、
     Pi 5 は `i2c_brcmstb`・`v3d`・`vc4`（Pi 5 の vc4 は表示だけで、GL は v3d。`/proc/device-tree/compatible` の `bcm2712` で見分ける）。
     i2c は HDMI の DDC で、これがないと vc4 は HDMI をつながず、画面も音も出ない。udev がないので自動では入らない）。modroot はビルド時に展開したモジュールだけの木
     （カーネルに `MODULE_DECOMPRESS` がない）。両方の分の 22 個、QEMU は virtio-gpu。
     HDMI の音は `/etc/s660/app` が選ぶ（Zero 2W は `vc4hdmi`、Pi 5 は HDMI0 の `vc4hdmi0`）。Pi 5 の dwc2（USB-C）は overlay なしで OTG なので、HU のガジェットもそのまま
  2. `/etc/init/2`: `/etc/s660/app`（環境変数と引数を書いたシェルスクリプト。ボードごとの環境変数は `/data/sidecar/env` に書く。
     例: 開発用の PC モニタでは `NAV_DRM_MODE=1280x720`（720×480 だとちらつく）。HU では残しておいてよい: HU に 1280×720 のモードはないので、HU が勧める 720×480 のまま使う（ちらつかない: 2026-11-29））を、終了したら 1 秒後に起動し直すループで動かし、
     `/etc/s660/late`（Wi-Fi・ガジェットのモジュール、configfs、ftavnd、Wi-Fi の AP と sshd）を実行する。late は CPU・I/O の優先度を最低にして動かす（`nice -n 19 ionice -c 3`。アプリの起動と CPU・SD を取り合わない。ftavnd と sshd は元の優先度に戻す）。AP は `ap.sh`（`/usr/lib/s660/ap.sh`、SSID `HU`、パスワードは `/data/sidecar/ap.conf`）で、スマホの UI と保守用。つないだら `ssh mojyack@192.168.66.1`（鍵だけ。パスワードではログインできない）。出力は `/dev/kmsg`（`dmesg` でカーネルと同じ時刻軸）
     ログの保存（下の「ログ」）は init/2 がディレクトリを決め、late が `dmesg -w` と ftavnd の記録を始める
  3. `/etc/init/3`: 終了処理（`/data` のアンマウント）。barebone-init はそのあと電源オフ（`kill -USR2 1` していれば再起動）。
     stage 2 を終わらせるには `kill $(cat /run/s660-stage2.pid)`
- **時計**: タイムゾーンは JST（`/etc/localtime` → `Asia/Tokyo`、`build-image.sh` が作る）。Zero 2W には RTC がなく、車載モードには NTP もないので、
  システム時計はあてにならない。ナビの時刻（到着予想時刻・到着時刻）は GNSS の RMC の日時を使う（受信機が時刻を出すまでは不明で、到着予想時刻は「計測中」のまま。システム時計はどんな場合も使わない）
- udev・systemd・initramfs は、1 フレーム目までの経路に入らない。シェルは入る（stage 1・2、`mount`・`modprobe` 各 1 回）
- udev・systemd・initramfs・シェルは、1 フレーム目までの経路に入らない
- **ログ**（2026-11-28、製品でも既定で on）: UART のない車内で起きたことを通常モードで読むため、起動ごとに `/data/log/N/`（1, 2, …。RTC が無いので番号、
  前の最大 + 1）へ残す。`/data/sidecar/env` で切り替える:
  - `S660_LOG=on`（既定）/ `off`: off では `/data/log` に何も書かない（出力は `/dev/kmsg` だけ、ftavnd の `--log-dir` とアプリの `--gnss-log` も付けない）
  - `S660_LOG_MIN_FREE=2G`（既定。`K` `M` `G` か KiB の数）: late が起動時に、`/data` の空きがこれより少ない間、番号の小さい起動のディレクトリから消す
    （今の起動の分は消さない。値が読めないときは既定、`df` が失敗したら何も消さない）。走行中は消さない
  - 中身: `dmesg.log`（カーネル・init・アプリ・late。`dmesg -w`）、`ftavnd.log`（ftavnd の出力）、`drives/`（ftavnd の記録 drive-HHMMSS-N.jsonl）、
    `gnss.log`（GNSS を使うとき（`NAV_GNSS=none` 以外）、アプリの NMEA。ATGM336H の GGA + RMC・10 Hz で約 1.6 kB/s = 1 時間 6 MB）。ACC OFF の電源断で失うのは最後の停車の後の分（ftavnd が停車で `/data` を `syncfs` する: `ftavn-daemon.md` §3.5）。それより後は末尾が NUL になることがある（読むときは `tr -d '\0'`）
  - 量: 走行 1 時間で約 35 MB（ほとんど RCN の記録。2026-11-27 の 41 分で 21.8 MB）。`/data`（35 GB）で約 900 時間分
- **Bluetooth**（2026-12-15、Free3 のキー操作: `keyboard-control.md`）: Zero 2W 内蔵の Bluetooth（PL011 の serdev、`hci_uart`）。late が `hci_uart uhid hidp` を読み込み、
  専用の system bus（`dbus-daemon --system`）と `bluetoothd -n`（落ちたら 1 秒後に起動し直す。キーの報告はすべて bluetoothd を通る（uhid）ので優先度は通常に戻す）を動かす。パッケージは `bluez`（`build-image.sh`）。
  - ペアリングは通常モードで 1 回: Free3 をペアリングモードにして `sh os/pair-bt.sh`（`bluetoothctl --agent NoInputNoOutput` で `pairable on` → `scan le` → `pair` → `trust`。Free3 は BLE の HoG・Just Works）。鍵は root の `/var/lib/bluetooth/<アダプタ>/` に入り、車載モードは ro のまま読む。
    鍵はアダプタごとなので、同じ SD でも Zero 2W と Pi 5 はそれぞれペアリングが要る（Free3 は最後にペアリングした相手だけを覚えるはず: 未確認）。Zero 2W でも通常モードで `os/pair-bt.sh` でペアリングでき、車載モードでキー操作と画面出力は正常（2026-12-15）
    bluetoothd は `info` / `attributes` を書けないと毎回ログに出すが、再接続には要らない（Pi 5 で ro にして確認: bluetoothd の起動から入力デバイスまで約 2 s）
  - ペアリングの SMP（Secure Connections）は ECDH の鍵に `stdrng`（`drbg` モジュール）を使う。モジュールが読めないと「Pairing Failed: Unspecified reason」になる（2026-12-15、Pi 5 で起動中のカーネルのモジュールが更新で消えていた）
  - 切れた Free3 は、キーを押すとつなぎ直す（押してから入力デバイスまで約 3 s。起こしたキーは届かない: 2026-12-15 Pi 5）。bluetoothd を起動し直した直後は自分から来ることもある（約 2 s）。入力デバイスが現れるとアプリが拾う（`kms.cpp` の inotify。`/dev/input` は最初の入力デバイスで作られる）
- **GNSS**（2026-12-02）: UART（GPIO14/15、Zero 2W では mini UART の ttyS0。Bluetooth は PL011 のまま）は GNSS 受信機（ATGM336H）専用で、コンソールにしない
  （車載の cmdline は `console=tty1`、通常モードの serial-getty も出ない）。`console=` がないと device tree の stdout-path（serial0）がカーネルのコンソールになる:
  2026-12-05 までの車載モードはそうで、`/dev/console` への書き込み（`unix_chkpwd` のメッセージなど）が受信機の線に出て `gnss.log` にも混ざっていた。`enable_uart=1` は残す（mini UART のボーレートが従うコアクロックを固定する）。
  `/data/sidecar/env` の `NAV_GNSS` で選ぶ（`/etc/s660/app`）:
  - なし / `atgm336h`（既定）: ATGM336H を 115200 baud・100 ms ごとの測位・GGA と RMC だけ（アプリが読むのはこの 2 つ）にしてから使う（CASIC の PCAS01 / PCAS02 / PCAS03。保存しないので電源を入れ直すと 9600 baud・1 Hz・全メッセージに戻る）。
    全メッセージだと屋外（GPS + BeiDou で衛星 25 前後、GSV が 8 行）で 1 回の測位が約 940 バイトになり、115200 baud に 10 回 / s 載らず受信機が測位を間引いた（2026-12 の走行で 3〜5 Hz）。
    設定は 0.26 s かかるのでアプリと並行して行い、終わったら `/run/s660-gnss` を作る（アプリはそれを開く。開けなければ 1 秒ごとにやり直す）
  - デバイス（例: `NAV_GNSS=/dev/ttyUSB0 NAV_GNSS_BAUD=4800`、PL2303 のテスト用受信機）: 設定せずにそのまま読む
  - `none`: 受信機なし（ダミー GNSS）
  - 2026-12-02 の測定（Zero 2W の通常モード、115200 baud・10 Hz・全メッセージで 3.5 kB/s）: 60 s ずつ、無負荷と負荷あり（`yes` ×4、SD の読み出し、ssh で 300 MB）で
    エポックの抜け 0、チェックサムの誤り 0、ドライバの overrun（`/proc/tty/driver/serial` の `oe`）も増えない
- 車載モードの `/run` `/tmp` は tmpfs、root は ro。ログのほかに
  `/data` に書くのはアプリの状態だけ: `settings.json`（変わったとき。音楽の再生位置で、再生中は 10 秒ごと）、`places.json`（登録地点の編集時）、`music-cache.json`（ライブラリが変わったとき）

## 使い方
```sh
# 0. barebone-init のソース: (cd os && submod clone)
# 1. アプリをクロスビルド（sidecar/README.md）。ftavn/build-cross/ftavnd があれば一緒に入る
# 2. イメージ（作業ディレクトリは既定 ~/build/s660-work/os。SD 上のリポジトリには置かない）
sh os/build-image.sh                    # → ~/build/s660-work/os/s660.img（5 GB: boot 256M / root 4G / data 512M）
DATA=DIR sh os/build-image.sh          # DIR を /data/sidecar に入れる（地図など。既定は空 = スタブで動く）
# 3. SD に書く: doas dd if=~/build/s660-work/os/s660.img of=/dev/sdX bs=4M conv=fsync
#    data パーティションは SD に合わせて広げる（sfdisk で p3 を最後まで → resize2fs）
```
- 初回は `pacstrap` で rootfs を作る（約 1.9 GB）。2 回目からは `~/build/s660-work/os/root` を使い回し、init・設定・アプリ・イメージだけ作り直す
- 鍵は開発用 Pi の `/tmp/mnt/sd/usr/share/pacman/keyrings`、barebone-init のビルドの sysroot も `/tmp/mnt/sd`（`SYSROOT=` で変えられる）
- `linux-rpi` 6.18.65 には vc4 の不具合がある（BO の確保がすべて ENOMEM）。開発用 Pi にある修正版 `drm_dma_helper.ko`（`updates/`）を同じカーネル版のときだけコピーする。次のカーネルでは不要

## 開発用 Pi のクローン（2026-11-25 に作った SD）
新しい SD（115 GB）に、開発用 Zero 2W の rootfs のクローンと車載モードを入れた。通常モードは今の開発環境そのもの。
1. Pi に USB でつないだ SD を `sfdisk`（ディスク ID `5660c0de`、boot 256M / root 80G / data 35G）→ mkfs（data は lazy init なし）
2. Pi で `rsync -aHAXx --numeric-ids / /mnt/s660/root/`、続けて `/boot/`（約 45 分、USB の SD への書き込みで 10 MB/s）
3. ホストから NFS（crossmnt）越しに `sh os/install-car.sh /tmp/mnt/sd/mnt/s660/root`
4. アプリはリポジトリへのリンク: `/opt/s660/{sidecar,ui,ftavnd}` → `sidecar/build/sidecar`・`ui`・`ftavn/build/ftavnd`（Pi 5 のネイティブビルド。2026-11-26 に build-cross から変えた）。
   `/data/sidecar` の `map` `valhalla` は root の `sidecar/data/` へのリンク、`places.json` `settings.json` `music-cache.json` はコピー
   `/data/sidecar` と 3 つの JSON の持ち主は mojyack（2026-11-27、`doas chown mojyack:mojyack /data/sidecar /data/sidecar/*.json`。`build-image.sh` も uid 1000 にする）: 通常モードでユーザーで動かしても書ける。車載モードのアプリは root で動くのでそのまま書ける
   （書き込みは一時ファイル + rename なので、ディレクトリに書ければよい。root が書いたファイルも置き換えられる）
5. アンマウントの前に、ホストの NFS が submount を握るので Pi の `nfs-server` を再起動した

アプリを更新するときは通常モードでビルドの成果物を置き換えるだけ（車載モードの root は ro）。

## ftavnd の中継用 SD（2026-11-28）
車内に置いた Zero 2W は ftavnd だけを動かし（HU との USB はここで完結）、部屋の PC からは Wi-Fi 越しにソケットを使う。
USB そのものは中継しない（HU の癖がタイミングに敏感なため。HDMI の画面は部屋には来ない）。ファイルは `os/relay/`。
- SD: 119 GB、MBR、ディスク ID `f7a0c0de`（車の SD の `5660c0de` と違う ID にして、両方つないだときに root を取り違えないようにした）。p1 `/boot` 256M vfat（`FTAVN-BOOT`）、p2 `/` 残り ext4（`ftavn-root`）。`/data` はない
- 中身: Pi 5（開発用 SD）の `/` と `/boot` を `rsync -aHAXx --numeric-ids --exclude-from=os/relay/rsync-excludes` でクローンし、次を変えた（root 約 3.9 GB）
  - 省いたもの: `~/build`（リポジトリ・地図）、`~/working`、`~/mainline-kernel-backup`、`~/.cache`、Claude のデータ、`/srv/music`、車載モード（`/etc/s660`・`/usr/lib/s660`・`/opt/s660`）、pacman のキャッシュ、journal、coop のヘッダ
  - ビルド用のパッケージを削除（`pacman --root ... -Rns`: base-devel clang lld cmake meson ninja boost gdal geos libosmium libspatialite protobuf protozero rapidjson nlohmann-json python-osmium python-numpy jadx linux-rpi-headers dtc、依存を含め 1.8 GB。sudo も消えた、doas は残る）
  - `/boot`: `config.txt` は Zero 2W の通常起動だけ（GPIO26 の切り替えなし、dwc2 は常に peripheral、vc4 の overlay なし）。`cmdline.txt` は systemd・rw。initramfs なし（MMC と ext4 はカーネルに組み込み）
  - `/etc/fstab` は `/boot` だけ。hostname `ftavn-relay`、machine-id は作り直し（DHCP で別のアドレスになる）、ssh のホスト鍵は消した（初回の起動で sshdgenkeys が作る）。nfs-server は無効
  - ftavnd: `ftavn/build/{ftavnd,ftavnctl}`（静的リンク、strip）を `/usr/local/bin` へ。`ftavnd.service`（有効、落ちたら 3 s で起動し直す）: `--speed full-speed --mode vehicle --subscribe RCN:100 --log-dir /var/log/ftavn`
  - Wi-Fi（iwd の既知のネットワーク）・ユーザー・ssh の authorized_keys・sshd はクローンのまま
- 使い方（部屋の PC から）:
  ```sh
  ssh -N -o StreamLocalBindUnlink=yes -L /tmp/ftavn.sock:/run/ftavn.sock mojyack@ftavn-relay   # アドレスは DHCP
  ftavnctl --sock /tmp/ftavn.sock status
  sidecar --vehicle-socket /tmp/ftavn.sock ...
  ```
- ftavnd を更新するときは、ビルドして `/usr/local/bin` の 2 つを置き換え、`systemctl restart ftavnd`（最初に入れた版は `/usr/local/bin/*.orig`）
- 電源は ACC から PWR の端子へ（2026-11-28）。HU の USB から給電すると、HU が自分でリセットするとき（hello の連打の後）に Zero 2W も落ちる（`ftavn-daemon.md` §8.1）。
  root は rw なので、切る前に `doas poweroff`（落ちたときは直前約 25 s の journal と記録が消えた）
- 2026-11-28 に足したもの（`os/relay/`）: journal は RAM だけ（`journald-volatile.conf` → `/etc/systemd/journald.conf.d/volatile.conf`）、Wi-Fi の省電力を切る（`iwd-main.conf` → `/etc/iwd/main.conf`、実行中は `iw dev wlan0 set power_save off`）、国コード（`/etc/conf.d/wireless-regdom` の `WIRELESS_REGDOM="JP"` のコメントを外した。`set-wireless-regdom` の失敗が消える）、DHCP のホスト名を使わない（`network-hostname.conf` → `/etc/systemd/network/{20-wired,25-wireless}.network.d/hostname.conf`。networkd の「Could not set hostname: Access denied」が消える。次の起動から）、`hostname` コマンド（`pacman -S inetutils`。依存はすべて入っていて、inetutils だけが入った）
- 部屋での確認の結果は `ftavn-daemon.md` §8.1

## QEMU での確認
Pi のカーネルは QEMU の virt では動かず、QEMU の raspi3b には vc4 がない。そこで 2 通り:

| 確認すること | 方法 | 結果 |
|---|---|---|
| init・ro root・`/data`・アプリの画面 | `sh os/qemu.sh car`（virt + virtio-gpu、カーネルは `linux-aarch64` 7.3.6。イメージは `QEMU_KERNEL=~/build/s660-work/os/qemu-kernel` 付きで作る） | HUD が表示された（llvmpipe） |
| 通常モード | `sh os/qemu.sh normal` | systemd でログインまで。`/boot` `/data` は fstab でマウント |
| Pi のカーネルで initramfs なしに起動できるか | raspi3b + `kernel8.img` + `bcm2710-rpi-3-b.dtb`（イメージを 8 GB の qcow2 で包む: SD は 2 の累乗の大きさが要る） | mmcblk0p2 を ro でマウント → init → vc4 などの 17 個をロード → アプリを起動。vc4 のハードがないので表示は出ず、アプリが落ちて起動し直す（自作 init の版で確認） |

- `QEMU_APPEND=loglevel=7` で起動ログがシリアル（stdio）に出る。画面は QMP の screendump（`os/qemu.sh` の先頭のコメント）
- QEMU（TCG）の時間は実機の参考にならない。virt での記録: カーネル 2.85 s → init 開始 2.90 s → モジュール完了 3.00 s → アプリの最初のフレームを表示 5.65 s（llvmpipe の EGL 初期化 1.4 s を含む）
- init の比較（virt、2 回目以降の起動、init 開始から最初のフレームに要るモジュールまで）: 自作 C の init 0.10〜0.15 s、barebone-init + シェル 0.49 s。
  差は sh・mount・modprobe の起動で、TCG はユーザ空間が特に遅いので実機の差はこれより小さいはず。実機で測って、大きければ stage 1 を詰める
- 作ったばかりの data パーティションの最初のマウントが QEMU で 22 s かかった（2 回目からは 40 ms）。mkfs の lazy init をやめて 1.3 s。書き込み後の最初の 1 回だけ

## 実機（新 SD、2026-11-25）
- 最初は画面が出なかった: `i2c_bcm2835` を入れていなかったので vc4 が HDMI をつながなかった（`/sys/kernel/debug/devices_deferred` に `soc:gpu`）。上記のとおり修正
- 起動時間（車載の cmdline、PC モニタ 1080p、カーネルの起動から。ファームウェアの時間は含まない）:

  | 区間 | 時刻 | 所要 |
  |---|---|---|
  | カーネル → init | 2.42 s | 2.42 s（SD の認識が 2.39 s） |
  | stage 1（`/data` のマウント 3.07 s、vc4 3.57 s） | 3.59 s | 1.17 s |
  | stage 2 → アプリの main | 4.23 s | 0.63 s（コールドでの読み込み。late の brcmfmac と重なる） |
  | アプリ → 最初のフレーム | 5.31 s | 1.09 s |

- late の優先度（2026-11-27、tryboot の車載 + `s660.shell`、PC モニタ 1280×720、各 5 回の中央値。カーネルの起動から）:

  | | stage 1 | アプリの main | 最初のフレーム | brcmfmac | late の終わり（AP・sshd） |
  |---|---|---|---|---|---|
  | 前（late はすぐ） | 3.54 s | 4.21 s | 5.52 s（5.46〜5.69） | 4.10 s | 6.44 s |
  | アプリが 1 フレーム目を知らせ、late はそれを待つ（試した。やめた） | 3.54 s | 3.98 s | 5.04 s（5.00〜5.29） | 5.45 s | 7.18 s |
  | 優先度を最低に（すべて） | 3.54 s | 3.99 s | 5.02 s（5.00〜5.25） | 5.13 s | 6.89 s |
  | 優先度を最低に、ftavnd と sshd は戻す（今） | 3.54 s | 3.99 s | 5.02 s（4.97〜5.14） | 5.16 s | 6.95 s |

  最初のフレームが 0.5 s 早くなった（stage 2 → main 0.67 → 0.45 s、main → フレーム 1.31 → 1.03 s）。待つのと同じ効果で、late の終わりは 0.25 s 早い。
  brcmfmac（カーネルが読むファームウェア）も、モジュールの読み込みが idle クラスなので 1 フレーム目の後になる
- **デバッグ**: 通常モードから `doas reboot '0 tryboot'` で、1 回だけ `tryboot.txt` → `cmdline-debug.txt`（車載 + `s660.shell`）で起動する。
  コンソール（tty1。UART は GNSS 用）に root のシェルが出る。アプリのログは `dmesg`。次の起動は `config.txt` に戻る。
  車載モードのまま tryboot で起動し直す（続けて測る）: stage 2 を止めてから（stage 2 が終わると barebone-init は電源を切る）
  `kill -STOP $(cat /run/s660-stage2.pid); kill -TERM -1; sleep 2; umount /data; sync` のあと
  `python3 -c 'import ctypes;ctypes.CDLL(None).syscall(142,0xfee1dead,672274793,0xA1B2C3D4,b"0 tryboot")'`（`reboot(2)` の RESTART2）。1 行の `( ... ) &` にして、`trap '' HUP TERM` で自分は残す

## 未確認（実機で）
- 電源投入からカーネルまでの時間（ファームウェア）。HU での確認
- 短縮の候補: stage 1 の `/data` のマウントまで 0.65 s（sh・mount の起動、blkid）、カーネルの SD 認識まで 2.4 s
- `start_cd.elf`（`config.txt` でコメントアウトしてある）の効果と、vc4 KMS・HDMI 音声が動くか
- `drm_kms_helper.fbdev_emulation=0` で vc4 の初期化が速くなるか（fbcon も出なくなる）
