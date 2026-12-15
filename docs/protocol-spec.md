# Honda / DENSO TEN center display USB protocol (FTAvn over AOA)

Target HU: the S660 center display (AOA model `39100TDJJ110M1`, CDI part number `39100TDJJ110M1010100`, E-code `TDJA`, MW 5.1.0, 480x272).
Reference APK: `ref/Honda+Audio連携アプリ+Android10対応バー_5.1.4x.apk` (package `jp.co.denso.ten.connecting.middleware.forHonda`, code in `jp.co.fujitsu.ten.*`).
Decompile with `jadx -d <out> <apk>` (copy the APK to an ASCII file name first).

Marks: **✅** = observed on the real car (6MT) / **APK** = static analysis only / **?** = not settled.

---

## 0. Summary for implementers

1. Connect the Pi to the HU as an AOA accessory (gadget) -> the HU sends AOA 51/52/53 -> re-enumerate as 18D1:2D00 ✅
2. Send the `ZZZ` hello on bulk (the HU answers UNK(201,"ZZZ"); that is normal) ✅
3. `PDI` -> `PSN(state=0)` -> the HU sends `ADR`, `CSN(1)` -> **ACK CSN with the value 1** (0 means "app not running" to the HU) ✅
4. The first time only, the HU asks "スマホモードを開始します。接続方法を選択してください" (start smartphone mode, choose the connection) -> the user picks yes -> USB ✅
5. The HU sends `CDI`, `IMR`, `CTR` -> answer `CTN` (time) and `IMG` (JPEG) -> **the image is shown** ✅
6. `CNR(mode=2, interval=100, type=5)` makes the HU send `RCN` (driving data, boost included) every 100 ms ✅ (works without the smartphone mode)
7. **ACK every D frame from the HU**. **Send a ZLP after a transfer whose length is a multiple of the MPS**. **A frame is at most 65535 B** ✅

Prerequisite: HU setting "smartphone connection -> connection method -> USB". **The setting takes effect only after the USB is reconnected**
(when unset / not applied, the HU ACKs every request but pushes no data) ✅

---

## 1. USB / AOA layer

### 1.1 Roles
HU = USB host, Pi = device (AOA accessory). The Pi's dwc2 is used through configfs + FunctionFS (`proto/README.md`).

### 1.2 AOA negotiation ✅
The phase-1 VID:PID `18D1:4EE1` (Google) is accepted (no VID/PID filter on the HU side observed).
AOA control requests the HU sends:

| req | content | value seen |
|----|------|------|
| 51 GET_PROTOCOL | we answer 2 | — |
| 52 SEND_STRING idx0 manufacturer | | `HONDA/06` |
| 52 idx1 model | | `39100TDJJ110M1` |
| 52 idx2 description | | `連携ライブラリ` |
| 52 idx3 version | | `1.00` |
| 52 idx4 uri | | `` (empty) |
| 52 idx5 serial | not sent | — |
| 53 START | -> re-enumerate as 18D1:2D00 | — |

- After re-enumeration: one bulk IN/OUT pair (MPS 512 at high-speed, 64 at full-speed).
- The HU loses power with the engine (S660) and starts over from AOA on every boot ✅.
- A write in flight at re-enumeration / disconnect can block forever on FunctionFS (`proto/session.py` hangs on it; ftavnd uses AIO with a timeout).
- **HU wedge**: if our USB side vanishes while the HU is sending a D frame (RCN etc.), the HU afterwards still does AOA and reads bulk,
  but sends nothing (no answer to hello or requests, no ACK) until it is power cycled; it does not recover by itself (watched for over 4 min).
  - Reproduced by stopping reading while RCN flows (SIGSTOP; the HU's write stalls), then killing and restarting the session (2/2).
    A plain SIGKILL / SIGTERM wedges it only when it overlaps an HU write.
  - No effect: resending hello (with other IDs), requests, 70 KB of filler, 256 ACKs at 50 ms, re-enumeration (also at full-speed, also after 15 s detached).
  - **Recovery: send 30-60 small frames back to back** (64 hellos, or ACKs). The HU reads 27-63 of them, stops reading, suspends the bus
    ~50 ms later, disconnects 1.5 s later and starts over from AOA by itself; the new link answers hello (cable and HU power untouched, 3/3).
    A healthy HU is reset the same way, so send the burst only when hello is not answered. The wedge survives re-enumeration while the
    start-window dead link (below) does not, so ftavnd sends the burst only after two links in a row ignore hello (ftavn-daemon.md §3.2).
- **HU start window: for ~1.5 s after the HU (re)starts its USB side, links die.** After the HU boots or resets its bus by itself
  (e.g. after the hello burst), a link opened within ~1.5 s of the first link reads hello or the next request, does not answer,
  and reads nothing more. Where it stops varies: reads hello without answering; answers hello and reads nothing more; answers hello,
  reads a request and never ACKs it. It never comes back (still silent 3 s later). Links opened after the window are healthy (stay up for tens of minutes).
  | case | first link (time T) | link at T+1.4 s | link at T+1.6-5 s |
  |---|---|---|---|
  | car-mode boot (T ~1.0 s after bind) | answers hello | healthy 2, dead 3 (no hello answer 1, no CNR ACK 2) | healthy 3/3 |
  | bind while the HU had long been up and waiting | answers hello, does not read the CNR 0.1 s later | — | healthy (T+4.4 s) |
  | IG off -> on (7 times) | no hello answer 4, answers 3 | healthy 2, dead 1 (does not read the CNR) | healthy (T+1.57 s x4, T+5.8 s x1) |
  | after the HU reset itself from the hello burst | answers hello, no ACK for the first request (4/4) | healthy 5/5 (T+1.4 s) | — |

  The window ends around T+1.4-1.6 s. When ftavnd restarts while the HU stays on (the HU does not restart its USB side), the first link is healthy.
  In phone mode, when the HU re-established the link by itself (SUSPEND -> disconnect -> AOA), the next link was healthy (3/3).
  ftavnd uses every link, watches the hello answer and the first request's ACK for 300 ms and re-enumerates at once when they do not come;
  when a young link (open < 2 s) dies, it delays the bind so the next link opens no earlier than 2 s after the previous one (ftavn-daemon.md §3.4).
  The "CNR right after link up is sometimes ignored" that `drive_logger.sh` waited 1 s for is most likely this.
- **The HU keeps the RCN subscription across links**: when ftavnd restarts while the HU stays on, RCN arrives on the new first link right after
  the hello answer (2-100 ms after the link opens) without any request. Leaving in the middle of such an RCN (re-enumeration or process exit) causes
  the wedge above: re-enumerating 0.1 s after the hello answer 2/16, SIGTERM 3/20, SIGKILL 3/12. Leaving right after ACKing an RCN
  (~95 ms before the next one): re-enumeration 0/24, SIGTERM 0/12. ftavnd leaves that way on every re-enumeration and stop (ftavn-daemon.md §3.4).
- No keepalive needed: the APK sends nothing periodically (it only answers the HU's AKR, which was never seen). Receiving and ACKing RCN only, the link stayed up for 12 min.
- **Use full-speed.** At high-speed the HU sometimes resets the USB (`transport endpoint shutdown`), and while driving, dwc2 renegotiated HS/FS hundreds of times
  (dmesg `new device is full-speed/high-speed`, the HU looping AOA -> enumerate -> SUSPEND) while it was stable when parked: an electrical cause
  (cable / connector vibration, ground noise between the Pi supply and the HU). Forced to full-speed (`GADGET_MAX_SPEED=full-speed`, 12 Mbps), a drive had no link drops
  (high-speed under the same conditions: a dozen resets a minute), and RCN 10 Hz + a ~37 fps (~14 KB) status screen gave no NACK. Hitting the cable with the shift lever did not drop it either.

### 1.3 ZLP required ✅
**After a frame whose transfer length is a multiple of the MPS, send a ZLP (a zero-length write).**
Without it the HU does not see the end of the transfer and does not ACK the frame (timeout); it joins it with the next frame and causes NACK(4: sequence) or NACK(2).
Measured at high-speed (MPS 512): fragment frames of 1023/1025/2000/4000/4097/8000 B are fine; 1024/1536/4096/65536 B get no answer without a ZLP, and 1024/1536/4096 all work with one.

---

## 2. Frame layer

### 2.1 Format (all multi-byte integers little-endian) ✅

```
off0  [1] ID       sender's counter (0..255, wraps). Answers (A/N/U) carry the request's ID
off1  [1] kind     'D'=data 'A'=ACK 'N'=NACK 'U'=unsupported
off2  [2] seq      0xFFFF for D/A/U. For NACK: the NACK cause
off4  [4] totalLen whole frame length (checksum included). The HU accepts 12..65535 ✅
off8  [3] cmd      3 ASCII characters (absent in NACK)
off11 [1] dseq     255 when not fragmented. Fragments: 0,1,2,..., last = 255
off12 [4] value    always 0 (both directions). APK name: "car unit information"
off16 [N] payload
end   [4] checksum plain u32 sum of every byte before the checksum
```
A NACK is 12 B (8 B header + 4 B checksum, no cmd/dseq/value).

### 2.2 Answer frames ✅
| kind | layout | notes |
|----|----|----|
| ACK | kind='A', ID=request ID, seq=FFFF, cmd="ACK", dseq=255, value=0, payload=`[1]result [3]0` (24 B) | |
| UNK | kind='U', ID=request ID, seq=FFFF, **cmd="ACK"** (an HU quirk; the APK uses "UNK"), dseq=255, payload=`[1]reason [3]target cmd` | reason 201 (0xC9) = not accepted. Returned for unknown commands **and for out-of-range parameters** |
| NACK | kind='N', ID=request ID, seq=cause | |

NACK causes (the seq field): 1=checksum, 2=size/format, 3=rejected by the app (APK), 4=data sequence. Seen from the HU: **2** (frames of 65536 B or more), **4** (dseq=0 resent in the middle of a fragment sequence).

HU ACK result: normally 0, **1 only for PSN**.
Phone-side ACK results (APK `service/c.java`): **CSN -> the phone app state** (1 = running, ✅), **PNT -> beep kind**, others 0.

### 2.3 hello ✅
Fixed 20 B the phone sends right after connecting: `FF 44 FF FF 14 00 00 00 5A 5A 5A 00 00 00 00 00 63 04 00 00` ("ZZZ").
The HU answers `FF 55 FF FF 18 00 00 00 41 43 4B FF 00 00 00 00 C9 5A 5A 5A 0F 07 00 00` = UNK(201,"ZZZ").
DAService also discards "the first UNK after connecting", so this is by design. No encryption or authentication.

### 2.4 Reliability
- The sender waits 1 s for the ACK and resends up to 4 times (APK). The HU's ACK takes 0.5-10 ms ✅.
- We ACK every D frame from the HU (including the continuous notifications such as RCN). What happens without the ACK is unknown ?.
- **Crossing sends lose the ACK**: a request that arrives while the HU's D frame (RCN) waits for our ACK is processed (a CON stops RCN) but not ACKed
  (CON sent 1 ms before an RCN: 2/2; 3 ms either side: ACKed). The HU keeps working; a resend is enough, but the request is then processed twice.
  Sending right after ACKing an RCN (~100 ms until the next) avoids it: starting / stopping CNR (VNN, VSN, ODN) and CSR 161 times while RCN flowed,
  0.2-80 ms after the RCN ACK, gave an ACK every time (0.5-2.2 ms), no resend, no NACK ✅. ftavnd holds a request while RCN flows until its frame and ACK fit before the next RCN.
- The HU's D-frame IDs keep counting across sessions while the HU stays powered ✅.
- A frame of 65536 B or more: the HU reads only the header, NACKs it (2), then parses the rest as garbage while resyncing -> many bogus NACKs, sometimes a USB reset ✅. **Never send one.**

### 2.5 Fragmented sends (IMG / SND / SLR) ✅ (checked with IMG)
- **Every fragment repeats the message-specific header (28 B for IMG)** and carries a part of the data. dseq=0,1,..., the last fragment dseq=255. The last fragment ends with a checksum of the whole data (u32 sum).
- Each fragment gets a new ID and waits for its own ACK.
- The HU checks the dseq sequence strictly. Restarting from dseq=0 after an interrupted sequence can be NACKed (4). Sending one dseq=255 single frame recovers it (it may be NACKed once).
- A frame is at most 65535 B, so a fragment is <= 65535 (the APK uses 65536 as the limit, which the HU rejects).

---

## 3. Message dictionary

Direction: RX = HU -> phone, TX = phone -> HU. The payload starts at off16 (§2.1).

| cmd | dir | name | payload | real HU |
|---|---|---|---|---|
| CDR | TX | car unit info request | 0 | ✅ -> CDI |
| CDI | RX | car unit info | 52 | ✅ |
| PDI | TX | phone info notice | 144 | ✅ ACK0 |
| PSN | TX | phone app state change | 136 | ✅ ACK1 |
| CSN | RX | AVN app state change | 4 | ✅ |
| ADR | RX | speech data request for volume adjustment | 0 | ✅ (ACK only, no harm) |
| CON | TX | connection check | 0 | ✅ ACK0. **ACKed, but it cancels the CNR subscriptions (RCN at least)** (4/4). RCN also stopped once after a CDR (1/3). In the APK: `isConnected` for client apps |
| IMR | RX | image transfer request | 0 | ✅ |
| IMG | TX | image display request | 28+N(+4) | ✅ |
| CTR | RX | time request | 0 | ✅ |
| CTN | TX | time notice | 16 | ✅ ACK0 |
| GTN | TX | image sending stop notice | 4 | ✅ value 1: the HU shows "通信エラーが発生しました" (communication error) for ~3 s |
| CNR | TX | vehicle CAN info request | 4 | ✅ |
| VNN | RX | VSP/NE notice | 4 | ✅ |
| VSN | RX | CAN vehicle info notice | 4 | ✅ |
| ODN | RX | odometer notice | 12 | ✅ |
| RCN | RX | driving data notice | 144 | ✅ |
| CSR | TX | vehicle info request | 8 | ✅ |
| CSI | RX | vehicle info notice | 52 | ✅ |
| ODR | TX | odometer request | 8 | ✅ |
| PNT | RX | touch coordinate notice | 24 | this HU has no touch (CDI HW = 0, never seen) |
| HW1 | RX | HW command 1 notice | 12 | never seen |
| AKR | RX | ACK request | 0 | never seen (APK) |
| SSN | RX | sound SEL state notice | 8 | never seen |
| LNN | RX | list number selection notice | 4 | never seen |
| SEN | RX | sound playback end notice | 0 | never seen |
| ASR | RX | speech request for volume adjustment | 0 | never seen |
| SND/SCK/PLY/SER/BEP/SSR | TX | sound | §8 | partly tried (§8) |
| SLR | TX | destination request | §8 | always UNK(201) (§8) |
| LMN/LTN/LEN | TX | lists | §8 | ACKed, nothing shown in vehicle mode (§8) |
| ACK/NACK/UNK | both | answers | §2.2 | ✅ |

---

## 4. Session setup ✅

Seen on the real HU:
```
TX hello(ZZZ)                    RX UNK(201,"ZZZ")
TX PDI                           RX ACK(0)
TX PSN(state=0)                  RX ACK(1)
                                 RX ADR            -> TX ACK(0)
                                 RX CSN(status=1)  -> TX ACK(1)   <- the value 1 is required
TX CDR                           RX ACK(0), RX CDI -> TX ACK
  (first time only, the HU asks "スマホモードを開始します。接続方法を選択してください" -> yes -> USB)
                                 RX CDI(comm=1)    -> ACK
                                 RX IMR            -> ACK -> TX IMG ...   <- shown on the screen
                                 RX CTR            -> ACK -> TX CTN
```
- When IMR comes is not settled ?: after the smartphone mode was entered once, a reconnect can bring CSN -> CDI -> IMR at once without the dialog;
  other times (after an HU restart etc.) IMR never comes. In one period IMR never came at all (CDI comm 0) after PSN(0) -> CDR, after choosing USB in the HU settings,
  or right after the HU booted; the PDI / PSN bytes were the same as when it worked. Without IMR, IMG is still ACKed but not shown.
- In a session where CSN got ACK(0), PSN(state=2) makes the HU show "スマホのアプリが起動されていません" (the phone app is not running) (state 0 presumably too; states 1/3 do nothing) ✅.
- The vehicle data requests other than CDI (CNR/CSR/ODR) work without the smartphone mode ✅.
- Sending PDI / PSN / CDR puts the HU into the smartphone mode, where it stops RCN if no image comes; ftavnd's vehicle mode does not send them.

### 4.1 PDI (phone info notice, 144 B) ✅
```
[4]"Adrd" [1]OSmaj [1]OSmin [1]OSrev [1]0
[128]app identifier (Shift-JIS, NUL padded)
[1]appMaj [1]appMin [1]appRev [1]0
[1]MWmaj [1]MWmin [1]MWrev [1]0
```
Any app identifier is accepted (`jp.co.honda.s660` is used; no whitelist).

### 4.2 PSN (phone app state change, 136 B) ✅
`[128]app identifier [1]state [1]appMaj [1]appMin [1]appRev [1]MWmaj [1]MWmin [1]MWrev [1]comm method`
States: 0=start, 2=resume (display requests), 1/3=stop/suspend (DAService does not wait for the ACK on 1/3). 0..5 are all ACKed with 1.

### 4.3 CSN (AVN app state, 4 B) ✅
`[1]AVN app state [3]0`. 1 is seen on connect. The ACK result = the phone app state (1 = running).

### 4.4 CDI (car unit info, 52 B) ✅
```
off0  [20] part number ascii   "39100TDJJ110M1010100"
off20 [20] E-code ascii        "TDJA"
off40 [1][1][1] MW version      5.1.0
off43 [1] comm method           0 (1 in the CDI the HU sends by itself after the smartphone mode starts)
off44 [2] screen height         272
off46 [2] screen width          480
off48 [2] HW present            0
off50 [2] reserved
```
### 4.5 CTN (time notice, 16 B) ✅
`[14]"YYYYMMDDhhmmss" (ASCII, local time = JST) [2]0`. ACK(0). Sent in answer to CTR.

---

## 5. Image display (IMG) ✅

IMG payload (the 28 B header repeated in every fragment):
```
off0  [16] screen ID (Shift-JIS, NUL padded)   empty works
off16 [4]  total image size (before splitting)
off20 [2]  X   off22 [2] Y                      position ... **ignored by the HU (always centered)** ✅
off24 [2]  W   off26 [2] H                      image size
off28 [*]  image data (this fragment's part)
end   [4]  image checksum = u32 sum of the whole image data (last fragment, dseq=255, only)
```
- **Format: baseline JPEG** (Pillow default, 4:2:0; quality 30-95 shown).
- Full screen is 480x272. **Partial updates are centered only**: a WxH image is drawn at the screen center ((480-W)/2, (272-H)/2) whatever X/Y say,
  and the rest is kept ✅ (120x68 sent to (0,0) and (360,204) lands at the same centered spot; 480x16 at y=250 too). No partial update at an arbitrary position.
  Screen IDs ""/"0"/"1"/"MAIN"/"001" are all centered.
- **The resolution is fixed at 480x272** (the CDI value, and the panel's own resolution: §11). 800x480 JPEGs (16 KB / 39 KB, header W/H 800x480 or 480x272)
  **are ACKed but not shown; the previous image stays** (silently dropped) ✅, while 480x272 at 43 KB (one frame) and 81 KB (2 fragments) are shown -> the resolution, not the size, is rejected.
- Fragmented sends work (400 B x3, 600 B x42, 1024 B (with ZLP) x24, ...). One frame at most 65535 B.
- Throughput: a 13-25 KB full-screen JPEG takes ~16 ms to its ACK (~50 fps at the transport). The display rate is much lower (§9.2).
- Total image size: shown up to 81.5 KB (2 fragments). The limit is unknown.
- Outside the smartphone mode (no IMR) images are ACKed but not shown.
- GTN(1) makes the HU show "通信エラーが発生しました" for ~3 s (GTN = image sending *stop* notice; no need to send it).

Touch (PNT): this HU has no touch; tap / long press / drag send nothing ✅. Its buttons send nothing either (only RCN comes).

---

## 6. Vehicle data subscriptions

### 6.1 CNR (vehicle CAN info request, 4 B) ✅
`[1]send mode [2]interval (ms, LE) [1]requested notice`

| send mode | behavior |
|---|---|
| 0 | stop |
| 1 | once |
| 2 | continuous (every interval) |
(the mode value is not checked: 3-7 are ACKed too)

| requested notice | message | shortest period |
|---|---|---|
| 1 | VNN | ~125 ms (also for intervals < 125) |
| 2 | VSN (plus one CSI at start / stop) | ~125 ms |
| 4 | ODN | ~125 ms |
| 5 | **RCN** | **100 ms** (0/10/50 are rounded to 100 ms). Once (mode 1) is UNK |
| 0,3,6-255 | UNK(201) | |

- The interval is in ms (1000 -> 1001 ms measured).
- Each kind is subscribed independently and can run at the same time.
- Quirk: a CNR of another kind sent while RCN runs can make RCN come on two schedules (time_stamp from one counter, two series 646 ms apart).
  Sending all the subscriptions together is safe.
- CON cancels the CNR subscriptions (§3). LTN does too (§8).

### 6.2 CSR (vehicle info request, 8 B) ✅
`[1]send mode [1]interval multiplier [2]interval (LE) [4]info mask (LE)`
- The interval unit is **100 ms** (10 -> 1.0 s, 100 -> 10.0 s; 1 -> ~125 ms is the floor).
- Multiplier 0 -> once only; 1/2/5 give the same period. Mode 0 -> stop.
- The mask (0 / FFFFFFFF / 1) makes no difference; the mask in CSI is always 0.

### 6.3 ODR (odometer request, 8 B) ✅
`[1]send mode [2]interval (LE) [5]0` — modes 1/2 answer one ODN at once. Periodic ODN from mode 2 was not seen within seconds to tens of seconds ?. Use CNR type 4 for a period.

### 6.4 VNN (4 B) ✅
`[2]speed km/h [2]engine speed / 100` (e.g. `00000800` = 0 km/h, 800 rpm). The engine speed has 100 rpm steps; use RCN for precision.

### 6.5 VSN (4 B) ✅
`[1]shift position [1]binary info (signed) [2]0`. **Always 0 on the 6MT** (also in R). CVT not checked.

### 6.6 ODN (12 B) ✅
`[8]ASCII odometer (km, integer, zero padded) [4]0` — `"00099589"` = the meter's 99589 km.

### 6.7 CSI (vehicle info notice, 52 B) ✅
```
off0  [4] info mask            always 0
off4  [1] driving restriction   ✅ 0 when stopped / 1 when moving
off5  [1] caution sound         0
off6  [38] reserved
off44 [1] reverse detected      0 even in R on the 6MT
off45 [1] ILL detected          1 with the position lamps / headlights on
off46 [1] DIMMER                always 0xFF (invalid)
off47 [1] image sending state   normally 1; 0 in R (rear camera shown) -> IMG is not visible meanwhile
off48 [4] reserved
```

---

## 7. RCN = driving data (144 B) ✅

At most every 100 ms. Offsets from the payload start. All bytes 0xFF = invalid / not provided. The APK treats out-of-range values as the minimum.

Decoding:
- **u**: n-byte LE unsigned.
- **s_int**: the first n-1 bytes LE = magnitude, last byte bit7 = sign (1 = negative), bits 0-6 are 0.
- **s_dec**: the first n-1 bytes LE = mantissa, last byte bit7 = sign of the value, bit6 = sign of the exponent (1 = negative), bits 0-5 = decimal exponent. Value = mantissa x 10^±e.
  e.g. boost `BF 0C 41` -> 0x0CBF = 3263, exponent -1 -> 326.3.
- **ascii**: NUL terminated.
Implementations: `ftavn/src/protocol/rcn.*`, `proto/rcn.py`.

| off | sz | field | dec | values seen / unit (✅ = checked) |
|---:|---:|---|---|---|
| 0 | 15 | time_stamp | ascii | ✅ ms since the subscription started (15 digits zero padded, +100 every 100 ms) |
| 15 | 1 | accel_pedal_position | u | ✅ % (blipping 9-20; also readable at IG ON with the engine off: 100 floored) |
| 16 | 1 | shift_stage | u | always 0 on the 6MT |
| 17 | 3 | steering_angle | s_int | ✅ deg, **left negative, right positive**, full lock about ±470 (−469..+467 while driving) |
| 20 | 3 | **boost_pressure** | s_dec | ✅ **intake manifold absolute pressure, mmHg** (resolution ~1.83). Engine off, IG ON: 774.9 ~ atmospheric 770.7. Max seen 904.9 = **gauge +17.9 kPa** (1873 rpm, pedal 36%), min 178.0 = 23.7 kPa abs. Idle ~322 (~43 kPa), blipping ~464, lift-off ~200. **Gauge boost = boost − atmospheric**. WOT while driving 778 -> 784 -> 804 mmHg (above atmospheric 770.7, 2191 -> 3255 rpm), lift-off 621 -> 291 |
| 23 | 2 | engine_speed | u | ✅ rpm (idle ~850, blipping 3256) |
| 25 | 2 | engine_intake_temperature | s_int | ✅ °C (32-33) |
| 27 | 2 | engine_water_temperature | s_int | ✅ °C (79-88) |
| 29 | 4 | brake_pressure | s_dec | ✅ brake fluid pressure in kPa (presumed; resolution 23.96). Released 0-72, normal braking up to ~1150, hard press while stopped ~5550. Also readable at IG ON with the engine off: released 48/72, pressed ~5000 |
| 33-36 | 1x4 | wheel_speed_fr/fl/rr/rl | u | ✅ km/h integer (34-37 while driving). 0 below ~4 km/h |
| 37 | 2 | vertical_gravity | s_dec | ✅ m/s², **longitudinal** (not vertical). The longitudinal acceleration itself, **positive when decelerating** (on a winding road: correlation −0.70 / slope −0.97 against the wheel-speed derivative, median 0.0 when stopped). On slopes the grade adds to it. −2.0..+1.7 in town |
| 39 | 2 | speed | u | ✅ km/h integer (true speed) |
| 41 | 2 | horizontal_gravity | s_dec | ✅ m/s², lateral acceleration (correlation 0.88 / slope 0.92 against v x yaw). **Positive turning right** (same sign as steering and yaw). −2.4..+2.7 seen |
| 43 | 5 | yaw_rate | s_dec | ✅ deg/s (resolution 0.244, −35.6..+25.6 seen). **Positive turning right** (correlation 0.96 with the steering angle). **While moving the bias is about −0.16..−0.26 deg/s and differs per drive** (the stopped average ~−0.03 does not calibrate it); scale 1.02-1.06 (reads 2-5% low in turns; right turns 2-3% more than left) |
| 48 | 4 | engine_shaft_torque | s_dec | ✅ Nm (idle 7-8, coasting −5.8, WOT max 101.4 ~ the S660's rated 104 Nm). Also given at IG ON with the engine off (14.2 released, 23.2 at 100% pedal, 10.4 right after release) -> an ECU estimate, not a measurement |
| 52 | 4 | atmospheric_pressure | s_dec | ✅ **mmHg** (768-771). One 91.4 (the floor) right before the HU lost power |
| 56 | 2 | odometer | s_dec | ✅ **trip distance counter, km (resolution 0.01)**. 1.24 -> 2.01 over 0.79 km, matching the integrated distance. 0.0 when stopped / right after IG. Range 0-2.55, may wrap at 2.55 km ? |
| 58 | 3 | fuel_consumption | s_dec | ✅ **fuel used since IG ON, mL (presumed)**. 0.0 each IG cycle, +0.1/s at idle, 311 -> 407 over ~1.2 km (+ idling) |
| 61 | 3 | outside_temperature | s_dec | ✅ °C (6.8; the meter showed 7 °C) |
| 64 | 2 | b_voltage | s_dec | ✅ V (14.1-14.3 running, 12.1 engine off) |
| 66 | 3 | speed_meter | s_dec | ✅ **speed shown on the meter**, km/h with decimals (39.58 vs speed 37 -> the meter reads ~+6-7%). 0 when stopped. Odometer integral = speed_meter integral x 0.963; against the map, true distance ~ speed_meter / 1.03 (±1.5%); against the GNSS speed, 0.932-0.935 (constant above 5 m/s, 0.84-0.92 below). **It sometimes shows 2-3 km/h while stopped** (for a minute at a light, wheel speeds 0, odometer advancing; the meter itself does it too, a known S660 issue) -> tell stopped by the wheel speeds |
| 69 | 3 | engine_rotational_speed_meter | u | always 0, also while driving (not provided) |
| 72 | 20 | vin | ascii | all 0 (not provided) |
| 92 | 3 | steering_angle_angular_velocity | s_int | ✅ deg/s (±343 steering while stopped) |
| 95 | 3 | moment_fuel_consumption | s_dec | ✅ instantaneous fuel economy km/L (coasting 27.0, WOT 7.4-10.0; stuck at 204.6 in fuel cut / stopped; 0.0 sometimes when stopped) |
| 98 | 2 | travelable_distance | u | ✅ km (473, matches the meter's range) |
| 100 | 4 | trip_a | s_dec | ✅ km (matches the meter) |
| 104 | 4 | trip_b | s_dec | ✅ km (matches the meter) |
| 108 | 3 | average_fuel_consumption_a | s_dec | ✅ km/L (17.5; the meter showed 17.4) |
| 111 | 3 | average_fuel_consumption_b | s_dec | km/L |
| 114 | 1 | hl_switch | u | ✅ 0=off, 1=position lamps, 2=low beam, 6=high beam |
| 115 | 2 | cvt_shift | u | 0 on the 6MT |
| 117 | 2 | binary_information | u | ✅ bit flags. **bit1 = left turn signal, bit2 = right turn signal** (lever position; set continuously, not blinking). **bit5 (0x20) = Select button ON** (6MT; CVT's Sports not checked). No other bit seen: clutch, shift N/1/R, brake, parking brake, hazards, doors, seat belt, getting in / out, A/C change nothing in RCN (reserved included) -> clutch, neutral and reverse are not in RCN |
| 119 | 1 | fuelRemaining | u | ✅ **lit segments of the fuel gauge** (full = 12) |
| 120 | 1 | calcCondition | u | ✅ driving state (presumed): 1=stopped, 2=decelerating/braking, 3=driving/accelerating, 0=right after start |
| 121 | 23 | reserved | raw | all 0 |

Gear (6MT): not available directly. The ratio rpm / (km/h) clusters per gear: 1st ~168, 2nd ~103, 3rd ~69, 4th ~51, 5th ~39, 6th ~31
(from the official ratios 3.571 / 2.227 / 1.529 / 1.150 / 0.869 / 0.686: 6th 30.5-31.2). About 90% of samples above 5 km/h match a gear within ±6%;
the rest is clutch in, neutral or shifting, which the engine torque does not tell apart.

---

## 8. Other messages

Layouts from the APK:

| cmd | payload |
|---|---|
| SER | (empty) |
| BEP | `[1]tone kind [3]0` |
| SCK | `[1]sound data ID [3]0` |
| LEN | `[1]completion state [3]0` |
| PLY | `[1]ID [1]last sound flag [2]0` |
| SSR | `[2]SEL kind [1]SP sound kind 1 [1]SP sound kind 2 [4]0` |
| LMN | `[2]list item count [2]list format [36]title [4]0` |
| LTN | `[1]serial [50]restriction bit flags (400 bits, LSB = index 0) [1]0 [36xN]texts (Shift-JIS)` (sent in chunks of 400) |
| SLR* | `[4]data size [*]destination data [4]checksum (last only)` (fragmented, 4 B specific header) |
| SND* | `[1]ID [3]0 [4]data size [*]sound data [4]checksum (last only)` (fragmented, 8 B specific header) |
| SSN(RX) | `[2]SEL kind [1]extra [5]0` |
| LNN(RX) | `[2]list number [2]0` |
| HW1(RX) | `[1]kind0 [1]kind1 [2]0 [8]parameters` |
| PNT(RX) | `[16]screen ID [1]press kind [3]0 [2]X [2]Y` |

Seen on the real HU (vehicle mode, RCN subscribed):
- BEP tones 0-3 all sound.
- SND (ID, data) -> PLY(ID, last=1): **MP3 (22.05 kHz mono 64 kbps) plays, WAV (16 kHz 16-bit PCM) does not** (both ACKed).
  SCK(ID) is ACKed with 1 (data present? an unknown ID not tried). SER stops playback in the middle. SSR(sel=1) is ACKed with no visible change. SEN (playback end) never came.
- SLR is always UNK(201), whatever the data (empty, 10 B ASCII, 64 B zeros): this HU seems not to take destinations.
- SER, LEN(0), LMN (2 items, title "テスト"), LTN (serial 0, 2 items, no restriction) are ACKed (0). LMN/LTN show nothing in vehicle mode.
  **After LTN the HU stops RCN** (the subscription is cancelled, as with CON; LMN alone does not); subscribing again brings it back.
- Nothing comes from the HU when its buttons are pressed (no SSN, HW1, LNN, PNT). LNN, AKR and the like never came.

---

## 9. Display and link observations

### 9.1 USB physical layer
See §1.2 "Use full-speed": at high-speed, vibration while driving breaks the link; full-speed is stable.

### 9.2 HU display rate for IMG ✅ (measured with a USB camera, `proto/camtest.py`)
The HU ACKs every IMG but drops images that arrive while it is drawing. **Drawing one image takes ~62 ms + 0.72 ms per thousand pixels** (centered partial images too):

| area (centered) | pixels | max display rate | per image |
|---|---|---|---|
| 192x40 | 7.7k | ~14.5/s | ~70 ms |
| 480x40 | 19k | ~13/s | ~75 ms |
| 480x120 | 58k | ~10/s | ~100 ms |
| 480x272 (full) | 131k | ~6.8/s | ~155 ms |

- **Flooding hurts**: ~95 full screens/s shows ~2/s; 96x40 at 350/s shows ~2/s. Receiving itself slows drawing.
  At 1-1.7x the limit the shown rate stays near the limit (192x40: 15/s -> 14.7, 25/s -> 14.4).
- Keep the send rate near the limit (full screen ~7 fps, small areas ~15 fps). An image sent only once (a background) must be followed by **>= 200 ms of quiet**, or it is dropped ✅.
- The LCD shows ghosts of old pixels for a few frames; drawing is progressive (a vertical seam can show mid-draw).
- Camera note: the Logitech 046d:0991 treats `exposure_time_absolute` as a 1/N s shutter, **fps = value / 10 (max 30)**; 300 gives 30 fps with a short shutter.

---

## 10. Prototype tools (`proto/`)
The C++ daemon `ftavn/` (ftavnd / ftavnctl / hu-sim) replaces session.py and drive_logger.sh; its design, use and socket are in `ftavn-daemon.md`. The Python prototypes:
- `ftavn.py` — frame encode / decode
- `rcn.py` — RCN decoder
- `session.py` — a live session (AOA -> hello -> auto ACK -> JSONL log; commands over the Unix socket `/run/ftavn.sock`)
  - `doas ./session.py --log X.jsonl --ackval CSN=1 --imr grid.jpg` (an image on IMR and CTN (JST) on CTR automatically)
  - `echo 'CNR 02 6400 05' | socat - UNIX:/run/ftavn.sock` sends cmd + hex payload and returns the answer as JSON
  - `IMGF <jpeg> x y w h maxframe [screenid]` fragmented IMG, `ACKVAL CMD v`, `ZLP 0|1`, `RAW <hex>`
  - known problem: it hangs on a blocked write when the HU resets / re-enumerates -> restart it
  - `--status` sends a logging health screen (`status_screen.py`) as IMG (`--status-fps`, default 7 = about the full-screen limit): green "LOGGING OK" + clock +
    a heartbeat every second, RCN Hz / received / uptime / reconnects / rpm / speed / boost (kPa gauge) / log size. Orange below 8 Hz RCN, red at 0.
    A frozen screen or the HU's own screen means a wiring / link problem.
- `drive_logger.sh OUTDIR` — runs session.py with `--status` and restarts / resubscribes it when nothing is received for 3-6 s

---

## 11. HDMI input ✅
The app drives the HU over HDMI instead of USB IMG (which is limited to ~14 fps, 480x272, JPEG artifacts).
- Sink EDID: manufacturer FTL, product name **"Car Audio"** (FUJITSU TEN LIMITED), 14x7 cm. Max pixel clock 30 MHz ->
  **SD only**: 720x480@59.94/60 (preferred; VIC2 4:3 / VIC3 16:9), 720x576@50 (VIC17/18), 640x480@59.94/60.
- Audio: the EDID offers LPCM 2ch 32/44.1/48 kHz, but **only 48 kHz plays**; 44.1 kHz is silent (the Pi's registers, infoframes and stream are fine). 32 kHz not checked.
- The HU's screen setting decides the shape (the AVI aspect flag is **ignored in both settings**). No overscan (a 1 px frame and all four corners are visible):
  - **normal (4:3)**: the input is pillarboxed in a 4:3 area (panel center, black bars left and right).
  - **wide ON**: the input is **stretched to a 16:9 area** (1.333-1.346 x the 4:3 width = 16:9 / 4:3, every mode).
- The AVI InfoFrame aspect flag is ignored: a 16:9 mode (the kernel sends VIC3, PB2=0x28) still shows as 4:3.
- 640x480 / 720x480 / 720x576 are all scaled to the same area. Pixel aspect on screen (width / height):

  | input | 4:3 setting | wide setting |
  |---|---|---|
  | 640x480 | 1.000 (square) | 1.333 |
  | 720x480 | 0.889 | **1.185** |
  | 720x576 | 1.067 | 1.422 |

  The wide setting has no square-pixel mode -> **use 720x480@60, draw at 854x480 (16:9 square pixels) and shrink horizontally by 0.843**
  for the most horizontal resolution with the right shape. With the 4:3 setting, 640x480@60 has square pixels.
- **The panel is 480x272** (WQVGA, ~16:9) ✅: photographed close-up and focused (webcam 1600x1200 YUYV), the pixel pitch measured by FFT inside a white 50 px grid
  (median of 12 cells 482x274). With the wide setting a 720x480 input is shrunk onto the whole 480x272 panel (1.5:1 horizontally, 30:17 vertically).
  The CDI's 480x272 is the panel itself, and USB IMG was 1:1 -> HDMI brings no resolution; it brings 60 Hz and no JPEG artifacts.
- **Sharpness** ✅ (measured independent of the camera's resolution: the mean brightness of a stripe patch against reference greys 128/186 on the same row;
  stripes kept as they are average optically to g186, electrically smoothed ones to g128):
  stripes of 2 px and more are mostly kept in both directions (0.67-0.89, horizontal a little weaker); **1 px detail is largely lost in both directions**
  (1 px vertical stripes 0.21, horizontal 0.37, 1 px checkerboard 0.05) -> blur from the non-integer 720x480 -> panel scaling, not a direction-dependent band limit.
  Pitfall when photographing the panel: the webcam's MJPEG compression erases detail in dark areas (stripes in the darker top of the screen looked like a very low
  horizontal bandwidth / cross color), and false colors may come from the webcam's Bayer filter.
  Rule: avoid 1 px lines and thin text; draw strokes >= 2 px. A mode mapping 1:1 onto the panel would be sharpest (4:3 setting + 640x480 is a candidate, unchecked).
- Note: while sway or another client is DRM master, writes to /dev/fb0 are not shown. sway cannot pick modes with an aspect flag (only shows them over IPC).
  `proto/kmsshow.c` shows raw RGB in any mode with an aspect flag (sets DRM_CLIENT_CAP_ASPECT_RATIO).
