#!/usr/bin/env python3
"""HM analysis (PREDICTIONS-HM.md). usage: analyze-hm.py rHM.csv"""
import csv, random, statistics as st, sys, collections
rows = list(csv.DictReader(open(sys.argv[1]))); by = collections.defaultdict(dict)
for r in rows: by[int(r['round'])][r['variant']] = float(r['ns'])
hit = {v: [by[k][v] - by[k]['none'] for k in by if v in by[k] and 'none' in by[k]] for v in ['K0', 'K0p', 'K4p', 'U0', 'U0p']}
med = {v: st.median(x) for v, x in hit.items()}
for v in hit: print(f"{v}: median per hit {med[v]:.1f} ns (min {min(hit[v]):.1f}, max {max(hit[v]):.1f}, n={len(hit[v])})")
random.seed(1); ks = sorted(by)
def boot(a, b):
    xs = []
    for _ in range(10000):
        s = [random.choice(ks) for _ in ks]
        xs.append(st.median(by[k][a] - by[k]['none'] for k in s) / st.median(by[k][b] - by[k]['none'] for k in s))
    xs.sort(); return xs[250], xs[9749]
for a, b in [('K0', 'U0'), ('K4p', 'U0'), ('K0', 'K4p'), ('U0p', 'U0'), ('K0p', 'K0')]:
    lo, hi = boot(a, b); print(f"{a}/{b} = {med[a]/med[b]:.3f} [{lo:.3f}, {hi:.3f}]")
ok = lambda c: 'HOLDS' if c else 'MISS'
print('H1', ok(1300 <= med['K0'] <= 1500)); print('H2', ok(430 <= med['K4p'] <= 530)); print('H3', ok(110 <= med['U0'] <= 200))
print('H4', ok(med['K0'] / med['U0'] >= 7 and med['K4p'] / med['U0'] <= 4)); print('H5', ok(abs(med['U0p'] / med['U0'] - 1) <= 0.15))
print('H6', ok(abs(med['K0p'] / med['K0'] - 1) <= 0.05))
