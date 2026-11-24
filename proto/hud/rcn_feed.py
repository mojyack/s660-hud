#!/usr/bin/env python3
"""Turn session.py JSONL logs into `hud --stdin` lines.

  ./rcn_feed.py ../../var/captures/s7.jsonl | ./hud -f --stdin          # replay at recorded speed
  ./rcn_feed.py --follow /path/live.jsonl | ./hud -f --stdin           # tail a running session log
  ./rcn_feed.py --follow-dir OUTDIR | ./hud -f --stdin                  # tail the newest drive-*.jsonl (drive_logger.sh)
"""
import glob
import argparse, json, os, sys, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import rcn  # noqa: E402

MMHG_TO_KPA = 0.133322


def num(v):
    return v if isinstance(v, (int, float)) and not isinstance(v, bool) else None


def convert(d):
    out = {}
    if (v := num(d.get("speed"))) is not None:
        out["speed"] = v
    if (v := num(d.get("engine_speed"))) is not None:
        out["rpm"] = v
    b, a = num(d.get("boost_pressure")), num(d.get("atmospheric_pressure"))
    if b is not None and a is not None:  # both mmHg absolute (spec §4) -> gauge kPa
        out["boost"] = round((b - a) * MMHG_TO_KPA, 1)
    if (v := num(d.get("accel_pedal_position"))) is not None:
        out["accel"] = v
    if (v := num(d.get("brake_pressure"))) is not None:
        out["brake"] = v
    return out


def newest(d):
    fs = glob.glob(os.path.join(d, "drive-*.jsonl"))
    return max(fs, key=os.path.getmtime) if fs else None


def dir_lines(d):
    """tail the newest log in d, switching when drive_logger.sh starts a new session"""
    cur, f = None, None
    while True:
        line = f.readline() if f else ""
        if line:
            yield line
            continue
        time.sleep(0.02)
        n = newest(d)
        if n and n != cur:
            if f:
                f.close()
            first = cur is None
            cur, f = n, open(n)
            if first:  # (re)started mid-session: live data only, newer sessions from their start
                f.seek(0, os.SEEK_END)


def lines(f, follow):
    while True:
        line = f.readline()
        if line:
            yield line
        elif follow:
            time.sleep(0.02)
        else:
            return


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log", nargs="?")
    ap.add_argument("--follow-dir", help="tail the newest drive-*.jsonl in this directory")
    ap.add_argument("--follow", action="store_true", help="tail the log (live), no replay timing")
    ap.add_argument("--speed", type=float, default=1.0, help="replay speed factor")
    args = ap.parse_args()
    if args.follow_dir:
        args.follow = True
        src = dir_lines(args.follow_dir)
    else:
        f = open(args.log)
        if args.follow:
            f.seek(0, os.SEEK_END)
        src = lines(f, args.follow)
    t0 = w0 = None
    for line in src:
        try:
            rec = json.loads(line)
        except ValueError:
            continue
        if rec.get("cmd") != "RCN" or "payload" not in rec:
            continue
        try:
            d = rcn.decode(bytes.fromhex(rec["payload"]))
        except Exception:
            continue
        if not args.follow and (t := rec.get("t")) is not None:
            if t0 is None:
                t0, w0 = t, time.monotonic()
            delay = (t - t0) / args.speed - (time.monotonic() - w0)
            if delay > 0:
                time.sleep(delay)
        kv = convert(d)
        if kv:
            print(" ".join(f"{k}={v}" for k, v in kv.items()), flush=True)


if __name__ == "__main__":
    try:
        main()
    except (BrokenPipeError, KeyboardInterrupt):
        pass
