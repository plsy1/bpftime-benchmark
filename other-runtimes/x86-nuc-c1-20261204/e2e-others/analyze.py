#!/usr/bin/env python3
"""End-to-end tax for DynamoRIO, uftrace, gVisor in nginx (12-07): rps per config, paired ratios, added time per call."""
import csv, math, statistics as st, sys
from collections import defaultdict
T = {9: 2.262, 8: 2.306, 7: 2.365, 6: 2.447, 5: 2.571, 4: 2.776, 3: 3.182, 2: 4.303}
def ci(v): m = st.mean(v); return m, (T[len(v) - 1] * st.stdev(v) / math.sqrt(len(v)) if len(v) > 1 else float('nan'))
d = defaultdict(dict)
for r in csv.DictReader(open(sys.argv[1] if len(sys.argv) > 1 else 'r10.csv')):
    try: d[r['config']][int(r['round'])] = float(r['rps'])
    except ValueError: pass
print('rps, mean ± 95% CI (n)')
for k in ['B', 'D0', 'Dn', 'Dd', 'Ds', 'U0', 'U1', 'Bn', 'G']:
    m, h = ci(list(d[k].values())); print(f'  {k:3s} {m:9.0f} ± {h:5.0f} (n={len(d[k])})')
CPR = 3  # probed SSL calls per request (SSL_read with data, SSL_read EAGAIN, SSL_write)
def ratio(a, b, per=CPR):
    rs = sorted(set(d[a]) & set(d[b])); lv = [math.log(d[a][r] / d[b][r]) for r in rs]; m, h = ci(lv)
    du = [(1 / d[a][r] - 1 / d[b][r]) * 1e9 / per for r in rs]; dm, dh = ci(du)
    return f'{a}/{b}: {math.exp(m):.4f} [{math.exp(m - h):.4f}, {math.exp(m + h):.4f}]   {dm:+8.0f} ± {dh:.0f} ns per {"call" if per == CPR else "request"}'
print('\npaired ratios (GMR [95% CI]) and added time')
for a, b in [('D0', 'B'), ('Dn', 'D0'), ('Dd', 'Dn'), ('Ds', 'Dd'), ('Ds', 'Dn'), ('U0', 'B'), ('U1', 'U0')]:
    print('  ' + ratio(a, b))
print('  ' + ratio('G', 'Bn', per=1))
