#!/usr/bin/env python3
"""RULES-ovr.md: the pieces of each map's cost from the override ladders.
usage: analyze_ovr.py CELL DRIVER_LOG... (one driver.log per pass; CELL ludi or tg).
Only VALID units are read. lud: median of the timed region (ms) over the item's processes;
tg: median tokens/s of llama-bench samples 3-5 (one process per item per pass).
A piece = upper rung minus lower rung: ms (lud) or ns per token (tg), ns per thread
execution [computed], and its share of the map's added time; resolution = the A/A pair."""
import json, re, statistics, sys

cell = sys.argv[1]
logs = sys.argv[2:]
THREADS = {'ludi': 176865280, 'tg': 24510464}[cell]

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
            vals.setdefault(cur, []).append(statistics.median(s[2:5]))
    return vals

passes = [read(l) for l in logs]
med = [{k: statistics.median(v) for k, v in p.items()} for p in passes]

def t(i, item):  # time per unit of work: ms per run (lud) or ns per token (tg)
    v = med[i].get(item)
    if v is None:
        return None
    return v if cell == 'ludi' else 1e9 / v

unit = 'ms' if cell == 'ludi' else 'ns/token'
print('== %s items: median per pass (%s; n processes; spread max-min %%)' % (cell, 'ms' if cell == 'ludi' else 'tokens/s'))
for item in sorted(set().union(*[set(p) for p in passes])):
    cells = []
    for p in passes:
        v = p.get(item)
        cells.append('%9.3f (n %2d, %.2f%%)' % (statistics.median(v), len(v), (max(v) - min(v)) / statistics.median(v) * 100) if v else '      -')
    print('  %-16s %s' % (item, ' | '.join(cells)))

res = []
for i in range(len(passes)):
    a, b = t(i, 'empty'), t(i, 'empty-aa')
    res.append(abs(a - b) if a and b else None)
shift = None
if len(passes) == 2 and t(0, 'empty') and t(1, 'empty'):
    shift = abs(t(0, 'empty') - t(1, 'empty'))
print('\n== resolution: A/A |empty - empty-aa| per pass: %s %s; pass shift of empty: %s' % (
    ' / '.join('%.4f' % r if r is not None else '-' for r in res), unit, '%.4f' % shift if shift is not None else '-'))

def piece(label, up, lo, total=None):
    out = []
    for i in range(len(passes)):
        u, l = t(i, up), t(i, lo)
        if u is None or l is None:
            out.append('-')
            continue
        d = u - l
        ns = d * (1e6 if cell == 'ludi' else 1) / THREADS
        s = '%+8.4f %s %+.4f ns/thr' % (d, unit, ns)
        if total:
            tu, tl = t(i, total[0]), t(i, total[1])
            if tu and tl and tu != tl:
                s += ' %5.1f%%' % (d / (tu - tl) * 100)
        if res[i] is not None and abs(d) <= res[i]:
            s += ' (within A/A)'
        out.append(s)
    print('  %-44s %s' % (label, ' | '.join(out)))

def drop(item, zero):
    return ' / '.join('%.2f%%' % ((t(i, item) - t(i, zero)) / t(i, item) * 100) if t(i, item) and t(i, zero) else '-' for i in range(len(passes)))

L = cell == 'ludi'
print('\n== pieces (upper - lower; share of the map\'s added time)')
print('-- gate (framework)')
if L:
    piece('gate: o1531-nop - empty', 'o1531-nop', 'empty')
piece('gate cross-check: mo1531 - o1531-nogate', 'mo1531', 'o1531-nogate')
print('-- 1530 (drop vs empty2: %s)' % drop('mo1530', 'empty2'))
T = ('mo1530', 'empty2')
piece('value in local memory: nogate - empty2', 'o1530-nogate', 'empty2', T)
piece('gates: mo1530 - nogate', 'mo1530', 'o1530-nogate', T)
piece('total: mo1530 - empty2', 'mo1530', 'empty2', T)
print('-- 1531 (drop vs empty: %s)' % drop('mo1531', 'empty'))
T = ('mo1531', 'empty')
if L:
    piece('gate: nop - empty', 'o1531-nop', 'empty', T)
    piece('address + plain load/add/store: ldst - nop', 'o1531-ldst', 'o1531-nop', T)
else:
    piece('gate + address + plain access: ldst - empty', 'o1531-ldst', 'empty', T)
piece('atomic instead of plain access: mo1531 - ldst', 'mo1531', 'o1531-ldst', T)
piece('total: mo1531 - empty', 'mo1531', 'empty', T)
piece('one counter: one - mo1531', 'o1531-one', 'mo1531')
piece('slot per thread index: wide - mo1531', 'o1531-wide', 'mo1531')
print('-- 1533 (drop vs empty: %s)' % drop('mo1533', 'empty'))
T = ('mo1533', 'empty')
if L:
    piece('gate: o1531-nop - empty', 'o1531-nop', 'empty', T)
    piece('hash + directory load: dir - o1531-nop', 'o1533-dir', 'o1531-nop', T)
else:
    piece('gate + hash + directory load: dir - empty', 'o1533-dir', 'empty', T)
piece('row, shard address, atomic: mo1533 - dir', 'mo1533', 'o1533-dir', T)
piece('total: mo1533 - empty', 'mo1533', 'empty', T)
piece('cross-check: mo1533 - mo1531', 'mo1533', 'mo1531')
if 'o1533-dirfix' in set().union(*[set(p) for p in passes]):
    print('-- 1533, addendum 1: the hash apart from the directory load')
    if L:
        piece('directory load and tests: dirfix - o1531-nop', 'o1533-dirfix', 'o1531-nop', T)
    else:
        piece('gate + directory load and tests: dirfix - empty', 'o1533-dirfix', 'empty', T)
    piece('hash: dir - dirfix', 'o1533-dir', 'o1533-dirfix', T)
print('-- 1534 no consumer (drop vs empty: %s)' % drop('mo1534-absent', 'empty'))
T = ('mo1534-absent', 'empty')
if L:
    piece('gate: o1531-nop - empty', 'o1531-nop', 'empty', T)
    piece('frame + record store: nocall - o1531-nop', 'o1534-nocall', 'o1531-nop', T)
else:
    piece('gate + frame + record store: nocall - empty', 'o1534-nocall', 'empty', T)
piece('the call: retnp - nocall', 'o1534-retnp', 'o1534-nocall', T)
piece('emit body without drop counter: nored - retnp', 'o1534-nored', 'o1534-retnp', T)
piece('drop counter (RED): mo1534 - nored', 'mo1534-absent', 'o1534-nored', T)
piece('total: mo1534-absent - empty', 'mo1534-absent', 'empty', T)
if L:
    print('-- 1532 (drop vs empty: %s)' % drop('mo1532', 'empty'))
    T = ('mo1532', 'empty')
    piece('call, key on stack, gate: null - empty', 'o1532-null', 'empty', T)
    piece('load and store, no index: lane - null', 'o1532-lane', 'o1532-null', T)
    piece('index arithmetic, bounds: tidmask - lane', 'o1532-tidmask', 'o1532-lane', T)
    piece('footprint: faithful - tidmask', 'o1532-faithful', 'o1532-tidmask', T)
    piece('type dispatch: mo1532 - faithful', 'mo1532', 'o1532-faithful', T)
    piece('total: mo1532 - empty', 'mo1532', 'empty', T)
    piece('index order: faithful - warpmajor', 'o1532-faithful', 'o1532-warpmajor')
