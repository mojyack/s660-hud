"""HU display refresh-rate experiment (run via: session.py --refresh-test).

Cycles phases of PHASE_SEC each. Banner colour identifies the phase in a video;
a 16-cell bar (full/strip phases) or 4-cell bar (small-patch phases) advances one
cell per SENT image, so the video shows how many sent images the HU skipped.
"""
import io, struct, time
from PIL import Image, ImageDraw, ImageFont

W, H = 480, 272
F = ImageFont.truetype("/usr/share/fonts/noto/NotoSans-Bold.ttf", 34)
BAR_Y, BAR_H = 116, 40  # bar centred vertically: the HU ignores IMG X/Y and centres every image
PHASE_SEC = 6.0
# name, banner rgb, kind, (x, y, w, h) of updated region, fps cap (0 = max)
PHASES = [  # sweep 2: find the rate ceiling per update size (flooding was shown to starve the HU)
    ("A full 6fps", (230, 120, 0), "full", (0, 0, 480, 272), 6),
    ("B full 10fps", (220, 220, 0), "full", (0, 0, 480, 272), 10),
    ("C full 15fps", (230, 230, 230), "full", (0, 0, 480, 272), 15),
    ("D small 15fps", (200, 0, 200), "small", (0, BAR_Y, 96, BAR_H), 15),
    ("E small 25fps", (0, 190, 190), "small", (0, BAR_Y, 96, BAR_H), 25),
    ("F strip 15fps", (0, 60, 220), "strip", (0, BAR_Y, 480, BAR_H), 15),
    ("G strip 25fps", (110, 110, 110), "strip", (0, BAR_Y, 480, BAR_H), 25),
]

def jpeg(im, q=40):
    b = io.BytesIO()
    im.save(b, "JPEG", quality=q)
    return b.getvalue()


def draw_bar(d, ox, oy, width, cells, n):
    d.rectangle([ox, oy, ox + width - 1, oy + BAR_H - 1], fill=(15, 15, 20))
    pitch = width / cells
    for i in range(cells):
        x0 = ox + int(i * pitch) + 3
        x1 = ox + int((i + 1) * pitch) - 3
        d.rectangle([x0, oy + 6, x1, oy + BAR_H - 7], fill=(0, 255, 0) if i == n % cells else (50, 50, 60))


def background(name, color):
    im = Image.new("RGB", (W, H), (15, 15, 20))
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, W, 70], fill=color)
    d.text((16, 14), name, font=F, fill=(255, 255, 255))
    return im


def full_frame(name, color, n):
    im = background(name, color)
    draw_bar(ImageDraw.Draw(im), 0, BAR_Y, 480, 16, n)
    return jpeg(im)


def region_frame(kind, n, w=96, h=BAR_H):
    """w x h image; the HU centres it, so its bar row lines up with the centred bar of the background."""
    if kind == "strip":
        w = 480
    cells = min(16, max(4, w // 30))
    im = Image.new("RGB", (w, h), (15, 15, 20))
    draw_bar(ImageDraw.Draw(im), 0, (h - BAR_H) // 2, w, cells, n)
    return jpeg(im)


def send(sess, jpg, x, y, w, h):
    hdr = b"".ljust(16, b"\0") + struct.pack("<IHHHH", len(jpg), x, y, w, h)
    r = sess.send_frags(b"IMG", hdr, jpg, struct.pack("<I", sum(jpg) & 0xFFFFFFFF), 65535)
    return bool(r) and r[-1] == "A"


def load_phases(p=None):
    """JSON file: [[name, [r,g,b], kind, [x,y,w,h], fps], ...] (default: PHASES)"""
    import json, os
    p = p or os.environ.get("REFRESH_PHASES")
    if not p:
        return PHASES
    return [(n, tuple(c), k, tuple(r), f) for n, c, k, r, f in json.load(open(p))]


def run(sess, phases_path=None, loop=None, delay=None):
    import os
    while sess.tx is None:
        time.sleep(0.2)
    time.sleep(float(os.environ.get("REFRESH_DELAY", "3")) if delay is None else delay)  # let startup/IMR settle
    if loop is None:
        loop = os.environ.get("REFRESH_LOOP", "1") == "1"
    while True:
        for name, color, kind, (x, y, w, h), cap in load_phases(phases_path):
            if kind != "full":  # paint banner + static parts once, then only the region
                bg = background(name, color)
                draw_bar(ImageDraw.Draw(bg), 0, BAR_Y, 480, 16, 0)
                send(sess, jpeg(bg), 0, 0, 480, 272)
                time.sleep(0.6)  # let the HU actually draw it (newer images arriving early make it drop this one)
            t_end = time.time() + PHASE_SEC
            n, sent, t0 = 0, 0, time.time()
            sess.L(dict(event="phase_start", phase=name, kind=kind, fps=cap, w=w, h=h, abs=t0))
            while time.time() < t_end:
                t = time.time()
                jpg = full_frame(name, color, n) if kind == "full" else region_frame(kind, n, w, h)
                if send(sess, jpg, x, y, w, h):
                    sent += 1
                n += 1
                if cap:
                    time.sleep(max(0.0, 1.0 / cap - (time.time() - t)))
            t1 = time.time()
            sess.L(dict(event="phase_end", phase=name, sent=sent, abs=t1, rate=round(sent / (t1 - t0), 2)))
        if not loop:
            sess.L(dict(event="refresh_test_done", abs=time.time()))
            return
