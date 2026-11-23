#!/usr/bin/env python3
# Summarize a headless run log (task 06): per route, one row per announced
# maneuver with the prenotice / imminent / pass events (distance @ sim time),
# plus REROUTE / ARRIVE, and the deviation of each event's distance from its
# threshold (300/100 m, or 1000/300 m on highways).
# usage: guide-table.py LOG
import re
import sys

guide = re.compile(r'GUIDE (\w+) maneuver=#(\d+) type=(\S+?)( hw)? dist=(-?\d+)m t=([\d.]+)')
other = re.compile(r'(route ready: .*|REROUTE .*|ARRIVE .*|DEVIATE .*)$')

routes = []  # [header, {idx: {...}}]
cur = None
extra = []
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    m = guide.search(line)
    if m:
        kind, idx, typ, hw, dist, t = m.groups()
        row = cur[1].setdefault(int(idx), {'type': typ, 'hw': bool(hw)})
        row[kind] = (int(dist), float(t))
        continue
    m = other.search(line)
    if m:
        text = m.group(1)
        if text.startswith('route ready'):
            cur = [text, {}, []]
            routes.append(cur)
        elif cur is not None:
            cur[2].append(text)
        else:
            extra.append(text)

maxdev = {}
for header, rows, notes in routes:
    passes = [r['pass'][1] for r in rows.values() if 'pass' in r]
    first_t = min((v[1] for r in rows.values() for k, v in r.items() if k in ('prenotice', 'imminent', 'pass')), default=0)
    print(f'**{header}**\n')
    print('| # | type | hw | prenotice | imminent | pass |')
    print('|---|---|---|---|---|---|')
    for idx in sorted(rows):
        r = rows[idx]
        cells = []
        for kind, th in (('prenotice', 1000 if r['hw'] else 300), ('imminent', 300 if r['hw'] else 100), ('pass', -20)):
            if kind in r:
                d, t = r[kind]
                cells.append(f'{d} m @ {t:.1f}')
                # lateness of threshold crossings only (not "became the next
                # maneuver already inside the threshold": right after the route
                # arrived, or after the previous maneuver's pass)
                crossing = (kind == 'imminent' and 'prenotice' in r) or \
                           (kind == 'prenotice' and t > first_t and not any(t - 2.0 <= p <= t for p in passes))
                if crossing:
                    maxdev[kind] = max(maxdev.get(kind, 0), th - d)
            else:
                cells.append('—')
        print(f"| {idx} | {r['type']} | {'hw' if r['hw'] else ''} | " + ' | '.join(cells) + ' |')
    for n in notes:
        print(f'\n- {n}')
    print()
print('max lateness vs threshold (crossings only):', {k: f'{v} m' for k, v in maxdev.items()})
