#!/usr/bin/env python3
# Check a headless sidecar log (task 08-final, items 5 and 6).
#   - every GUIDE/ARRIVE event has a matching "SE <kind>" at the same sim time; a REROUTE
#     (offroute) is answered later by its result: "SE reroute" (the new route) or "SE no-route"
#     (failed; the retries after a failure stay quiet until one works)
#   - per guidance class (street / highway): how late each threshold crossing fired
#     (300/100 m on streets, 1000/300 m on highways; pass = 20 m after the point)
#   - PANEL open/close: each guided maneuver (except the destination) opens the
#     panel, and the panel is closed or handed over to the next maneuver after it
# usage: check-log.py LOG [LOG...]
import re
import sys

guide_re = re.compile(r'GUIDE (\w+) maneuver=#(\d+) type=(\S+?)( hw)? dist=(-?\d+)m t=([\d.]+)')
se_re = re.compile(r'SE (prenotice|imminent|pass|arrive|reroute|no-route) t=([\d.]+)')  # the guidance's
reroute_re = re.compile(r'REROUTE reason=(\w+) t=([\d.]+)')
arrive_re = re.compile(r'ARRIVE t=([\d.]+)')
panel_re = re.compile(r'PANEL (open|close) maneuver=#(\d+)(?: dist=(\d+)m)? t=([\d.]+)')
route_re = re.compile(r'route ready: (.*)')


def check(path):
    events = []  # (kind, t) expected SE
    ses = []
    routes = []
    cur = None
    for line in open(path, encoding='utf-8', errors='replace'):
        if m := route_re.search(line):
            cur = {'hdr': m.group(1), 'guides': {}, 'panel': []}
            routes.append(cur)
        elif m := guide_re.search(line):
            kind, idx, typ, hw, dist, t = m.groups()
            events.append((kind, float(t)))
            cur['guides'].setdefault(int(idx), {'type': typ, 'hw': bool(hw)})[kind] = (int(dist), float(t))
        elif m := se_re.search(line):
            ses.append((m.group(1), float(m.group(2))))
        elif m := reroute_re.search(line):
            if m.group(1) == 'offroute':
                events.append(('reroute', float(m.group(2))))
        elif m := arrive_re.search(line):
            events.append(('arrive', float(m.group(1))))
        elif m := panel_re.search(line):
            cur['panel'].append((m.group(1), int(m.group(2)), float(m.group(4))))

    ok_se = sorted(e for e in events if e[0] != 'reroute') == sorted(e for e in ses if e[0] not in ('reroute', 'no-route'))
    # a reroute's result: one SE after its event, the event's retries quiet after a no-route
    open_t, failed = None, False
    for t, k in sorted([(t, 'event') for k, t in events if k == 'reroute'] + [(t, k) for k, t in ses if k in ('reroute', 'no-route')]):
        if k == 'event':
            ok_se &= open_t is None or failed
            open_t = t
        elif k == 'reroute':
            ok_se &= open_t is not None
            open_t, failed = None, False
        else:  # no-route: a reroute's, or a search the user asked for
            if open_t is not None:
                open_t, failed = None, True
    ok_se &= open_t is None or failed
    counts = {}
    for k, _ in ses:
        counts[k] = counts.get(k, 0) + 1
    print(f'## {path}')
    print(f'- SE total {len(ses)} {counts}; GUIDE/REROUTE/ARRIVE events {len(events)}; '
          f'one SE per event at the same sim time (reroutes: at the result): {"OK" if ok_se else "MISMATCH"}')
    if not ok_se:
        print('  only events:', sorted(set(events) - set(ses))[:10])
        print('  only SE:', sorted(set(ses) - set(events))[:10])

    late = {}  # (class, kind) -> list of lateness
    for r in routes:
        rows = r['guides']
        passes = [g['pass'][1] for g in rows.values() if 'pass' in g]
        first_t = min((v[1] for g in rows.values() for k, v in g.items() if k in ('prenotice', 'imminent', 'pass')), default=0)
        for idx, g in rows.items():
            cls = 'highway' if g['hw'] else 'street'
            for kind, th in (('prenotice', 1000 if g['hw'] else 300), ('imminent', 300 if g['hw'] else 100), ('pass', -20)):
                if kind not in g:
                    continue
                d, t = g[kind]
                crossing = (kind == 'imminent' and 'prenotice' in g) or kind == 'pass' or \
                           (kind == 'prenotice' and t > first_t and not any(t - 2.0 <= p <= t for p in passes))
                if crossing:
                    late.setdefault((cls, kind), []).append(th - d)
        # panel: every guided non-destination maneuver must be opened, and closed/handed over after its pass
        opened = {m for a, m, _ in r['panel'] if a == 'open'}
        guided = {i for i, g in rows.items() if not g['type'].startswith('destination')}
        missing = sorted(guided - opened)
        n_open = sum(1 for a, _, _ in r['panel'] if a == 'open')
        n_close = sum(1 for a, _, _ in r['panel'] if a == 'close')
        # after each open of maneuver m, the next panel event must be after m's pass (or a reroute)
        bad = []
        for i, (a, m, t) in enumerate(r['panel']):
            if a != 'open':
                continue
            nxt = r['panel'][i + 1] if i + 1 < len(r['panel']) else None
            p = rows.get(m, {}).get('pass')
            if nxt and p and nxt[2] + 0.01 < p[1]:
                bad.append((m, nxt))
        print(f'- route [{r["hdr"]}]: guided {len(guided)}, PANEL open {n_open} / close {n_close}, '
              f'guided maneuvers never opened: {missing or "none"}, closed before pass: {bad or "none"}')
    for (cls, kind), v in sorted(late.items()):
        th = {'street': {'prenotice': 300, 'imminent': 100, 'pass': 20}, 'highway': {'prenotice': 1000, 'imminent': 300, 'pass': 20}}[cls][kind]
        if kind == 'pass':
            print(f'- {cls} pass: n={len(v)}, fired {min(v) + 20:.0f}..{max(v) + 20:.0f} m after the point (threshold 20 m)')
        else:
            print(f'- {cls} {kind}: n={len(v)}, threshold {th} m, fired 0..{max(v)} m late (min {min(v)})')
    print()


for p in sys.argv[1:]:
    check(p)
