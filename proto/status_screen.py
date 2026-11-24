"""480x272 logging-health screen for the HU (sent as IMG once per second).

Healthy  : green banner, clock + heartbeat bar advance every second.
Degraded : amber/red banner when RCN rate drops (link alive, data starving).
Broken   : screen freezes or HU falls back to its own screen -> check wiring.
"""
import io, time, datetime, zoneinfo
from PIL import Image, ImageDraw, ImageFont

W, H = 480, 272
_F = "/usr/share/fonts/noto/NotoSans-Bold.ttf"
_M = "/usr/share/fonts/noto/NotoSansMono-Bold.ttf"
F_BIG = ImageFont.truetype(_F, 44)
F_MID = ImageFont.truetype(_M, 26)
F_SM = ImageFont.truetype(_M, 18)


def render(st: dict, quality=40) -> bytes:
    """st keys: rcn_hz, rx_total, uptime, reconnects, tick, rpm, kmh, boost_kpa, log_mb"""
    hz = st.get("rcn_hz", 0)
    if hz >= 8:
        bg, label = (0, 140, 60), "LOGGING OK"
    elif hz >= 1:
        bg, label = (200, 130, 0), "LOGGING SLOW"
    else:
        bg, label = (170, 20, 20), "NO DATA"
    im = Image.new("RGB", (W, H), (10, 10, 14))
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, W, 70], fill=bg)
    d.text((16, 8), label, font=F_BIG, fill=(255, 255, 255))
    d.text((W - 130, 22), datetime.datetime.now(zoneinfo.ZoneInfo("Asia/Tokyo")).strftime("%H:%M:%S"), font=F_SM, fill=(255, 255, 255))

    # heartbeat: a block that moves one step per update -> frozen screen is obvious
    tick = st.get("tick", 0)
    for i in range(16):
        x = 16 + i * 28
        on = i == tick % 16
        d.rectangle([x, 84, x + 22, 100], fill=(0, 220, 120) if on else (45, 45, 55))

    up = int(st.get("uptime", 0))
    rows = [
        f"RCN {hz:4.1f}Hz  scr {st.get('fps', 0):4.1f}fps",
        f"up {up // 3600:02d}:{up // 60 % 60:02d}:{up % 60:02d}  resets {st.get('reconnects', 0)}",
        f"{st.get('rpm', 0):>5} rpm {st.get('kmh', 0):>4} km/h",
        f"boost {st.get('boost_kpa', 0):+6.1f} kPa  log {st.get('log_mb', 0):.1f}MB",
    ]
    for i, r in enumerate(rows):
        d.text((16, 110 + i * 38), r, font=F_MID, fill=(230, 230, 230))
    b = io.BytesIO()
    im.save(b, "JPEG", quality=quality)
    return b.getvalue()


if __name__ == "__main__":
    import sys
    open(sys.argv[1], "wb").write(render(dict(rcn_hz=10, rx_total=12345, uptime=3723, reconnects=2,
                                               tick=5, rpm=3255, kmh=37, boost_kpa=4.5, log_mb=12.3)))
