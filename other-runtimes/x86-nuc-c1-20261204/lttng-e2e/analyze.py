#!/usr/bin/env python3
"""LTTng end-to-end: nginx rps per config (mean ± 95% t-CI), paired ratios (GMR, 95% CI), us per event."""
import csv, math, statistics as st, collections, sys
T = {9: 2.262, 8: 2.306, 7: 2.365, 6: 2.447, 5: 2.571, 4: 2.776, 3: 3.182, 2: 4.303}
def ci(v): m = st.mean(v); return m, (T[len(v)-1]*st.stdev(v)/math.sqrt(len(v)) if len(v) > 1 else float('nan'))
f = sys.argv[1] if len(sys.argv) > 1 else 'r10.csv'
d = collections.defaultdict(dict); modes = collections.defaultdict(set)
for r in csv.DictReader(open(f)):
    d[r['config']][int(r['round'])] = float(r['rps']); modes[r['config']].add(r['idc_mode'])
CF = ['B', 'P0', 'Lown', 'Lcache', 'Lsys', 'Lsec', 'SEC']
print('rps, mean ± 95% CI (n rounds; libidc mode seen in the worker)')
for k in CF: m, h = ci(list(d[k].values())); print(f'  {k:7s} {m:9.0f} ± {h:5.0f}  (n={len(d[k])}; mode {",".join(sorted(modes[k]))})')
EPR = 3  # events per request (SSL_read with data, SSL_read EAGAIN, SSL_write), from the full-trace trial
def ratio(a, b):
    rs = sorted(set(d[a]) & set(d[b])); lv = [math.log(d[a][r]/d[b][r]) for r in rs]; m, h = ci(lv)
    # per-event cost of a over b, from paired request times (single nginx worker: 1/rps s per request)
    du = [(1/d[a][r] - 1/d[b][r]) * 1e6 / EPR for r in rs]; dm, dh = ci(du)
    return f'{a}/{b}: {math.exp(m):.4f} [{math.exp(m-h):.4f}, {math.exp(m+h):.4f}]   {dm*1000:+7.0f} ± {dh*1000:.0f} ns/event'
print('\npaired ratios (GMR [95% CI]) and added time per event')
for a, b in [('P0','B'), ('Lown','B'), ('Lown','P0'), ('Lcache','Lown'), ('Lsys','Lown'), ('Lsec','Lown'),
             ('Lsys','Lcache'), ('Lsec','Lcache'), ('Lsec','Lsys'), ('SEC','B')]:
    print('  ' + ratio(a, b))
