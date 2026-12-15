# FTAvn daemon (ftavnd)

A C++ daemon that replaces `proto/session.py` + `proto/drive_logger.sh`. It owns only the FTAvn session with the HU (AOA, frames, ACK, resend,
fragmentation, subscriptions, recovery) and talks to its users (the app, the CLI, investigation scripts) over a Unix domain socket.
Nothing user-specific (HUD display, gear estimation, unit conversion) goes in. The protocol itself is in `protocol-spec.md`; this is the daemon's design and use.

---

## 1. Scope
| item | design |
|---|---|
| location and names | `ftavn/` at the repository root (a meson project of its own). Daemon `ftavnd`, CLI `ftavnctl`, HU stand-in `hu-sim` |
| sharing with the app | the app's meson.build compiles `../ftavn/src/protocol/rcn.cpp` and `../ftavn/src/client/client.cpp` directly and includes them relatively |
| socket format | one JSON object per line (`/run/ftavn.sock`, SOCK_STREAM). Binary as hex (as in the logs) |
| vehicle data subscriptions | the command-line subscriptions (always on; recorded even without clients) + the clients' requests. Per kind, the shortest interval goes to the HU |
| mode | `--mode vehicle\|phone` (default vehicle = for HDMI) and `{"op":"mode"}` at run time |
| privileges and start | runs as root. In car mode `os/etc/late` starts it and restarts it 1 s after it exits. In normal mode (development) it is run by hand (no systemd unit). Socket 0666 |

## 2. Sources
```
ftavn/
  meson.build, submodules.txt (cutil, cutil-macros), .clang-format -> ../sidecar/.clang-format
  src/protocol/   parts shared with the app (no logging, no dependencies)
    bytes.hpp       LE read / write, hex, u32 sum
    frame.*         frame encode / decode (stream assembly, checksum), hello, ACK
    messages.*      types of every message of spec §3 and §8 (payload read / write + JSON), fragmentation and assembly, command name table
    rcn.*           every RCN field (the names of rcn.py), JSON, encode (for the HU stand-in)
    sjis.*          Shift-JIS <-> UTF-8 (iconv)
    protocol-test.cpp  unit tests (frames from real logs, the spec's examples)
  src/client/     socket client (non-blocking; the app and ftavnctl)
  src/daemon/     ftavnd: gadget (configfs), ffs (FunctionFS: ep0 and AIO bulk), link (AOA, re-enumeration, bulk),
                  session (requests, auto ACK, default answers, subscriptions, watchdog), server (socket), recorder (JSONL), main
  src/ctl/        ftavnctl
  tools/hu-sim.cpp  HU stand-in (libusb, for loopback tests)
```
Build: `cd ftavn && ~/build/submod/submod clone && PKG_CONFIG_PATH=/usr/local/lib/pkgconfig meson setup build && ninja -C build`
(coop is in /usr/local; `meson test -C build` runs the unit tests). Single thread, one coop loop.

## 3. Behavior

### 3.1 USB
- Start: `modprobe libcomposite usb_f_fs`, the configfs gadget `aoa` (as aoa_gadget.py), FunctionFS on `/dev/ffs-aoa`,
  bind to the UDC as `18D1:4EE1`. `max_speed` from `--speed` (default full-speed; spec §1.2)
- ep0: AOA 51 (answers 2) / 52 (strings) / 53 (START -> unbind 50 ms later -> `18D1:2D00` -> bind 200 ms later). Anything else stalls
- ENABLE (as an accessory) opens bulk. **Bulk uses kernel AIO (io_submit + eventfd)**: a write that never completes (the HU not reading)
  is cancelled after 2 s, so session.py's blocked-write hang (spec §1.2) cannot happen
- ZLP: a zero-length write after a frame whose length is a multiple of the MPS. The MPS comes from `/sys/class/udc/<udc>/current_speed` (full-speed 64, high-speed 512)
- Every send goes through one queue (nothing between a frame and its ZLP). 65536 B and more is never sent (rejected and logged)

### 3.2 Session
- States: `down` (bound as a phone, waiting for AOA) -> `accessory` (re-enumerated, waiting for ENABLE) -> `hello` (hello sent) -> `up`
- hello is sent once and its answer (0.5-3.2 ms on the car) awaited for 300 ms. Without it the link is taken as dead (the start window, spec §1.2) and re-enumerated at once.
  When two links in a row ignore hello, the HU is taken as wedged and 64 hellos are sent back to back (the wedge survives re-enumeration; the burst makes the HU
  reset its bus by itself and start over from AOA, and the next link answers: spec §1.2). If the link is not cut within 10 s of the burst, re-enumerate.
  A link after a burst that again ignores hello goes back to re-enumerating first (no second burst in a row)
- When a link ends, the send queue is dropped (leftover hellos on the next link would reset even a healthy HU)
- Every D frame from the HU is ACKed. The value per command (default `CSN=1`; `--ack` / `{"op":"ack"}` change it)
- Default answers: CTR -> CTN (time in `--tz`, default Asia/Tokyo). CTR only comes in the app (smartphone) mode. If the system clock is before 2026
  (the Zero 2W has no RTC and starts at 1970), CTR is NACKed (3, rejected) and no CTN is sent. IMR -> in phone mode, if no client claimed the screen, the `--image` JPEG
- Requests: IDs cycle 0-255. Wait 1 s for ACK/NACK/UNK, then resend the same frame (default 3 times = 4 in all, as the APK).
  NACK and UNK are not resent. PSN states 1/3 are not awaited (as DAService)
- Fragmented (IMG/SND/SLR): an ID per fragment, each waits for its ACK. Anything but an ACK stops the rest. Two fragmented sends never interleave (the HU checks the dseq order strictly).
  More than 256 fragments (dseq runs out) is not sent
- Phone mode: PDI -> PSN(0) -> CDR right after the hello answer; PSN(2) if no IMR within 3 s (as hu_start.sh / drive_logger.sh).
  Vehicle mode never sends PDI / PSN / CDR (they put the HU in the smartphone mode, where it stops RCN when no image comes)

### 3.3 Subscriptions
- Kinds: `RCN` `VNN` `VSN` `ODN` (CNR type 5/1/2/4, interval in ms) and `CSI` (CSR, interval rounded to 100 ms)
- The union of `--subscribe TYPE[:MS]` and every client's `subscribe`, the shortest interval per kind. Sent to the HU only when it changes.
  A kind nobody needs any more after the last client leaves is stopped (mode 0)
- Right after link up (the hello answer) everything is sent again together (RCN -> VNN -> VSN -> ODN -> CSI; see the double-schedule quirk of spec §6.1)

### 3.4 Watchdog (the job of drive_logger.sh)
| situation | action |
|---|---|
| no hello answer within 300 ms | re-enumerate (the hello burst after two in a row, §3.2) |
| no ACK for the link's first request within 300 ms (the car ACKs in 0.5-2.2 ms) | a dead link: re-enumerate at once (without waiting for the write timeout) |
| within 10 s of link up, after the ACK of the RCN subscription, nothing received for twice the RCN interval + 100 ms (300 ms at 100 ms; the car's interval is at most 116 ms) | wait 300 ms for a CON (no resend). No answer: a dead link, re-enumerate at once; an answer: subscribe again (RCN stopped by a client's CON) |
| re-enumeration (any reason, `reset` too) | if the HU streams RCN, leave right after an RCN arrives and its ACK is written (not waiting if no RCN came within 150 ms; leaving mid-RCN wedges the HU: spec §1.2). If the link is younger than 2 s, delay the bind so the next link opens no earlier than 2 s after this one (bind to the next ENABLE takes ~1 s, so the detach is 200 ms at least and ~700 ms at most), so the link after a dead one in the HU's start window does not fall into the window again |
| RCN subscribed but none for 3 s | send CON. If answered, subscribe again (at most once per 5 s); if not, as below |
| nothing received for 5 s | send CON (a liveness check, not a keepalive; CON is ✅ ACK0) |
| a watchdog CON is answered and there are subscriptions | subscribe again (CON cancels the HU's subscriptions: spec §3) |
| 4 CONs unanswered / a write not done in 2 s / bulk reads failing for 5 s | the HU is gone (power off): back to down and re-enumerate. When the HU boots it starts from AOA |
| not configured 10 s after re-enumeration | start from down again |
| DISABLE (a host reset etc.) | close bulk. On ENABLE, open bulk again and start from hello |
- Stopping: on SIGTERM / SIGINT with the link up, it waits as above until right after an RCN ACK (at most ~150 ms); in hello / up it warns, then exits.
  SIGKILL cannot wait. On exit ep0 closes and the function goes away (a disconnect for the HU).
  In the car the Pi is powered from ACC too and ftavnd goes down with the HU, so stopping is not an issue there; during development, SIGTERM with the HU on is fine
  (the HU starts over from AOA when ftavnd comes back; a wedge from leaving mid-send is cleared by the hello burst: spec §1.2).

### 3.5 Recording (JSONL)
The format of proto/session.py (`app --vehicle-log` and `proto/hud/rcn_feed.py` read it as is):
```
{"dir": "RX", "hex": "<frame>", "id": 185, "kind": "D", "seq": 65535, "len": 164, "cmd": "RCN", "dseq": 255, "value": 0, "payload": "<hex>", "t": 12.3456}
{"dir": "TX", "note": "req CNR", "hex": "<frame>", "t": 1.0012}     note: hello / req CMD / auto-ACK CMD / raw
{"dir": "TX", "note": "req IMG", "len": 30123, "hex": "<first 44 B>", "t": ..}   image bodies are not recorded
{"dir": "RX", "err": "checksum mismatch", "hex": "<dropped bytes>", "t": ..}
{"event": "link up: hello answered", "t": ..}                       daemon events (link, gadget, bulk errors, ...)
```
- A TX `t` is when the write completed. The HU's answer (ACK, the UNK to hello) can be recorded 0.1-0.3 ms before it
- `--log-dir DIR`: one `drive-HHMMSS-N.jsonl` per bulk open (per HU connection; local time, N counts from the daemon's start). `t` is seconds since the file was opened
- `--log FILE`: append to one file
- Both write `{"event": "open: monotonic <s> boot_id <id>", "t": 0}` on open (CLOCK_MONOTONIC at `t` = 0 and the boot ID).
  The app's `--gnss-log` uses the same clock, so RCN and GNSS of one boot can be lined up (car mode's clock starts at 1970)
- `syncfs` on stopping: when the RCN speed drops to 0 after reaching 10 km/h or more, the recording's filesystem is flushed (in another thread;
  skipped if the previous flush is still running; logged at INFO as `stopped: synced in N ms`). A power cut leaves NUL at the end of files and loses
  the last 20-30 s of writes (ext4 delayed allocation), so only what came after the last stop is lost. The `gnss.log`, `dmesg.log` and `ftavnd.log` on the same `/data` are flushed too.

## 4. Socket
`/run/ftavn.sock`, 0666. One JSON object per line (UTF-8, `\n` separated), lines up to 16 MB. Right after connecting,
`{"ev":"hello","version":1,"link":"up","mode":"vehicle"}` arrives.

### 4.1 Requests (client -> ftavnd)
A `tag` (any JSON value) is echoed in the answer's `re`. Requests run concurrently (a slow one does not hold up the others).

| op | example | answer |
|---|---|---|
| `watch` | `{"op":"watch","cmds":["RCN","CSI"],"decode":true,"tx":false}` / `"cmds":"*"` | ok. Then `rx` (and `tx` with `tx`) of the chosen commands |
| `send` (typed) | `{"op":"send","tag":7,"cmd":"CNR","fields":{"mode":2,"interval":100,"type":5}}` | ACK / NACK / UNK / timeout / error |
| `send` (raw) | `{"op":"send","cmd":"XYZ","payload":"0102"}` (unknown commands too). `"dseq":N` for that single frame | as above |
| `image` | `{"op":"image","file":"/tmp/a.jpg"}` / `"jpeg":"<hex>"`, `x y w h screen_id max_frame` | as above (`fragments` = ACKed fragments) |
| `raw` | `{"op":"raw","frame":"<hex>"}` (written as is; no answer awaited) | sent |
| `subscribe` / `unsubscribe` | `{"op":"subscribe","type":"RCN","interval":100}` | ok |
| `mode` | `{"op":"mode","mode":"phone"}` | ok (vehicle -> phone with the link up sends PDI/PSN/CDR) |
| `claim` | `{"op":"claim","image":true}` (no default image on IMR; released on disconnect) | ok |
| `ack` | `{"op":"ack","cmd":"PNT","value":2}` (the auto-ACK value) | ok |
| `status` | | `status`: link, mode, speed, rcn_hz, received / sent counts, subscriptions, clients, logs, AOA strings |
| `messages` | | every command's direction, length, name, default fields |
| `reset` | re-enumerate and go back to down. Overlapping an HU send wedges it, cleared by the hello burst (spec §1.2). For investigation | ok |

- Fields left out of `fields` take defaults (CNR: RCN at 100 ms; PDI / PSN: the values of drive_logger.sh). `ftavnctl messages` lists each message's fields
- For fragmented commands (IMG/SND/SLR), pass `fields` or `payload` (the logical payload: header + data + checksum) and the daemon splits it

### 4.2 Answers and notices (ftavnd -> client)
```
{"re":7,"result":"ACK","value":0,"ms":4.1}                     value: the ACK result (1 for PSN)
{"re":7,"result":"NACK","cause":4,"ms":3.0}                    cause: 1 checksum 2 size 3 rejected 4 sequence
{"re":7,"result":"UNK","reason":201,"cmd":"XYZ","ms":2.2}
{"re":7,"result":"timeout","attempts":4,"ms":4003.0}
{"re":7,"result":"error","message":"link down"}
{"ev":"rx","cmd":"RCN","kind":"D","id":12,"dseq":255,"value":0,"t":123.4,"payload":"<hex>","fields":{"engine_speed":2110,...}}
{"ev":"rx","cmd":"NACK","kind":"N","id":3,"cause":2,"payload":"","t":..}
{"ev":"tx",...}                                                with watch "tx":true (not images)
{"ev":"link","state":"up","mode":"vehicle"}                     when the link or mode changes (to everyone)
{"ev":"dropped","count":12}                                     read too slowly; rx dropped (queue over 4 MB)
```
- `t` is seconds since the daemon started. `fields` with `decode` (default true), for known commands only. RCN fields have the names of rcn.py;
  a field of all 0xFF is null
- A slow client loses rx (never answers or link events). The daemon and other clients do not stall

### 4.3 By hand
```sh
echo '{"op":"status"}' | socat -t1 - UNIX:/run/ftavn.sock
socat - UNIX:/run/ftavn.sock          # type one per line: {"op":"watch","cmds":["RCN"]}  {"op":"subscribe","type":"RCN"}
```

## 5. ftavnctl
```
ftavnctl [--sock PATH] status | messages
ftavnctl send CNR mode=2 interval=100 type=1          # KEY=VALUE (VALUE is JSON or a string)
ftavnctl send PSN state=2
ftavnctl send XYZ --hex 0102                          # raw payload
ftavnctl image a.jpg [--max-frame 1024]
ftavnctl raw <frame hex>
ftavnctl watch [CMD ... | *] [--tx] [--no-decode]     # prints JSON until Ctrl-C
ftavnctl subscribe RCN 100                            # subscribed and printed while it runs
ftavnctl mode phone
ftavnctl json '{"op":"send","cmd":"LTN","fields":{"texts":["一","二"],"restricted":[1]}}'
ftavnctl decode var/captures/s7.jsonl [RCN ...]       # offline: a log's RX frames, typed, one per line
```

## 6. App
- `--vehicle-socket [PATH]` (default `/run/ftavn.sock`): RCN from the socket (`sidecar/src/vehicle/ftavn-feed.*`).
  Subscribes RCN at 100 ms and decodes the payload itself (`decode:false`). Non-blocking reads every frame. Reconnects every second when the daemon is absent or restarted
- `--vehicle-log FILE` replays a recording

## 7. Tests
- Unit: `meson test -C ftavn/build` (`protocol-test`): the spec's hello and UNK; byte-exact frames session.py sent to the car (PDI, PSN, CNR, CSR, CTN, ACK);
  decoding frames from the car (CDI, CSI, VNN, ODN, CSN, IMR, NACK); RCN; fragmentation and assembly (65535 / 1024 B, checksum,
  sequence errors, the 256-fragment limit); Shift-JIS (LMN, LTN, PDI); a round trip of every message's defaults
- RCN cross-check: `ftavnctl decode <recording> RCN` against rcn.py
- Loopback (dummy_hcd):
  ```sh
  make -C /usr/lib/modules/$(uname -r)/build M=$PWD/proto/dummy_hcd modules && doas insmod proto/dummy_hcd/dummy_hcd.ko
  doas ftavn/build/ftavnd --udc dummy_udc.0 --sock /tmp/f.sock --log-dir /tmp/logs [--mode phone --image a.jpg]
  doas ftavn/build/hu-sim --rcn-log <recording.jsonl> [--rcn-from 2950] [--duration 30]
       [--off-at 15 --off-for 8] [--drop-rcn-at 7] [--start-window 1.5] [--quiet]
  sidecar/build/sidecar --vehicle-socket /tmp/f.sock          # through to the app
  ```
  hu-sim: AOA -> UNK(201,"ZZZ") to hello -> ACK to requests (1 for PSN) -> on CNR/CSR/ODR streams RCN (from the recording), VNN, VSN, ODN, CSI.
  After PSN(0) ADR and CSN; after CDR CDI, IMR, CTR (smartphone mode). Assembles and checks IMG. Counts whether the daemon ACKed CSN with 1.
  `--off-at` cuts the power (silence), `--off-for` seconds later it starts over from AOA. `--drop-rcn-at` forgets the RCN subscription (an HU quirk).
  It ACKs CON but drops the CNR subscriptions (RCN, VNN, VSN, ODN) (spec §3). `--start-window SEC`: a link opened within SEC s of the start (hu-sim's start or after a power cut)
  is dead (spec §1.2): it answers hello, reads the first request, never ACKs it and reads no more; a link after the window is healthy.
  A request that arrives while an RCN waits for its ACK, or within 3 ms before the next RCN, is processed but not ACKed (spec §2.4; `crossed RCN` in the summary).
  hu-sim cannot reproduce a wedged HU (the hello burst), a dead link that ignores hello, the HU resetting its own bus (ENABLE without AOA START),
  or an RCN subscription kept across links; those paths are checked on the car only.

## 8. Running by hand
On the car (with the user there; nothing else such as session.py / drive_logger.sh running; start with the HU off):
```sh
doas env FTAVN_LOGLEVEL=info ftavn/build/ftavnd --speed full-speed --subscribe RCN:100 --log-dir /data/log/drives
# IG ON -> AOA -> link up -> RCN 10 Hz (rcn_hz in ftavn/build/ftavnctl status)
sidecar/build/sidecar --display kms --vehicle-socket
# stop after IG OFF
```
Over the relay SD (ftavnd on a Zero 2W in the car, the app in the room): `os-image.md` "ftavnd relay SD".

### Pi 5 normal mode
- dwc2 (USB-C) is a peripheral in normal mode too (`[pi5]` in `os/boot/config.txt`). `/sys/class/udc` has `1000480000.usb` from boot, so ftavnd runs as is
- While sway holds the HDMI the app cannot take KMS (DRM master); run inside sway it becomes a Wayland window
