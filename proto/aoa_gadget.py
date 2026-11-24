#!/usr/bin/env python3
"""Pretend to be an Android phone towards an AOA-capable host (the HU).

Phase 1: enumerate as a normal Android device, answer AOA vendor requests
         51 GET_PROTOCOL / 52 SEND_STRING / 53 START on ep0 (FunctionFS with
         ALL_CTRL_RECIP|CONFIG0_SETUP so device-recipient vendor requests reach us).
Phase 2: re-enumerate as 18D1:2D00 (accessory) and speak FTAvn on the bulk pair.

Run as root:  ./aoa_gadget.py [--udc NAME]
"""
import argparse, os, struct, subprocess, sys, threading, time
import ftavn

G = "/sys/kernel/config/usb_gadget/aoa"
FFS = "/dev/ffs-aoa"
PHASE1_ID = (0x18D1, 0x4EE1)   # Google "Nexus/Pixel (MTP)"; HU may filter, see spec §10-1
ACCESSORY_ID = (0x18D1, 0x2D00)
AOA_PROTOCOL = 2

# FunctionFS constants
DESC_MAGIC_V2, STR_MAGIC = 3, 2
HAS_FS, HAS_HS, ALL_CTRL_RECIP, CONFIG0_SETUP = 1, 2, 64, 128
EV_NAMES = ["BIND", "UNBIND", "ENABLE", "DISABLE", "SETUP", "SUSPEND", "RESUME"]
AOA_STR = ["manufacturer", "model", "description", "version", "uri", "serial"]


def w(path, val):
    with open(path, "w") as f:
        f.write(val)


def descriptors():
    def intf():
        return struct.pack("<BBBBBBBBB", 9, 4, 0, 0, 2, 0xFF, 0xFF, 0, 1)

    def ep(addr, mps):
        return struct.pack("<BBBBHB", 7, 5, addr, 2, mps, 0)

    fs = intf() + ep(0x81, 64) + ep(0x02, 64)
    hs = intf() + ep(0x81, 512) + ep(0x02, 512)
    body = struct.pack("<II", 3, 3) + fs + hs
    hdr = struct.pack("<III", DESC_MAGIC_V2, 12 + len(body), HAS_FS | HAS_HS | ALL_CTRL_RECIP | CONFIG0_SETUP)
    return hdr + body


def strings():
    s = b"Android Accessory Interface\0"
    body = struct.pack("<IIH", 1, 1, 0x0409) + s
    return struct.pack("<II", STR_MAGIC, 8 + len(body)) + body


def setup_configfs():
    subprocess.run(["modprobe", "libcomposite"], check=True)
    subprocess.run(["modprobe", "usb_f_fs"], check=True)
    if not os.path.isdir(G):
        os.makedirs(G)
        w(f"{G}/bcdUSB", "0x0200")
        os.makedirs(f"{G}/strings/0x409")
        w(f"{G}/strings/0x409/manufacturer", "Google")
        w(f"{G}/strings/0x409/product", "Pixel")
        w(f"{G}/strings/0x409/serialnumber", "0123456789ABCDEF")
        os.makedirs(f"{G}/configs/c.1/strings/0x409")
        w(f"{G}/configs/c.1/strings/0x409/configuration", "aoa")
        w(f"{G}/configs/c.1/MaxPower", "100")
        os.makedirs(f"{G}/functions/ffs.aoa")
        os.symlink(f"{G}/functions/ffs.aoa", f"{G}/configs/c.1/ffs.aoa")
    set_ids(*PHASE1_ID)
    # GADGET_MAX_SPEED=full-speed forces 12 Mbit/s (more tolerant of noisy wiring); default high-speed
    w(f"{G}/max_speed", os.environ.get("GADGET_MAX_SPEED", "high-speed"))
    os.makedirs(FFS, exist_ok=True)
    if not os.path.ismount(FFS):
        subprocess.run(["mount", "-t", "functionfs", "aoa", FFS], check=True)


def set_ids(vid, pid):
    w(f"{G}/idVendor", f"0x{vid:04x}")
    w(f"{G}/idProduct", f"0x{pid:04x}")


def bind(udc):
    w(f"{G}/UDC", udc)


def unbind():
    try:
        w(f"{G}/UDC", "\n")
    except OSError:
        pass


class Gadget:
    def __init__(self, udc):
        self.udc = udc
        self.ep0 = os.open(f"{FFS}/ep0", os.O_RDWR)
        os.write(self.ep0, descriptors())
        os.write(self.ep0, strings())
        self.aoa_strings = {}
        self.accessory = False
        self.enabled = threading.Event()

    def reenumerate_as_accessory(self):
        time.sleep(0.05)  # let the status stage of START complete
        print("[gadget] START received -> re-enumerating as accessory", flush=True)
        unbind()
        set_ids(*ACCESSORY_ID)
        self.accessory = True
        time.sleep(0.2)
        bind(self.udc)

    def ep0_loop(self):
        while True:
            ev = os.read(self.ep0, 12 * 4)
            for i in range(0, len(ev), 12):
                rt, req, val, idx, ln, typ = struct.unpack_from("<BBHHHB", ev, i)
                name = EV_NAMES[typ] if typ < len(EV_NAMES) else typ
                if typ != 4:
                    print(f"[gadget] event {name}", flush=True)
                    if name == "ENABLE":
                        self.enabled.set()
                    elif name in ("DISABLE", "UNBIND"):
                        self.enabled.clear()
                    continue
                self.handle_setup(rt, req, val, idx, ln)

    def handle_setup(self, rt, req, val, idx, ln):
        is_in = rt & 0x80
        vendor = (rt & 0x60) == 0x40
        if vendor and req == 51 and is_in:
            os.write(self.ep0, struct.pack("<H", AOA_PROTOCOL)[:ln])
            print(f"[gadget] AOA GET_PROTOCOL -> {AOA_PROTOCOL}", flush=True)
        elif vendor and req == 52 and not is_in:
            data = os.read(self.ep0, ln) if ln else b""
            s = data.split(b"\0")[0].decode(errors="replace")
            key = AOA_STR[idx] if idx < len(AOA_STR) else idx
            self.aoa_strings[key] = s
            print(f"[gadget] AOA SEND_STRING {key} = {s!r}", flush=True)
        elif vendor and req == 53 and not is_in:
            os.read(self.ep0, 0)
            print(f"[gadget] AOA START strings={self.aoa_strings}", flush=True)
            threading.Thread(target=self.reenumerate_as_accessory, daemon=True).start()
        else:
            print(f"[gadget] unhandled setup rt={rt:#x} req={req} val={val:#x} idx={idx} len={ln} -> stall", flush=True)
            try:  # stall = transfer in the wrong direction
                os.read(self.ep0, 0) if is_in else os.write(self.ep0, b"")
            except OSError:
                pass

    def ftavn_session(self):
        while True:
            self.enabled.wait()
            if not self.accessory:
                time.sleep(0.1)
                continue
            try:
                tx = os.open(f"{FFS}/ep1", os.O_WRONLY)
                rx = os.open(f"{FFS}/ep2", os.O_RDONLY)
                os.write(tx, ftavn.hello())
                print("[gadget] sent FTAvn hello (ZZZ)", flush=True)
                buf = b""
                while True:
                    buf += os.read(rx, 16384)
                    while True:
                        fr, buf = ftavn.decode(buf)
                        if fr is None:
                            break
                        print(f"[gadget] RX {fr}", flush=True)
                        if fr["kind"] == b"D" and fr["cmd"] != b"ACK":
                            os.write(tx, ftavn.encode(b"ACK", b"\0\0\0\0", ident=fr["id"], kind=b"A", seq=0xFFFF, dseq=255))
            except OSError as e:
                print(f"[gadget] bulk session ended: {e}", flush=True)
                for fd in ("tx", "rx"):
                    try:
                        os.close(locals()[fd])
                    except Exception:
                        pass
                time.sleep(0.2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--udc", default=None, help="UDC name (default: first in /sys/class/udc)")
    a = ap.parse_args()
    udc = a.udc or sorted(os.listdir("/sys/class/udc"))[0]
    unbind()
    setup_configfs()
    g = Gadget(udc)
    bind(udc)
    print(f"[gadget] bound to {udc} as {PHASE1_ID[0]:04x}:{PHASE1_ID[1]:04x}", flush=True)
    threading.Thread(target=g.ftavn_session, daemon=True).start()
    try:
        g.ep0_loop()
    except KeyboardInterrupt:
        unbind()


if __name__ == "__main__":
    main()
