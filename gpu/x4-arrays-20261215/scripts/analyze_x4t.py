#!/usr/bin/env python3
"""RULES-x4 C6 (A1): per pass and cell, x4 against the control run twice (p1, p1b).
usage: analyze_x4t.py DRIVER_LOG... (one per pass)"""
import re, statistics, sys
def read(log):
    vals, cur, cell, ok = {}, None, None, False
    for l in open(log):
        m = re.match(r'===== UNIT (\S+):(\S+)#(\d+) \(', l)
        if m: cell, cur = m.group(1), m.group(2); continue
        m = re.match(r'===== UNIT (\S+):(\S+)#(\d+) rc=(\d+).* (VALID|INVALID)', l)
        if m:
            ok = m.group(4) == '0' and m.group(5) == 'VALID'
            if not ok: print('  not read: ' + l.strip()[:150])
            continue
        if cur is None or not ok: continue
        m = re.match(r'\s+metric: Time consumed\(ms\): ([\d.]+)', l)
        if m and cell == 'ludi': vals.setdefault((cell, cur), []).append(float(m.group(1)))
        m = re.match(r'\s+"samples_ts": \[(.*)\]', l)
        if m and cell == 'tg':
            s = [float(x) for x in m.group(1).split(',')]
            vals.setdefault((cell, cur), []).append(1e6 / statistics.median(s[2:5] if len(s) >= 5 else s))
    return {k: statistics.median(v) for k, v in vals.items()}
for log in sys.argv[1:]:
    med = read(log)
    print('== %s' % log)
    for cell in ('ludi', 'tg'):
        u = 'ms/run' if cell == 'ludi' else 'us/token'
        for v in ('mo1531', 'mo1532', 'mo1533'):
            x, a, b = (med.get((cell, '%s-%s' % (v, bl))) for bl in ('x4', 'p1', 'p1b'))
            if None in (x, a, b): print('  %s %s: missing' % (cell, v)); continue
            res = abs(a - b); worst = max(a, b); d = x - worst
            print('  %-5s %-7s x4 %10.3f  p1 %10.3f  p1b %10.3f %s | x4 - slower control %+8.3f, resolution %.3f: %s' % (
                cell, v, x, a, b, u, d, res, 'MISS' if d > res else 'holds'))
