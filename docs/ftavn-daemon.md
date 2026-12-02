# FTAvn デーモン（ftavnd）

`proto/session.py` + `proto/drive_logger.sh` を置き換える C++ のデーモン。HU との FTAvn セッション（AOA・フレーム・ACK・再送・
分割・購読・立て直し）だけを持ち、使う側（HUD アプリ、CLI、調査用のスクリプト）とは Unix ドメインソケットで話す。
HUD の表示・ギア推定・単位の換算など、使う側の都合は入れない。プロトコルの正は `protocol-spec.md`。ここはデーモンの設計と使い方。

状態（2026-11-24）: 実装済み。単体試験とループバック（dummy_hcd + HU 役）で確認済み。実車での確認は §8。

---

## 1. 決めたこと（2026-11-24、ユーザーと）
| 項目 | 決定 |
|---|---|
| 置き場所と名前 | リポジトリ直下 `ftavn/`（独立した meson プロジェクト）。デーモン `ftavnd`、CLI `ftavnctl`、HU 役 `hu-sim` |
| アプリとの共有 | アプリの meson.build が `../ftavn/src/protocol/rcn.cpp` と `../ftavn/src/client/client.cpp` を直接ソースに入れ、相対 include で使う。`sidecar/src/vehicle/rcn.*` は `ftavn/src/protocol/rcn.*` に移した |
| ソケットの形式 | 1 行 1 JSON（`/run/ftavn.sock`、SOCK_STREAM）。バイナリは hex（ログと同じ） |
| 車両データの購読 | 起動オプションの購読（常に有効。クライアントがいなくても記録する）＋ クライアントの要求。種別ごとに最短の間隔で HU に出す |
| 動作モード | 起動オプション `--mode vehicle\|phone`（既定 vehicle = HDMI 用）と、実行中の `{"op":"mode"}` |
| 権限と起動 | root で動かす。車載モードは `os/etc/late` が起動し、終わったら 1 s 後に起動し直す（2026-11-28 ユーザー）。通常モード（開発）では手で動かす（systemd のユニットは置かない）。ソケットは 0666 |
| 範囲 | デーモン + 型付きの全メッセージ + ソケット + CLI + アプリの切り替え + ループバックの HU 役。実車は後のセッション |
| `proto/` | 当分残す（2026-12-02 ユーザー） |

## 2. ソース
```
ftavn/
  meson.build, submodules.txt（cutil, cutil-macros）, .clang-format → ../sidecar/.clang-format
  src/protocol/   アプリと共有する部品（ログも依存も持たない）
    bytes.hpp       LE の読み書き、hex、u32 加算
    frame.*         フレームの encode / decode（ストリームの組み立て、チェックサム）、hello、ACK
    messages.*      spec §3・§8 の全メッセージの型（payload の読み書き + JSON）、分割と組み立て、コマンド名の表
    rcn.*           RCN の全フィールド（rcn.py と同じ名前）。JSON、encode（HU 役用）
    sjis.*          Shift-JIS ⇔ UTF-8（iconv）
    protocol-test.cpp  単体試験（実機ログのフレーム、spec の例）
  src/client/     ソケットのクライアント（ブロックしない。アプリと ftavnctl）
  src/daemon/     ftavnd: gadget（configfs）、ffs（FunctionFS: ep0 と、AIO の bulk）、link（AOA・再列挙・bulk）、
                  session（要求・自動 ACK・既定の応答・購読・見張り）、server（ソケット）、recorder（JSONL）、main
  src/ctl/        ftavnctl
  tools/hu-sim.cpp  HU 役（libusb。ループバック試験用）
```
ビルド: `cd ftavn && ~/build/submod/submod clone && PKG_CONFIG_PATH=/usr/local/lib/pkgconfig meson setup build && ninja -C build`
（coop は /usr/local。`meson test -C build` で単体試験）。単一スレッド、coop のループ 1 本。

## 3. 動き

### 3.1 USB
- 起動: `modprobe libcomposite usb_f_fs`、configfs の `aoa` ガジェット（aoa_gadget.py と同じ）、`/dev/ffs-aoa` に FunctionFS、
  `18D1:4EE1` で UDC に bind。`max_speed` は `--speed`（既定 full-speed）
- ep0: AOA 51（2 を返す）/ 52（文字列）/ 53（START → 50 ms 後に unbind → `18D1:2D00` → 200 ms 後に bind）。それ以外は stall
- ENABLE（アクセサリのとき）で bulk を開く。**bulk はカーネル AIO（io_submit + eventfd）**: 書き込みが終わらない（HU が読まない）
  ときに 2 s で取り消せる。session.py の「write がブロックしてハングする」問題（spec §1.2）は起きない
- ZLP: 長さが MPS の倍数のフレームの後に長さ 0 の書き込み。MPS は `/sys/class/udc/<udc>/current_speed` から（full-speed 64、high-speed 512）
- 送信はすべて 1 本のキュー（フレームと ZLP の間に他のフレームが入らない）。65536 B 以上は送らない（拒否してログに出す）

### 3.2 セッション
- 状態: `down`（電話として bind、AOA 待ち）→ `accessory`（再列挙した、ENABLE 待ち）→ `hello`（hello を送った）→ `up`
- hello は 3 s ごとに送り直す（応答は 10 ms ごとに見る）。4 s 応答がなければ、HU が固まったとみて hello を 64 個続けて送る（固まった HU はこれで読み込みが溢れ、自分でバスをリセットして AOA からやり直し、次の link で応答する。spec §1.2）。
  30 s 応答がなければ down に戻して再列挙
- link が切れたら送信待ちの列を捨てる（hello の残りが次の link に出ると、正常な HU もリセットする）
- HU からの D フレームにはすべて ACK。値はコマンドごと（既定 `CSN=1`、`--ack` / `{"op":"ack"}` で変える）
- 既定の応答: CTR → CTN（`--tz` の時刻、既定 Asia/Tokyo）。CTR はアプリ（スマホ）モードの起動時だけ来る。システム時計が 2026 年より前（Zero 2W は RTC がなく 1970 から始まる）なら CTR を NACK(3, 拒否) して CTN を送らない。IMR → phone モードで、画面を握ったクライアントがいなければ `--image` の JPEG
- 要求: ID は 0〜255 の循環。ACK/NACK/UNK を 1 s 待ち、来なければ同じフレームを送り直す（既定 3 回 = 計 4 回、APK と同じ）。
  NACK と UNK は送り直さない。PSN の状態 1/3 は待たない（DAService）
- 分割（IMG/SND/SLR）: 断片ごとに ID を振り ACK を待つ。ACK 以外が来たら残りを送らない。2 つの分割送信は混ぜない（HU は dseq の順を厳しく見る）。
  256 断片を超えるもの（dseq が足りない）は送らない
- phone モード: hello の応答のすぐ後に PDI → PSN(0) → CDR（hu_start.sh / drive_logger.sh は 1 s 待っていた。実車では未確認）、3 s 以内に IMR が来なければ PSN(2)（hu_start.sh / drive_logger.sh と同じ）。
  vehicle モードでは PDI / PSN / CDR を送らない（送ると HU がスマホモードに入り、画像が来ないと RCN を止める）

### 3.3 購読
- 種別: `RCN` `VNN` `VSN` `ODN`（CNR の type 5/1/2/4、間隔 ms）と `CSI`（CSR、間隔は 100 ms 単位に丸める）
- 起動オプション `--subscribe TYPE[:MS]` と、全クライアントの `subscribe` を合わせ、種別ごとに最短の間隔。変わったときだけ HU に出す。
  最後のクライアントが外れて誰も要らなくなった種別は止める（mode 0）
- link up（hello の応答）のすぐ後に、全部をまとめて出し直す（RCN → VNN → VSN → ODN → CSI の順。spec §6.1 の二重スケジュールの癖のため）

### 3.4 見張り（drive_logger.sh の仕事）
| 状況 | 動作 |
|---|---|
| HU 側から始まった link の hello に応答が来た（ftavnd の起動後の最初の link、こちらの再列挙から 5 s 以上たって HU が AOA を始めた link = HU の電源断・起動の後、AOA START なしの ENABLE = HU が自分でバスをリセットした後。hello の連打の後もこれ） | 要求を何も出さずにすぐ再列挙する（HU 側から始まった最初の link は止まり、こちらから再列挙した link は止まらない。spec §1.2）。HU が RCN を流していれば（前の ftavnd の購読が HU に残っている）、RCN が来てその ACK を書いた直後に離れる（120 ms 待って来なければすぐ。RCN の途中で離れると HU が固まる: 2026-11-28 に 16 回中 2 回）。続けては 1 回だけ: その次の link はどこから始まっても使い、止まれば下の見張りに任せる。ただし hello の連打を送ったら、その後の link（HU が自分でリセットした link）はまた捨てる。捨てる link は hello の応答を 300 ms しか待たない（HU の起動直後の最初の link は hello に答えず読むのも止め、hello の書き込みが 5 s でタイムアウトしていた: IG の入れ直し 3 回中 2 回、2026-11-28）。ログ（INFO）と記録に `re-enumerating unused: <理由>`、status の `first_resets` に回数。捨てた link も `--log-dir` では短い 1 ファイルになる（そのまま、2026-11-28 ユーザー）。開発中に HU が点いたまま ftavnd を起動し直したときも 1 回入る（約 1.8 s。ユーザーが OK） |
| link の最初の要求に 300 ms ACK が来ない（実車の ACK は 0.5〜2.2 ms） | 止まった link とみてすぐ再列挙（書き込みのタイムアウト 3 s を待たない） |
| RCN を購読しているのに 3 s 来ない | CON を送る。応答があれば購読を出し直す（5 s に 1 回まで）。なければ下と同じ |
| link up から 10 s の間に、何も受信しないまま 1 s（購読の要求中は除く） | CON を 1 回だけ送り、応答がなければすぐ再列挙（上の再列挙の後の link が万一止まったとき。こちらの再列挙から 5 s 以内に HU が電源断から戻った link もここで見つかる） |
| 何も受信しないまま 5 s | CON を送る（キープアライブではなく生存確認。CON は ✅ ACK0） |
| 見張りの CON に応答があり、購読がある | 購読を出し直す（CON は HU の購読を消す。spec §3） |
| CON に 4 回応答がない / 書き込みが 2 s 終わらない / bulk の読み込みが 5 s 失敗し続ける | HU が消えた（電源断）とみなし、down に戻して再列挙。HU が起動すれば AOA から始まる |
| 再列挙後 10 s 構成されない | もう一度 down から |
| DISABLE（ホストからのリセット等） | bulk を閉じる。ENABLE が来れば bulk を開き直して hello から |
- 止め方: SIGTERM / SIGINT では、link が up なら上と同じく RCN の ACK の直後まで待ち（最大約 125 ms）、hello / up なら警告を出してから終わる。待つ前は HU が点いたままの SIGTERM 20 回中 3 回で HU が固まり（連打で戻って約 10 s）、待つようにしてから 12 回中 0 回（2026-11-28、中継用 SD）。SIGKILL は待てない。終わると ep0 が閉じてファンクションが消える（HU から見ると切断）。
  車では Pi も ACC から電源を取り、ftavnd は HU と同時に落ちるので、止め方は考えない。開発中に HU が点いたまま止めるのは SIGTERM でよい
  （2026-11-25: 約 3 s 後に起動し直したら AOA からやり直して RCN も戻った。HU の送信中に消えて固まっても、hello の連打で戻る: spec §1.2）

### 3.5 記録（JSONL）
proto/session.py と同じ形式（`app --vehicle-log` と `proto/hud/rcn_feed.py` がそのまま読める。確認済み）:
```
{"dir": "RX", "hex": "<フレーム>", "id": 185, "kind": "D", "seq": 65535, "len": 164, "cmd": "RCN", "dseq": 255, "value": 0, "payload": "<hex>", "t": 12.3456}
{"dir": "TX", "note": "req CNR", "hex": "<フレーム>", "t": 1.0012}     note: hello / req CMD / auto-ACK CMD / raw
{"dir": "TX", "note": "req IMG", "len": 30123, "hex": "<先頭 44 B>", "t": ..}   画像の本体は記録しない
{"dir": "RX", "err": "checksum mismatch", "hex": "<捨てたバイト>", "t": ..}
{"event": "link up: hello answered", "t": ..}                       デーモンの出来事（link、gadget、bulk のエラーなど）
```
- TX の `t` は書き込みが終わった時刻。HU の応答（ACK、hello への UNK）が 0.1〜0.3 ms 先に記録されることがある
- `--log-dir DIR`: bulk を開くたび（HU の接続ごと）に `drive-HHMMSS-N.jsonl`（ローカル時刻、N は起動からの通し番号）。`t` はファイルを開いてからの秒
- `--log FILE`: 1 つのファイルに追記
- どちらも、開いたときに `{"event": "open: monotonic <s> boot_id <id>", "t": 0}` を書く（`t` = 0 の CLOCK_MONOTONIC と起動の ID）。
  アプリの `--gnss-log` も同じ時計なので、同じ起動の RCN と GNSS を並べられる（車載モードの時計は 1970 年から始まる）
- 停車で `syncfs`（2026-12-02）: 記録中に RCN の speed が 10 km/h 以上になった後 0 になったら、記録のファイルシステムをディスクに書き出す（別スレッド、
  前の書き出しが終わっていなければ飛ばす。ログ（INFO）に `stopped: synced in N ms`）。電源断で記録の末尾が NUL になり、最後の書き込みから 20〜30 s 分が
  消えていた（2026-11-29 の `/data/log/9`・`10`。ext4 の遅延割り当て）ので、失うのを最後の停車の後だけにする。同じ `/data` の `gnss.log`・`dmesg.log`・`ftavnd.log` も書き出される。
  確認（2026-12-02、x86、dummy_hcd、`hu-sim --rcn-log var/captures/drive3/drive-150631-1.jsonl --rcn-from 2550`）: 停車の RCN で 1 回だけ書き出し、未 ACK 0

## 4. ソケット
`/run/ftavn.sock`、0666。1 行 1 JSON オブジェクト（UTF-8、`\n` 区切り）。1 行 16 MB まで。つないだ直後に
`{"ev":"hello","version":1,"link":"up","mode":"vehicle"}` が来る。

### 4.1 要求（クライアント → ftavnd）
`tag`（任意の JSON 値）を付けると、応答の `re` に同じ値が入る。要求はそれぞれ並行に処理される（遅い要求が他を待たせない）。

| op | 例 | 応答 |
|---|---|---|
| `watch` | `{"op":"watch","cmds":["RCN","CSI"],"decode":true,"tx":false}` / `"cmds":"*"` | ok。以後、選んだコマンドの `rx`（`tx` なら送信も）が来る |
| `send`（型付き） | `{"op":"send","tag":7,"cmd":"CNR","fields":{"mode":2,"interval":100,"type":5}}` | ACK / NACK / UNK / timeout / error |
| `send`（生） | `{"op":"send","cmd":"XYZ","payload":"0102"}`（知らないコマンドも）。`"dseq":N` でその 1 フレームだけ | 同上 |
| `image` | `{"op":"image","file":"/tmp/a.jpg"}` / `"jpeg":"<hex>"`、`x y w h screen_id max_frame` | 同上（`fragments` = ACK された断片数） |
| `raw` | `{"op":"raw","frame":"<hex>"}`（そのまま書く。応答は待たない） | sent |
| `subscribe` / `unsubscribe` | `{"op":"subscribe","type":"RCN","interval":100}` | ok |
| `mode` | `{"op":"mode","mode":"phone"}` | ok（vehicle → phone で link up なら PDI/PSN/CDR を送る） |
| `claim` | `{"op":"claim","image":true}`（IMR に既定の画像を返さない。切断で解ける） | ok |
| `ack` | `{"op":"ack","cmd":"PNT","value":2}`（自動 ACK の値） | ok |
| `status` | | `status`: link, mode, speed, rcn_hz, 受信・送信数, 購読, クライアント数, ログ, AOA の文字列 |
| `messages` | | 全コマンドの方向・長さ・名前・既定の fields |
| `reset` | 再列挙して down に戻す。HU の送信と重なると固まるが、hello の連打で戻る（spec §1.2）。調査用 | ok |

- `fields` を省いたフィールドは既定値（CNR なら RCN を 100 ms、PDI / PSN なら drive_logger.sh と同じ値）。各メッセージの fields は `ftavnctl messages`
- 分割するコマンド（IMG/SND/SLR）は、`fields` か `payload`（ヘッダ + データ + チェックサムの論理 payload）を渡すとデーモンが分割する

### 4.2 応答と通知（ftavnd → クライアント）
```
{"re":7,"result":"ACK","value":0,"ms":4.1}                     value: ACK の結果値（PSN は 1）
{"re":7,"result":"NACK","cause":4,"ms":3.0}                    cause: 1 チェックサム 2 サイズ 3 拒否 4 順序
{"re":7,"result":"UNK","reason":201,"cmd":"XYZ","ms":2.2}
{"re":7,"result":"timeout","attempts":4,"ms":4003.0}
{"re":7,"result":"error","message":"link down"}
{"ev":"rx","cmd":"RCN","kind":"D","id":12,"dseq":255,"value":0,"t":123.4,"payload":"<hex>","fields":{"engine_speed":2110,...}}
{"ev":"rx","cmd":"NACK","kind":"N","id":3,"cause":2,"payload":"","t":..}
{"ev":"tx",...}                                                watch の "tx":true のとき（画像は除く）
{"ev":"link","state":"up","mode":"vehicle"}                     link とモードが変わったとき（全員に）
{"ev":"dropped","count":12}                                     読むのが遅く、rx を捨てた（キュー 4 MB を超えた）
```
- `t` はデーモンの起動からの秒。`fields` は `decode`（既定 true）で、知っているコマンドだけ。RCN の fields は rcn.py と同じ名前、
  全バイト 0xFF のフィールドは null
- 遅いクライアントは rx を捨てられる（応答と link は捨てない）。デーモンと他のクライアントは止まらない

### 4.3 手で叩く
```sh
echo '{"op":"status"}' | socat -t1 - UNIX:/run/ftavn.sock
socat - UNIX:/run/ftavn.sock          # 1 行ずつ打つ: {"op":"watch","cmds":["RCN"]}  {"op":"subscribe","type":"RCN"}
```

## 5. ftavnctl
```
ftavnctl [--sock PATH] status | messages
ftavnctl send CNR mode=2 interval=100 type=1          # KEY=VALUE（VALUE は JSON か文字列）
ftavnctl send PSN state=2
ftavnctl send XYZ --hex 0102                          # 生の payload
ftavnctl image a.jpg [--max-frame 1024]
ftavnctl raw <フレームの hex>
ftavnctl watch [CMD ... | *] [--tx] [--no-decode]     # Ctrl-C まで JSON を出し続ける
ftavnctl subscribe RCN 100                            # 動いている間だけ購読して表示
ftavnctl mode phone
ftavnctl json '{"op":"send","cmd":"LTN","fields":{"texts":["一","二"],"restricted":[1]}}'
ftavnctl decode var/captures/s7.jsonl [RCN ...]       # オフライン: ログの RX フレームを型付きで 1 行ずつ
```

## 6. アプリ
- `--vehicle-socket [PATH]`（省くと `/run/ftavn.sock`）: ソケットから RCN を受ける（`sidecar/src/vehicle/ftavn-feed.*`）。
  RCN を 100 ms で購読し、payload を自分で解読する（`decode:false`）。毎フレーム、ブロックしない読み込み。デーモンがいない・再起動したときは 1 秒ごとにつなぎ直す
- `--vehicle-log FILE`（記録の再生）は残した。`--vehicle-follow DIR`（JSONL の追いかけ）は消した

## 7. 試験
- 単体: `meson test -C ftavn/build`（`protocol-test`）。spec の hello と UNK、session.py が実車に送ったフレーム（PDI、PSN、CNR、CSR、CTN、ACK）と
  バイト単位で一致、実車から受けたフレーム（CDI、CSI、VNN、ODN、CSN、IMR、NACK）の解読、RCN、分割と組み立て（65535 / 1024 B、チェックサム、
  順序の誤り、256 断片の上限）、Shift-JIS（LMN、LTN、PDI）、全メッセージの既定値の往復
- RCN の照合: `ftavnctl decode var/captures/drive3/drive-150631-1.jsonl RCN` と rcn.py で 4014 件の全フィールドが一致
- ループバック（dummy_hcd）:
  ```sh
  make -C /usr/lib/modules/$(uname -r)/build M=$PWD/proto/dummy_hcd modules && doas insmod proto/dummy_hcd/dummy_hcd.ko
  doas ftavn/build/ftavnd --udc dummy_udc.0 --sock /tmp/f.sock --log-dir /tmp/logs [--mode phone --image a.jpg]
  doas ftavn/build/hu-sim --rcn-log var/captures/drive3/drive-150631-1.jsonl [--rcn-from 2950] [--duration 30]
       [--off-at 15 --off-for 8] [--drop-rcn-at 7] [--stall-link 2] [--quiet]
  sidecar/build/sidecar --vehicle-socket /tmp/f.sock          # アプリまで通す
  ```
  hu-sim: AOA → hello に UNK(201,"ZZZ") → 要求に ACK（PSN は 1）→ CNR/CSR/ODR で RCN（記録から）・VNN・VSN・ODN・CSI を流す。
  PSN(0) の後は ADR・CSN、CDR の後は CDI・IMR・CTR（スマホモード）。IMG を組み立てて検査。デーモンが CSN に 1 で ACK したか数える。
  `--off-at` で電源断（無音）→ `--off-for` 秒後に AOA からやり直す。`--drop-rcn-at` で RCN の購読を忘れる（HU の癖の再現）。
  CON には ACK するが CNR の購読（RCN・VNN・VSN・ODN）を消す（spec §3）。`--stall-link SEC` で、起動（hu-sim の開始・電源断の後）後の最初の link が
  hello から SEC 秒で黙り、次の要求を読んで ACK せず、それ以上読まない（spec §1.2）。こちらが再列挙すれば次の link は正常。
  確認（2026-11-26、x86、`--subscribe RCN:100 --stall-link 2`）: 黙ってから 1 s で CON → 応答なし → 再列挙、約 2.4 s で RCN が戻る。
  確認（2026-11-28、Pi 5、最初の link をすぐ再列挙、`--subscribe RCN:100`）: `--stall-link 2` で最初の link は hello の応答の 13 ms 後に CNR を出さずに再列挙、
  次の link の RCN の購読の ACK は最初の link up の 1.8 s 後（同じ試験で前の ftavnd は 5.8 s: hu-sim は CNR に ACK してから 2 s で黙るので RCN の見張りで見つかる。
  実車は CNR で止まる）、stalls=0。`--stall-link` なしでも 1 回だけ再列挙し、その後 26 s 1 本の link のまま（RCN 273、未 ACK 0）。
  `--off-at 15 --off-for 15 --stall-link 2`: こちらの再列挙の 8.7 s 後に AOA → その link も再列挙 → 次で RCN（stalls=0）。
  `--off-for 8` では HU が再列挙の 1.6 s 後に戻るので「こちらの link」とみなし、止まって見張りの CON で再列挙した（実車では Pi も ACC から電源を取るので起きない）。
  確認（2026-11-28、Pi 5、RCN の直後に離れる・最初の要求の ACK を 300 ms で見る・hello の応答を 10 ms ごとに見る）: `--stall-link 2` あり・なしとも stalls=0、未 ACK 0。最初の要求（CNR）が link up の 3 ms 後になった（前は 100 ms 後）。SIGTERM は RCN の ACK の 4 ms 後に離れ、0.17 s で終わる。連打の後の link・最初の要求の ACK が来ない link は hu-sim で作れず、実車（§8.1）でだけ確認
  hu-sim は固まった HU（hello の連打）と HU が自分でバスをリセットする動き（AOA START なしの ENABLE）を再現できず、その経路は未確認。sidecar（Wayland）まで RCN が届いた
  正常な link に ftavnctl で CON → RCN が止まり、ftavnd が 1.1 s で出し直す
  hu-sim は RCN が ACK 待ちの間か、次の RCN の 3 ms 前以内に着いた要求を処理するが ACK しない（spec §2.4、summary の `crossed RCN`）。
  ftavnd は RCN が流れている間、要求を次の RCN まで待たせる（`rcn_gap`）。確認（2026-11-26、x86、`--subscribe RCN:100`）:
  ODR を 300 回ランダムな間隔で → 修正前はすれ違い 33 回（ODR が重複して 327 回処理され、1 s 後の送り直しも同じ位相ですれ違って 4 回とも timeout）、修正後 0 回（最大 22 ms）。
  IMG（263 KB、8 KB 断片と 64 KB 断片を各 20 回）→ 修正前は断片の送り直しで NACK(4) になり 8 枚だけ、修正後 40 枚とも成功（8 KB 断片 33 個で 37 ms、64 KB 断片 5 個で 160 ms）

## 8. カバーしたメッセージ（2026-11-24）
| | コマンド |
|---|---|
| 実機のバイト列で確認（単体試験で、実車ログのフレームと一致・解読） | TX: PDI, PSN, CNR, CSR, CTN, ACK, hello / RX: CDI, CSI, VNN, ODN, CSN, IMR, CTR, ADR, RCN, UNK, NACK |
| ループバックで確認（hu-sim との送受信） | TX: hello, PDI, PSN, CDR, CNR（開始・停止）, CSR, CTN, CON, IMG（分割 65535 / 1024 B、153 KB）, LTN（Shift-JIS）, 知らないコマンド（→ UNK）, 自動 ACK（CSN=1） / RX: UNK(ZZZ), ACK, ADR, CSN, CDI, IMR, CTR, RCN, CSI。流れ: phone モードの手順、IMR→IMG、CTR→CTN、購読の和と停止、RCN の再購読、HU の電源断→再列挙→再接続、CON で消えた購読の出し直し、起動後の最初の止まる link の再列挙（止まるのを待たずに、2026-11-28）、アプリまでの RCN |
| 未試験（APK のレイアウトどおりに型を作り、単体で往復のみ） | SND, SCK, PLY, SER, BEP, SSR, SSN, SEN, ASR, SLR, LMN, LEN, LNN, HW1, PNT, AKR / GTN, ODR, VNN, VSN, ODN（実車では session.py で確認済み。ftavnd では未通し） |
| ftavnd 自体の実車確認 | 2026-11-25（Pi 5、full-speed、ACC）: AOA → hello → up → CNR → RCN 10 Hz、CON、HU が自分でリセットした後の止まる link の検出と再列挙（約 2.5〜3 s、4 回）、HU が点いたままの SIGTERM → 起動し直し（1 回）、固まった HU の hello の連打での回復（2 回）。2026-11-27（Pi 5、走行 7.5 km）: エンジンをかけた状態で 1 本の link が 41.7 分切れず（RCN 24966 件、間隔は最大 0.116 s）、sidecar が RCN を受けて HUD を表示。HU の起動後の最初の link が止まり（CNR の書き込みが 3 s でタイムアウト）、再列挙で戻った（bind から RCN の購読の ACK まで約 5.5 s）。HU の電源の入り切りは試さない: Pi も ACC から電源を取るので、IG OFF・クランキングでは HU と Pi が一緒に落ち、通常の起動と同じになる。残りは §9 と todo.md |

名前に「(仮称)」とあるもの（SND など）は、spec に名前がなく、ここで付けた仮の名前。

### 8.1 中継用 SD での確認（2026-11-28、Zero 2W、エンジンをかけた状態、full-speed。記録は中継用 SD の `/var/log/ftavn/`、写しは `var/relay-logs/`）
- **HU が点いたままの停止と起動し直し**（`systemctl restart` = SIGTERM、`systemctl kill -s KILL`、systemd が 3 s 後に起動し直す）:
  - HU は前の ftavnd の RCN の購読を覚えていて、新しい ftavnd の最初の link に、こちらが何も出さないうちに RCN を送ってくる（link を開いてから 2〜100 ms）
  - 修正前（`drive-1039*`〜`1043*`、16 回）: 13 回は最初の link を捨てて次の link で RCN（最初の link を開いてから約 1.5 s）。
    2 回は最初の link を捨てる再列挙（hello の応答の 0.1 s 後、RCN が流れている最中）で HU が固まり → hello の連打 → HU が自分でリセットした link を「続けては 1 回だけ」で使ってしまい、
    CNR に ACK が来ずに止まった。1 回は停止そのもの（SIGKILL）で固まり、連打の後の link を捨てて 10.2 s で RCN
  - 修正（§3.4）: RCN の ACK の直後に離れる、連打の後の link は捨てる、最初の要求の ACK を 300 ms で見る、hello の応答を 10 ms ごとに見る
  - 修正後（`drive-1051*`〜`1055*`、16 回）: 止まった link 0。11 回は RCN の直後に離れて次の link で RCN（次の link は最初の link を開いてから 1.29〜1.37 s、その CNR は link up の 11 ms 後、ACK まで 1 ms）。
    5 回（SIGTERM 3、SIGKILL 2）は停止そのもので HU が固まり、連打 → 捨てる → 10.1 s で RCN
  - SIGTERM でも RCN の直後に離れるようにして（`drive-1056*`〜`1058*`、12 回）: 固まり 0、12 回とも約 1.4 s で RCN
- **RCN が流れている間の要求**（spec §2.4）: `ftavnctl subscribe VNN/VSN/ODN/CSI 1000` の開始・Ctrl-C を各 20 回（`drive-102805-2`）。
  要求 161（CNR 121、CSR 40）すべてに ACK（0.5〜2.2 ms）、送り直し 0、NACK 0。要求は RCN の ACK の 0.2〜80 ms 後（中央値 27 ms）で、次の RCN までに収まっている
- **未試験メッセージ**（spec §8）: SER、LEN(0)、LMN（2 件、「テスト」）、LTN（2 件）、LEN(0) とも ACK（値 0）。LTN の後 HU は RCN を止めた（購読を消した。CON と同じ）。
  見張りが 3 s で CON → 購読を出し直して戻った。LMN だけでは止まらなかった。HU の画面は見ていない
- **Wi-Fi 越し**: ソケットの RCN の遅れは p50 +0.5 ms、p90 +6.7 ms、p99 +153 ms、最大 +506 ms（最小を 0 とした相対値、600 件）。
  ping 1029 回で 4 回応答なし、RTT p50 2 ms・p99 32 ms・最大 529 ms。wlan0 は -66〜-72 dBm、省電力 on。ssh のトンネルは切れなかった。省電力を切ると p50 +0.3 ms、p90 +2.8 ms、p99 +20 ms、最大 +69 ms（600 件）
- **アプリ**: Pi 5 の sidecar（`--vehicle-socket /tmp/ftavn.sock`、`--display none --record`）で HUD に実車の値（ブースト -58 kPa、水温 88 ℃、14.2 V など）。
  トンネルを切ると「ftavnd closed the connection」→ 1 s ごとにつなぎ直し、張り直して 0.07 s で RCN が戻った
- **IG の入れ直し**（エンジンはかけず IG OFF → ON。中継の Zero 2W は先に `doas poweroff`。bind は起動から約 14 s、HU の起動中。時間は bind から RCN の購読の ACK まで）:
  | 回 | 最初の link | RCN |
  |---|---|---|
  | 1（修正前） | hello に応答なし → hello の書き込みが 5 s でタイムアウト → 再列挙 | 7.40 s |
  | 2（修正前） | hello に応答 → すぐ再列挙（RCN は来ず 120 ms 待っただけ） | 2.44 s |
  | 3（修正前） | 1 と同じ | 7.37 s |
  | 4（hello を 300 ms で諦める） | hello に応答なし → 300 ms で再列挙 | 2.64 s |
  | 5（同） | 4 と同じ | 2.62 s |
  | 6（同、phone モード） | 4 と同じ。RCN の購読は IMR を 3 s 待った後 | 5.66 s |

  次の link（こちらの再列挙）はどの回も止まらなかった（10:17 の止まり方は再現せず。止まっても最初の要求の ACK を 300 ms で見る）。前の約 5.5 s（2026-11-27、Pi 5）より約 3 s 早い。journal は `var/relay-logs/igN/`
- **音声**（HU で耳で確認）: BEP の tone 0〜3 は 4 つとも鳴った。SND（id、データ）→ PLY(id, last=1) で、**MP3（22.05 kHz モノラル 64 kbps）は鳴り、WAV（16 kHz 16 bit PCM）は鳴らない**（どちらも ACK）。
  SCK(id) は ACK の値 1（データがある? 無い id は未確認）。PLY の途中の SER で止まった。SSR(sel=1) は ACK、見て分かる変化なし。SEN（再生終了）は来なかった
- **目的地**: SLR はデータ（空、ASCII 10 B、0 埋め 64 B）によらず UNK(201)
- **リスト**: LMN + LTN（3 件）は ACK、画面には何も出ない（vehicle モード）
- **HU の操作**: ボタンを押しても HU からは何も来ない（RCN だけ）。この HU はタッチなし
- **phone モード**: PDI → PSN(0) → CDR に ADR・CSN(1)・CDI（comm 0、480×272、`39100TDJJ110M1010100`）、3 s で PSN(2) → ADR・CSN。**IMR は来ず、画像は ACK されるが表示されない**。
  ユーザーが HU で「スマートフォン連携設定 > 接続方式設定 > USB 接続」を選んでも、link を張り直しても、HU の起動から phone モードでも同じ。HU に「アプリ」の画面・ソースはない。
  2026-11-22 は「スマホモードを開始します。接続方法を選択してください」が出て IMR が来た。そのときの CDI は通信方式 1、今は 0。PDI・PSN のバイト列は 11-22 と同じ（ID とチェックサムだけ違う）。
  HDMI を抜いても、HDMI なしで HU を起動しても、HU 側から始まった link をそのまま使っても（`--keep-first-link`、USB の抜き差し 5 回）同じ。USB を挿すと HU の右上に USB のアイコンが出てすぐ消える。
  HU 側の状態（通信方式の設定・記憶）によると思われる。`--keep-first-link` で使った HU 側の link は、2 本が hello に答えず（連打で回復）、2 本が最初の要求に ACK せず止まった（捨てる理由の裏付け）
- **電源**: 中継の Zero 2W を HU の USB から給電していたとき、HU が固まって ftavnd が hello を連打した後に Zero 2W が落ちて起動し直した（10:27、journal の最後の 25 s と記録が消えた）。
  HU が自分でリセットするときに VBUS も切ると思われる。その後 ACC から給電

## 9. 残っていること
- phone モード: PDI → PSN(0) → CDR と IMR が来ないときの PSN(2) は実車で確認、IMR が来ず画像は未確認（§8.1）

実車での最初の確認（ユーザーが車にいて、確認を取ってから）:
```sh
# session.py / drive_logger.sh が動いていないこと。HU は電源を切っておくか、切ってから始める
doas env FTAVN_LOGLEVEL=info ftavn/build/ftavnd --speed full-speed --subscribe RCN:100 --log-dir /data/log/drives
# IG ON → AOA → link up → RCN 10 Hz（ftavn/build/ftavnctl status の rcn_hz）
sidecar/build/sidecar --display kms --vehicle-socket
# 止めるのは IG OFF の後
```

### Pi 5 の通常モード
- dwc2（USB-C）は通常モードでも peripheral（`os/boot/config.txt` の `[pi5]`）。起動したときから `/sys/class/udc` に `1000480000.usb` があり、
  そのまま ftavnd を動かせる（2026-11-27。それまでは configfs の device-tree overlay で実行中に切り替えていた）
- sway が HDMI を持っているとアプリは KMS（DRM master）を取れない。sway の中で動かすと Wayland の窓になる（2026-11-25 の走行はこれ）
