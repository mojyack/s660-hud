#!/usr/bin/env python3
# Summarize the --stats lines of a real-time run (NAV_FPS_CAP=30, x1).
#   stats: <fps> fps, avg <wall ms/frame>, max <max busy ms>; map draw avg/max; busy avg <ms> (sim t=<s>)
#   SLOW frame <ms>: ...  (t=<s>)              one line per frame over 33 ms
# usage: fps_summary.py LOG [T0 T1]   (only seconds with T0 <= sim t < T1)
import re
import sys

stats_re = re.compile(r'stats: ([\d.]+) fps, avg ([\d.]+) ms, max ([\d.]+) ms; map draw avg ([\d.]+) ms, max ([\d.]+) ms; busy avg ([\d.]+) ms \(sim t=([\d.]+)\)')
slow_re = re.compile(r'SLOW frame ([\d.]+) ms.*\(t=([\d.]+)\)')

path = sys.argv[1]
t0 = float(sys.argv[2]) if len(sys.argv) > 2 else -1
t1 = float(sys.argv[3]) if len(sys.argv) > 3 else 1e9
rows, slow = [], []
for line in open(path, encoding='utf-8', errors='replace'):
    if m := stats_re.search(line):
        v = [float(x) for x in m.groups()]
        if t0 <= v[6] < t1:
            rows.append(v)
    elif m := slow_re.search(line):
        ms, t = float(m.group(1)), float(m.group(2))
        if t0 <= t < t1:
            slow.append((ms, t))
if not rows:
    sys.exit('no stats lines')
n = len(rows)
fps = [r[0] for r in rows]
busy = [r[5] for r in rows]
frames = sum(fps)
print(f'{path} [{t0:g}, {t1:g}): {n} s of stats, ~{frames:.0f} frames')
print(f'  fps: mean {sum(fps) / n:.2f}, min {min(fps):.1f} (1-s windows)')
print(f'  frame wall avg {sum(r[1] for r in rows) / n:.2f} ms (paced at 33.3 ms by NAV_FPS_CAP)')
print(f'  busy (work per frame) mean {sum(busy) / n:.2f} ms, worst 1-s mean {max(busy):.2f} ms')
print(f'  max single frame {max(r[2] for r in rows):.1f} ms; map draw mean {sum(r[3] for r in rows) / n:.2f} ms, max {max(r[4] for r in rows):.1f} ms')
print(f'  frames over 33 ms: {len(slow)} ({100 * len(slow) / max(frames, 1):.2f} %), seconds containing one: {len({int(t) for _, t in slow})}')
if slow:
    print(f'  slow frames: max {max(s[0] for s in slow):.1f} ms, median {sorted(s[0] for s in slow)[len(slow) // 2]:.1f} ms')
