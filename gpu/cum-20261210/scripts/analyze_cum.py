#!/usr/bin/env python3
"""RULES-cum.md: each map's cost on the plan-start build (p0) and the current build (s10).
usage: analyze_cum.py CELL DRIVER_LOG... (one driver.log per pass; CELL ludi or tg).
Only VALID units are read. lud: median of the timed region (ms) over the item's processes;
tg: median tokens/s of llama-bench samples 3-5 (one process per item per pass).
cost = (t(map) - t(zero)) / t(map) with t = ms per run (lud) or ns per token (tg), zero = the
same build's empty (empty2 for 1530); resolution per build = |empty - empty-aa|."""
import re, statistics, sys

cell = sys.argv[1]
logs = sys.argv[2:]
BUILDS = ('p0', 's10')
MAPS = ('mo1530l', 'mo1530', 'mo1531', 'mo1532', 'mo1533', 'mo1534-absent')

def read(log):
    vals, cur, ok = {}, None, False
    for l in open(log):
        m = re.match(r'===== UNIT (\S+):(\S+)#(\d+) \(', l)
        if m:
            cur = m.group(2) if m.group(1) == cell else None
            continue
        m = re.match(r'===== UNIT (\S+):(\S+)#(\d+) rc=(\d+).* (VALID|INVALID)', l)
        if m:
            ok = m.group(1) == cell and m.group(4) == '0' and m.group(5) == 'VALID'
            if m.group(1) == cell and not ok:
                print('  not read: %s' % l.strip()[:160])
            continue
        if cur is None or not ok:
            continue
        m = re.match(r'\s+metric: Time consumed\(ms\): ([\d.]+)', l)
        if m and cell == 'ludi':
            vals.setdefault(cur, []).append(float(m.group(1)))
        m = re.match(r'\s+"samples_ts": \[(.*)\]', l)
        if m and cell == 'tg':
            s = [float(x) for x in m.group(1).split(',')]
            vals.setdefault(cur, []).append(statistics.median(s[2:5] if len(s) >= 5 else s))
    return vals

passes = [read(l) for l in logs]
med = [{k: statistics.median(v) for k, v in p.items()} for p in passes]
P = range(len(passes))

def t(i, item):  # ms per run (lud) or µs per token (tg)
    v = med[i].get(item)
    if v is None:
        return None
    return v if cell == 'ludi' else 1e6 / v

U = 'ms/run' if cell == 'ludi' else 'us/token'
print('== %s: median per pass (%s; n; spread max-min %%)' % (cell, 'ms' if cell == 'ludi' else 'tokens/s'))
for item in sorted(set().union(*[set(p) for p in passes])):
    cells = []
    for p in passes:
        v = p.get(item)
        cells.append('%9.3f (n %2d, %.2f%%)' % (statistics.median(v), len(v), (max(v) - min(v)) / statistics.median(v) * 100) if v else '      -')
    print('  %-22s %s' % (item, ' | '.join(cells)))

res = {}
for b in BUILDS:
    res[b] = []
    for i in P:
        a, c = t(i, 'empty-' + b), t(i, 'empty-aa-' + b)
        res[b].append(abs(a - c) if a is not None and c is not None else None)
    print('\n== resolution %s: |empty - empty-aa| per pass: %s %s' % (
        b, ' / '.join('%.4f' % r if r is not None else '-' for r in res[b]), U))

def fmt(x, f='%.3f'):
    return f % x if x is not None else '-'

print('\n== framework: empty-s10 - empty-p0 per pass: %s %s' % (' / '.join(
    fmt(t(i, 'empty-s10') - t(i, 'empty-p0'), '%+.3f') if t(i, 'empty-s10') and t(i, 'empty-p0') else '-' for i in P), U))
print('   empty2-s10 - empty2-p0 per pass: %s %s' % (' / '.join(
    fmt(t(i, 'empty2-s10') - t(i, 'empty2-p0'), '%+.3f') if t(i, 'empty2-s10') and t(i, 'empty2-p0') else '-' for i in P), U))

print('\n== cost per map: added %s against the same build\'s zero, then throughput lost; per pass' % U)
for m in MAPS:
    z = 'empty2' if m in ('mo1530', 'mo1530l') else 'empty'
    line = []
    add = {}
    for b in BUILDS:
        parts = []
        add[b] = []
        for i in P:
            u, l = t(i, '%s-%s' % (m, b)), t(i, '%s-%s' % (z, b))
            if u is None or l is None:
                parts.append('-'); add[b].append(None); continue
            d = u - l
            add[b].append(d)
            s = '%+.3f (%.2f%%)' % (d, d / u * 100)
            if res[b][i] is not None and abs(d) <= res[b][i]:
                s += ' w/in'
            parts.append(s)
        line.append('%s %s' % (b, ' / '.join(parts)))
    gains = []
    for i in P:
        a, c = add['p0'][i], add['s10'][i]
        if a is None or c is None:
            gains.append('-'); continue
        g = a - c
        r = (res['p0'][i] or 0) + (res['s10'][i] or 0)
        gains.append('%+.3f%s' % (g, '' if abs(g) > r else ' (w/in %.3f)' % r))
    print('  %-14s %s | gain %s' % (m, ' || '.join(line), ' / '.join(gains)))
