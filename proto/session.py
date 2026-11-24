#!/usr/bin/env python3
"""Interactive FTAvn session against the real HU (phone role, AOA gadget).

Enumerates via aoa_gadget, sends ZZZ hello, ACKs every HU data frame the way
DAService does, logs every frame (raw hex + decode) as JSONL, and accepts
commands on a unix socket:

    echo 'CDR'                 | socat - UNIX:/run/ftavn.sock
    echo 'CNR 02 6400 01'      | socat - UNIX:/run/ftavn.sock   # cmd + hex payload
    echo 'RAW <hex frame>'     | ...

Each command is sent like DAService.sendMessage: kind 'D', seq=0xFFFF,
value=0, dseq=255, ID auto-increment; waits 1 s for ACK/NACK/UNK with same ID.

Run as root:  ./session.py --log FILE [--sock /run/ftavn.sock]
"""
import argparse, json, os, socket, struct, threading, time
import collections
import aoa_gadget, ftavn, rcn


class Session:
    def __init__(self, log):
        self.log = open(log, "a", buffering=1)
        self.tx = None
        self.lock = threading.Lock()
        self.next_id = 0
        self.waiters = {}  # id -> [event, frame]
        self.t0 = time.time()
        self.zlp = True
        self.mps = 64 if os.environ.get("GADGET_MAX_SPEED") == "full-speed" else 512  # bulk max packet size
        self.imr_file = None
        self.status = False  # JPEG sent automatically on IMR
        self.id_lock = threading.Lock()
        self.rcn_times = collections.deque(maxlen=64)
        self.rx_total = 0
        self.last = {}  # latest decoded RCN
        self.ack_values = {}  # cmd -> value byte for auto-ACK (CSN: phone app status, PNT: beep type)

    def L(self, d):
        d["t"] = round(time.time() - self.t0, 4)
        self.log.write(json.dumps(d, ensure_ascii=False) + "\n")

    def write(self, frame, note):
        with self.lock:
            os.write(self.tx, frame)
            if self.zlp and len(frame) % self.mps == 0:  # HU needs a short packet to end a transfer
                os.write(self.tx, b"")
        if note == "req IMG":  # don't log image bodies (status screen runs at ~30 fps)
            self.L(dict(dir="TX", note=note, len=len(frame), hex=frame[:44].hex()))
        else:
            self.L(dict(dir="TX", note=note, hex=frame.hex()))

    def reader(self, rx):
        buf = b""
        while True:
            buf += os.read(rx, 65536)
            while True:
                try:
                    fr, buf = ftavn.decode(buf)
                except ValueError as e:
                    self.L(dict(dir="RX", err=str(e), hex=buf.hex()))
                    buf = b""
                    break
                if fr is None:
                    break
                self.on_frame(fr)

    def on_frame(self, fr):
        raw = fr.pop("raw")
        rec = dict(dir="RX", hex=raw.hex(), **{k: (v.decode("latin1") if isinstance(v, bytes) else v) for k, v in fr.items() if k != "payload"})
        rec["payload"] = fr["payload"].hex()
        self.L(rec)
        self.rx_total += 1
        if fr.get("cmd") == b"RCN":
            self.rcn_times.append(time.time())
            try:
                self.last = rcn.decode(fr["payload"])
            except Exception:
                pass
        if fr["kind"] in (b"A", b"N", b"U"):
            w = self.waiters.get(fr["id"])
            if w:
                w[1] = rec
                w[0].set()
        elif fr["kind"] == b"D":
            val = self.ack_values.get(fr["cmd"], 0)
            ack = ftavn.encode(b"ACK", bytes([val, 0, 0, 0]), ident=fr["id"], kind=b"A", seq=0xFFFF, dseq=255)
            self.write(ack, f"auto-ACK {fr['cmd'].decode('latin1')}")
            if fr["cmd"] == b"CTR":
                threading.Thread(target=self.request, args=(b"CTN", __import__("datetime").datetime.now(__import__("zoneinfo").ZoneInfo("Asia/Tokyo")).strftime("%Y%m%d%H%M%S").encode() + b"\0\0"), daemon=True).start()
            if fr["cmd"] == b"IMR" and self.imr_file and not self.status:
                import struct as st
                jpg = open(self.imr_file, "rb").read()
                hdr = b"".ljust(16, b"\0") + st.pack("<IHHHH", len(jpg), 0, 0, 480, 272)
                threading.Thread(target=self.send_frags, args=(b"IMG", hdr, jpg, st.pack("<I", sum(jpg) & 0xFFFFFFFF), 65536), daemon=True).start()

    def send_frags(self, cmd, header, data, tail, maxframe):
        """Fragment like i/t.java: every fragment repeats `header`, dseq 0,1,..,255(last); last gets `tail`."""
        room = maxframe - 20 - len(header)
        chunks = [data[i:i + room] for i in range(0, len(data), room)] or [b""]
        if len(chunks[-1]) + len(tail) > room:
            chunks.append(b"")
        res = []
        for n, ch in enumerate(chunks):
            last = n == len(chunks) - 1
            r = self.request(cmd, header + ch + (tail if last else b""), dseq=255 if last else n)
            res.append(r and r["kind"])
            if not r or r["kind"] != "A":
                break
        return res

    def request(self, cmd, payload, dseq=255):
        with self.id_lock:
            self.next_id = (self.next_id + 1) & 0xFF
            ident = self.next_id
        ev = threading.Event()
        self.waiters[ident] = [ev, None]
        frame = ftavn.encode(cmd, payload, ident=ident, seq=0xFFFF, dseq=dseq)
        self.write(frame, f"req {cmd.decode()}")
        ev.wait(1.0)
        resp = self.waiters.pop(ident)[1]
        return resp


def status_loop(sess, resets, logpath, max_fps):
    """Send the logging-health screen to the HU as fast as it ACKs (optionally capped)."""
    import struct as st, status_screen
    tick, fps, last = 0, 0.0, time.time()
    period = 1.0 / max_fps if max_fps > 0 else 0
    while True:
        if sess.tx is None:
            time.sleep(0.2)
            continue
        t_start = time.time()
        now = t_start
        hz = sum(1 for t in sess.rcn_times if now - t <= 2.0) / 2.0
        v = sess.last
        num = lambda k: v.get(k) if isinstance(v.get(k), (int, float)) else 0
        boost = (num("boost_pressure") - num("atmospheric_pressure")) * 0.133322 if num("atmospheric_pressure") else 0
        try:
            mb = os.path.getsize(logpath) / 1e6
        except OSError:
            mb = 0
        jpg = status_screen.render(dict(rcn_hz=hz, rx_total=sess.rx_total, uptime=now - sess.t0, reconnects=resets,
                                        tick=tick, fps=fps, rpm=num("engine_speed"), kmh=num("speed"),
                                        boost_kpa=boost, log_mb=mb))
        tick += 1
        hdr = b"".ljust(16, b"\0") + st.pack("<IHHHH", len(jpg), 0, 0, 480, 272)
        try:
            res = sess.send_frags(b"IMG", hdr, jpg, st.pack("<I", sum(jpg) & 0xFFFFFFFF), 65535)
        except OSError:
            res = None
        if not res or res[-1] != "A":
            time.sleep(0.5)  # link trouble: back off instead of spinning
        t_end = time.time()
        fps = 0.8 * fps + 0.2 * (1.0 / max(t_end - last, 1e-3))
        last = t_end
        if period:
            time.sleep(max(0.0, period - (t_end - t_start)))


def serve(sess, path):
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    s = socket.socket(socket.AF_UNIX)
    s.bind(path)
    os.chmod(path, 0o666)
    s.listen()
    while True:
        c, _ = s.accept()
        with c:
            line = c.makefile().readline().strip()
            if not line:
                continue
            parts = line.split()
            try:
                if parts[0] == "ACKVAL":   # ACKVAL CSN 1
                    sess.ack_values[parts[1].encode()] = int(parts[2], 0)
                    out = "ok"
                elif parts[0] == "IMGF":   # IMGF <jpegfile> x y w h maxframe [screenid]
                    import struct as st
                    jpg = open(parts[1], "rb").read()
                    x, y, w_, h, mf = map(int, parts[2:7])
                    sid = (parts[7] if len(parts) > 7 else "").encode()
                    hdr = sid.ljust(16, b"\0") + st.pack("<IHHHH", len(jpg), x, y, w_, h)
                    t0 = time.time()
                    res = sess.send_frags(b"IMG", hdr, jpg, st.pack("<I", sum(jpg) & 0xFFFFFFFF), mf)
                    out = json.dumps(dict(frags=res, ms=round((time.time() - t0) * 1000, 1)))
                elif parts[0] == "ZLP":   # ZLP 0|1
                    sess.zlp = parts[1] == "1"
                    out = "ok"
                elif parts[0] == "RTEST":   # RTEST <phases.json> : run refresh_test once, in background
                    import importlib, refresh_test
                    importlib.reload(refresh_test)  # pick up edits without restarting the session
                    threading.Thread(target=refresh_test.run, args=(sess, parts[1], False, 0), daemon=True).start()
                    out = "started"
                elif parts[0] == "RAW":
                    sess.write(bytes.fromhex("".join(parts[1:])), "raw")
                    out = "sent"
                else:
                    resp = sess.request(parts[0].encode(), bytes.fromhex("".join(parts[1:])))
                    out = json.dumps(resp, ensure_ascii=False)
            except Exception as e:
                out = f"error: {e!r}"
            c.sendall((out + "\n").encode())


class G(aoa_gadget.Gadget):
    def ftavn_session(self):
        while True:
            self.enabled.wait()
            if not self.accessory:
                time.sleep(0.1)
                continue
            try:
                SESS.tx = os.open(f"{aoa_gadget.FFS}/ep1", os.O_WRONLY)
                rx = os.open(f"{aoa_gadget.FFS}/ep2", os.O_RDONLY)
                SESS.write(ftavn.hello(), "hello")
                SESS.reader(rx)
            except OSError as e:
                SESS.L(dict(event=f"bulk session ended: {e}"))
                time.sleep(0.5)


def main():
    global SESS
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", required=True)
    ap.add_argument("--sock", default="/run/ftavn.sock")
    ap.add_argument("--udc", default=None)
    ap.add_argument("--imr", default=None, help="480x272 JPEG to send on IMR")
    ap.add_argument("--status", action="store_true", help="show logging-health screen on the HU (1 Hz)")
    ap.add_argument("--refresh-test", action="store_true", help="run refresh_test.py phase cycle (display-rate experiment)")
    ap.add_argument("--status-fps", type=float, default=7, help="status screen fps cap (HU draws a full frame in ~155 ms; flooding drops the visible rate to ~2/s; 0 = uncapped)")
    ap.add_argument("--resets", type=int, default=0, help="reconnect count to display (from watchdog)")
    ap.add_argument("--ackval", action="append", default=[], help="CMD=VAL preset auto-ACK value, e.g. CSN=1")
    a = ap.parse_args()
    SESS = Session(a.log)
    SESS.imr_file = a.imr
    for kv in a.ackval:
        k, v = kv.split("=")
        SESS.ack_values[k.encode()] = int(v, 0)
    udc = a.udc or sorted(os.listdir("/sys/class/udc"))[0]
    aoa_gadget.unbind()
    aoa_gadget.setup_configfs()
    g = G(udc)
    aoa_gadget.bind(udc)
    threading.Thread(target=g.ftavn_session, daemon=True).start()
    threading.Thread(target=serve, args=(SESS, a.sock), daemon=True).start()
    if a.refresh_test:
        import refresh_test
        threading.Thread(target=refresh_test.run, args=(SESS,), daemon=True).start()
    if a.status:
        SESS.status = True
        threading.Thread(target=status_loop, args=(SESS, a.resets, a.log, a.status_fps), daemon=True).start()
    try:
        g.ep0_loop()
    except KeyboardInterrupt:
        aoa_gadget.unbind()


if __name__ == "__main__":
    main()
