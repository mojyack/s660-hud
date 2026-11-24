#!/usr/bin/env python3
"""Minimal head-unit (AOA host) simulator for loopback testing via dummy_hcd.
Does the AOA switch, then reads the FTAvn hello and sends one frame."""
import sys, time
import usb.core, usb.util
import ftavn

AOA_IDS = {(0x18D1, p) for p in range(0x2D00, 0x2D06)}


def find_phone():
    for d in usb.core.find(find_all=True):
        if d.idVendor == 0x18D1:
            return d


def main():
    d = find_phone()
    if d is None:
        sys.exit("no Android-looking device")
    if (d.idVendor, d.idProduct) not in AOA_IDS:
        proto = int.from_bytes(d.ctrl_transfer(0xC0, 51, 0, 0, 2), "little")
        print(f"[hu] GET_PROTOCOL = {proto}")
        for i, s in enumerate(["DENSO TEN", "S660 HU (sim)", "desc", "1.0", "", "0000"]):
            d.ctrl_transfer(0x40, 52, 0, i, s.encode() + b"\0")
        d.ctrl_transfer(0x40, 53, 0, 0, None)
        print("[hu] sent START, waiting for re-enumeration")
        for _ in range(50):
            time.sleep(0.1)
            d = find_phone()
            if d is not None and (d.idVendor, d.idProduct) in AOA_IDS:
                break
        else:
            sys.exit("device did not come back as accessory")
    print(f"[hu] accessory {d.idVendor:04x}:{d.idProduct:04x}")
    try:
        if d.is_kernel_driver_active(0):
            d.detach_kernel_driver(0)
    except Exception:
        pass
    d.set_configuration()
    intf = d.get_active_configuration()[(0, 0)]
    ep_in = usb.util.find_descriptor(intf, custom_match=lambda e: e.bEndpointAddress & 0x80)
    ep_out = usb.util.find_descriptor(intf, custom_match=lambda e: not e.bEndpointAddress & 0x80)
    fr, _ = ftavn.decode(bytes(ep_in.read(16384, timeout=3000)))
    print(f"[hu] RX {fr}")
    assert fr["cmd"] == b"ZZZ"
    ep_out.write(ftavn.encode(b"AKR", ident=1))
    print("[hu] TX AKR")
    fr, _ = ftavn.decode(bytes(ep_in.read(16384, timeout=3000)))
    print(f"[hu] RX {fr}")
    print("[hu] OK: AOA handshake + FTAvn hello/ACK round-trip works")


if __name__ == "__main__":
    main()
