#!/usr/bin/env python3
"""Measure the HU's real display update rate with a webcam (/dev/video0) aimed at the screen.

  ./camtest.py PHASES.json OUTDIR [--log SESSION_LOG]

Runs: camera capture (wall-clock timestamps) -> RTEST on the running session -> waits for
phase_end events in the session log -> analyses the bar band of each camera frame.
An "update" = the brightest green spot in the bar moves (newest cell is brightest; LCD ghosts fade).
"""
import argparse, json, os, subprocess, sys, time, glob
import numpy as np

CAM = "/dev/video0"
W, H = 640, 480
# camera-space geometry of the HU screen (calibrate with snapshots): screen x 0..480 -> cam X0..X1, bar row band
X0, X1 = 70, 585
BAND = (205, 262)


def screen_to_cam_x(x):
    return X0 + (X1 - X0) * x / 480


def setup_camera():
    # Logitech 046d:0991 quirk: frame rate = exposure_time_absolute / 10 (capped at 30), i.e. the value acts
    # like a 1/N s shutter. >=300 gives 30 fps with a short shutter (sharp LCD transitions).
    subprocess.run(["v4l2-ctl", "-d", CAM, "-c", "auto_exposure=1", "-c", "exposure_dynamic_framerate=0",
                    "-c", "exposure_time_absolute=300", "-c", "gain=80", "-c", "backlight_compensation=0"], check=True)


def capture(path, seconds):
    # -t must be an INPUT option: with -copyts the output timestamps start at the wall-clock epoch
    return subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "v4l2", "-input_format", "mjpeg",
                             "-video_size", f"{W}x{H}", "-framerate", "30", "-use_wallclock_as_timestamps", "1",
                             "-t", str(seconds), "-i", CAM, "-c", "copy", "-copyts", path])


def frames(path):
    pts = [float(x) for x in subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries",
                                             "frame=pts_time", "-of", "csv=p=0", path],
                                            capture_output=True, text=True).stdout.split()]
    y0, y1 = BAND
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-vf", f"crop={W}:{y1 - y0}:0:{y0}",
                          "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], capture_output=True).stdout
    a = np.frombuffer(raw, np.uint8).reshape(-1, y1 - y0, W, 3).astype(np.int16)
    n = min(len(a), len(pts))
    return np.array(pts[:n]), a[:n]


def analyse(pts, a, phases):
    green = np.clip(a[..., 1] - (a[..., 0] + a[..., 2]) // 2, 0, None).sum(1)  # (n, W) column profile
    green = np.apply_along_axis(lambda r: np.convolve(r, np.ones(7) / 7, "same"), 1, green)
    rows = []
    for ph in phases:
        w = ph.get("w", 480)  # the HU centres every image horizontally
        lo, hi = (screen_to_cam_x((480 - w) / 2), screen_to_cam_x((480 + w) / 2)) if ph["kind"] not in ("full", "strip") else (X0, X1)
        lo, hi = int(lo), int(hi)
        m = (pts >= ph["start"] + 0.3) & (pts <= ph["end"] - 0.1)
        idx = np.where(m)[0]
        if len(idx) < 10:
            rows.append((ph, None))
            continue
        pos = green[idx, lo:hi].argmax(1) + lo
        strength = green[idx, lo:hi].max(1)
        ok = strength > 0.4 * np.percentile(green[:, X0:X1].max(1), 95)  # a clearly lit cell is present
        moves = 0
        last = None
        t_moves = []
        for k, (p, good) in enumerate(zip(pos, ok)):
            if not good:
                continue
            if last is not None and abs(p - last) > 8:
                moves += 1
                t_moves.append(pts[idx[k]])
            last = p
        dur = pts[idx[-1]] - pts[idx[0]]
        gaps = np.diff(t_moves) if len(t_moves) > 1 else np.array([0])
        rows.append((ph, dict(cam_fps=len(idx) / dur, updates=moves, rate=moves / dur,
                              gap_med=float(np.median(gaps)) * 1000, gap_max=float(gaps.max()) * 1000)))
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("phases")
    ap.add_argument("outdir")
    ap.add_argument("--log", default=None, help="session JSONL log (default: newest in var/camtest/session*.jsonl)")
    ap.add_argument("--sock", default="/run/ftavn.sock")
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    log = a.log or sorted(glob.glob(os.path.join(os.path.dirname(a.outdir.rstrip("/")), "session*.jsonl")), key=os.path.getmtime)[-1]
    nph = len(json.load(open(a.phases)))
    vid = os.path.join(a.outdir, "cap.mkv")
    dur = nph * 7.0 + 6
    setup_camera()
    cam = capture(vid, dur)
    time.sleep(1.5)
    mark = os.path.getsize(log)
    subprocess.run(["sh", "-c", f"echo 'RTEST {os.path.abspath(a.phases)}' | socat -t3 - UNIX:{a.sock}"], check=True)
    phases, starts = [], {}
    deadline = time.time() + dur + 10
    while time.time() < deadline and len(phases) < nph:
        time.sleep(1)
        with open(log) as f:
            f.seek(mark)
            for l in f:
                d = json.loads(l)
                if d.get("event") == "phase_start":
                    starts[d["phase"]] = d
                elif d.get("event") == "phase_end" and d["phase"] in starts and all(p["name"] != d["phase"] for p in phases):
                    s = starts[d["phase"]]
                    phases.append(dict(name=d["phase"], kind=s["kind"], fps=s["fps"], w=s.get("w", 480), start=s["abs"], end=d["abs"], sent_rate=d["rate"]))
    cam.terminate()
    cam.wait()
    pts, fr = frames(vid)
    res = analyse(pts, fr, phases)
    out = []
    print(f"{'phase':18} {'sent/s':>7} {'shown/s':>8} {'gap med':>8} {'gap max':>8}")
    for ph, r in res:
        if r is None:
            print(f"{ph['name']:18} (no camera coverage)")
            continue
        print(f"{ph['name']:18} {ph['sent_rate']:7.1f} {r['rate']:8.1f} {r['gap_med']:7.0f}ms {r['gap_max']:7.0f}ms")
        out.append(dict(ph, **r))
    json.dump(out, open(os.path.join(a.outdir, "result.json"), "w"), indent=1)


if __name__ == "__main__":
    main()
