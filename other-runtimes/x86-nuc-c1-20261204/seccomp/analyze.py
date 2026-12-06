#!/usr/bin/env python3
"""seccomp invalidation: cost table (ns, mean ± 95% t-CI) and paired differences; nginx paired ratios."""
import csv, math, statistics as st, collections, sys
T = {9: 2.262, 8: 2.306, 7: 2.365, 6: 2.447, 5: 2.571, 4: 2.776, 3: 3.182, 2: 4.303}
def ci(v): m = st.mean(v); return m, (T[len(v)-1]*st.stdev(v)/math.sqrt(len(v)) if len(v) > 1 else float('nan'))
def load(f, key):
    d = collections.defaultdict(dict)
    for r in csv.DictReader(open(f)):
        try: d[r['config']][int(r['round'])] = float(r[key])
        except (ValueError, TypeError): pass
    return d
c = load('cost-r10.csv', 'ns')
print('cost (ns per op; query = one tid + one uid lookup)')
for w in ['query', 'getppid', 'setname', 'setresuid', 'fork']:
    row = []
    for m in ['m0', 'm1', 'm2']:
        mm, h = ci(list(c[f'{m}:{w}'].values())); row.append(f'{m} {mm:10.2f} ±{h:6.2f}')
    rs = sorted(set(c[f'm1:{w}']) & set(c[f'm0:{w}'])); dv = [c[f'm1:{w}'][r] - c[f'm0:{w}'][r] for r in rs]
    dm, dh = ci(dv); print(f'  {w:10s} ' + ' | '.join(row) + f' | m1-m0 {dm:9.2f} ±{dh:.2f}')
n = load('nginx-r10.csv', 'rps')
print('\nnginx rps (mean ± CI) and paired ratios (GMR, 95% CI)')
for k in ['none', 'mode0', 'seccomp']:
    m, h = ci(list(n[k].values())); print(f'  {k:8s} {m:10.0f} ± {h:.0f}')
for a, b in [('seccomp', 'none'), ('seccomp', 'mode0'), ('mode0', 'none')]:
    rs = sorted(set(n[a]) & set(n[b])); lv = [math.log(n[a][r]/n[b][r]) for r in rs]; m, h = ci(lv)
    print(f'  {a}/{b}: {math.exp(m):.4f} [{math.exp(m-h):.4f}, {math.exp(m+h):.4f}]')
