#!/usr/bin/env python3
"""Analyse the 12-08 rewrite session (out/<tag>): exactness by mode and case, paired cost differences against mode 0,
start-up, nginx throughput ratios (geometric mean of per-round ratios, t interval) and worker memory."""
import csv, math, re, statistics as st, sys
from collections import defaultdict
D = sys.argv[1]
T95 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228, 19: 2.093}
def tci(xs):
    n = len(xs); m = st.mean(xs)
    if n < 2: return m, float('nan')
    return m, T95.get(n - 1, 2.0) * st.stdev(xs) / math.sqrt(n)
# exactness
res = defaultdict(lambda: defaultdict(set)); rcs = defaultdict(set)
blk = None
for l in open(f'{D}/exact.txt'):
    l = l.rstrip()
    m = re.match(r'== rep (\d) (\w+) mode (\d) (\w+)( SKIP_VFORK)? rc=(\d+)', l)
    if m:
        blk = (m.group(2), int(m.group(3)), m.group(4)); rcs[blk + (bool(m.group(5)),)].add(int(m.group(6))); continue
    m = re.match(r'scen=(\d+) (.*)', l)
    if m and blk: res[blk][int(m.group(1))].add(m.group(2))
print('== exactness (union over 3 repetitions; rc per run kind)')
for who in ('root', 'user'):
    for prog in ('exact4', 'late'):
        scens = sorted({s for (w, md, p), v in res.items() if w == who and p == prog for s in v})
        print(f'-- {who} {prog}: ' + ' '.join(f's{s}' for s in scens))
        for md in range(5):
            v = res[(who, md, prog)]
            print(f'   mode {md}: ' + ' '.join(('ok' if v[s] == {'ok'} else ('-' if not v[s] else '|'.join(sorted(x.replace('WRONG: ', 'W:') for x in v[s])))) for s in scens),
                  ' rc', sorted(rcs[(who, md, prog, False)]), ('skip-vfork rc ' + str(sorted(rcs[(who, md, prog, True)]))) if rcs[(who, md, prog, True)] else '')
# costs
c = defaultdict(dict)
for r in csv.DictReader(open(f'{D}/cost.csv')):
    try: c[r['config']][int(r['round'])] = float(r['value'])
    except ValueError: pass
print('\n== costs (medians; paired difference vs m0 per round, mean +- 95% t)')
for w in ('query', 'getppid', 'setname', 'setresuid', 'fork'):
    base = c.get(f'op:m0:{w}', {})
    line = f'{w:10s} m0 {st.median(base.values()):10.2f}' if base else w
    for m in ('m1', 'm3', 'm4', 'zp'):
        x = c.get(f'op:{m}:{w}', {})
        d = [x[r] - base[r] for r in x if r in base]
        if d: mm, h = tci(d); line += f' | {m} +{mm:.2f}+-{h:.2f}'
    print(line, '(ns per op)')
x = c.get('op:m4:setname', {}); z = c.get('op:zp:setname', {})
d = [x[r] - z[r] for r in x if r in z]
if d: print('hook share of a trapped call: m4 - zp setname %+.2f +- %.2f ns' % tci(d))
x = c.get('op:m4:getppid', {}); z = c.get('op:zp:getppid', {})
d = [x[r] - z[r] for r in x if r in z]
if d: print('hook share of an untrapped call: m4 - zp getppid %+.2f +- %.2f ns' % tci(d))
base = c.get('start:none:true', {})
for m in ('m0', 'm1', 'm3', 'm4'):
    x = c.get(f'start:{m}:true', {}); d = [x[r] - base[r] for r in x if r in base]
    if d: print(f'start /bin/true {m}: median {st.median(x.values())/1000:.2f} ms, vs none %+.2f +- %.2f ms' % tuple(v / 1000 for v in tci(d)))
# nginx
n = defaultdict(dict); mem = defaultdict(list); bad = []
for r in csv.DictReader(open(f'{D}/nginx.csv')):
    try: n[r['config']][int(r['round'])] = float(r['rps'])
    except ValueError: bad.append((r['round'], r['config'])); continue
    mem[r['config']].append((int(r['worker_pd_kb'] or 0), int(r['worker_rss_kb'] or 0), r['page0'], r['seccomp'], int(r['requests'] or 0), float(r['rps'])))
print('\n== nginx (rps median; ratio = geometric mean of per-round ratios, 95% t interval)')
if bad: print('failed runs:', bad)
for a, b in (('m0', 'none'), ('m1', 'none'), ('m4', 'none'), ('m4', 'm1'), ('m4', 'm0'), ('m1', 'm0')):
    l = [math.log(n[a][r] / n[b][r]) for r in n[a] if r in n[b]]
    if l: mm, h = tci(l); print(f'{a}/{b}: {math.exp(mm):.4f} [{math.exp(mm-h):.4f}, {math.exp(mm+h):.4f}] n={len(l)}')
for k, v in mem.items():
    print(f'{k}: rps median {st.median(x[5] for x in v):.0f}; worker Private_Dirty median {st.median(x[0] for x in v)} kB, Rss {st.median(x[1] for x in v)} kB; page0 {sorted({x[2] for x in v})} seccomp {sorted({x[3] for x in v})}; requests/(rps*s) median {st.median(x[4]/x[5] for x in v):.2f}')
