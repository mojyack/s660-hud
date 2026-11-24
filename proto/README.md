# Host setup (RPi5, Arch Linux ARM mainline kernel) for protocol-spec.md work

## Real USB gadget on the Pi 5 USB-C port
The mainline `bcm2712-rpi-5-b.dtb` has no node for the BCM2712 dwc2 OTG
controller (USB-C port), so `/sys/class/udc` is empty without an overlay.
- `rpi5-dwc2-gadget-overlay.dts` -> `/boot/overlays/rpi5-dwc2-gadget.dtbo`
  (rebuild: `dtc -@ -I dts -O dtb -o rpi5-dwc2-gadget.dtbo rpi5-dwc2-gadget-overlay.dts`)
- `/boot/config.txt`: `dtoverlay=rpi5-dwc2-gadget` (backup: `/boot/config.txt.pre-gadget`)
- `/etc/modules-load.d/gadget.conf`: libcomposite, usb_f_fs
After reboot, `ls /sys/class/udc` should show `1000480000.usb`.

POWER: the HU's USB port cannot power a Pi 5. Feed 5V via GPIO header (or a
USB-C power/data splitter) and connect only data (+GND) to the HU.

## Loopback testing without the HU (dummy_hcd)
`dummy_hcd/` builds the loopback UDC+HCD out of tree (not in the Arch kernel):
    make -C /usr/lib/modules/$(uname -r)/build M=$PWD/dummy_hcd modules
    doas insmod dummy_hcd/dummy_hcd.ko        # -> UDC dummy_udc.0
Rebuild after every kernel update (needs linux-aarch64-headers; source from v7.3.5).

## Tools
- `ftavn.py`      FTAvn frame encode/decode (spec §2)
- `aoa_gadget.py` "phone" side: Android device -> AOA 51/52/53 -> 18D1:2D00, sends ZZZ hello, ACKs frames
                   (`doas ./aoa_gadget.py --udc dummy_udc.0`, or default first UDC = real port)
- `session.py`    real-HU session: auto-ACK, JSONL log, command socket /run/ftavn.sock
                   (`doas ./session.py --log X.jsonl --ackval CSN=1 --imr grid.jpg`; see spec §9)
- `rcn.py`        RCN (driving data) decoder
- `status_screen.py` logging-health screen shown on the HU (`session.py --status`)
- `drive_logger.sh` watchdog: `doas ./drive_logger.sh OUTDIR` keeps logging + status screen alive across HU power cycles
- `hu_sim.py`     HU side simulator (pyusb) for loopback tests: `doas ./hu_sim.py`
- `hud/`          HDMI HUD sample (SDL3, 480x272 logical canvas stretched to the 720x480 HDMI mode): `make -C hud`, `hud/hud -f` (demo drive) or `hud/rcn_feed.py LOG.jsonl | hud/hud -f --stdin`
On the real HU, aoa_gadget.py logs the AOA ident strings the HU sends (spec §10-1).
