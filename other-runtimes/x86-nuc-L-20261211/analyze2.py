#!/usr/bin/env python3
"""Session L (12-11): LTTng-UST kernel-context ledger. Paired per-round contrasts in ns per probed call
(3 per request), GMR throughput ratios, preregistered checks L1-L7 (PREREG-L.md), delivery audit."""
import csv, math, statistics as st, collections, sys
T = {9: 2.262, 8: 2.306, 7: 2.365, 6: 2.447, 5: 2.571, 4: 2.776, 3: 3.182, 2: 4.303}
T90 = {9: 1.833, 8: 1.860, 7: 1.895, 6: 1.943, 5: 2.015, 4: 2.132, 3: 2.353, 2: 2.920}
f = sys.argv[1]
d = collections.defaultdict(dict); rows = list(csv.DictReader(open(f)))
for r in rows: d[r['config']][int(r['round'])] = float(r['rps'])
def ci(v, t=T): m = st.mean(v); return m, t[len(v)-1]*st.stdev(v)/math.sqrt(len(v))
def dns(a, b):
    rs = sorted(set(d[a]) & set(d[b])); return [(1/d[a][r] - 1/d[b][r]) * 1e9 / 3 for r in rs]
def gmr(a, b):
    rs = sorted(set(d[a]) & set(d[b])); lv = [math.log(d[a][r]/d[b][r]) for r in rs]; m, h = ci(lv); return math.exp(m), math.exp(m-h), math.exp(m+h)
print('rps mean ± 95% CI'); 
for k in ['B','P0','Lown','Lcache','Lsys','Lsec','SEC','Lgcpu','Lclk','Lpvr','Lrt','Lalla']:
    if d[k]: m, h = ci(list(d[k].values())); print(f'  {k:6s} {m:9.0f} ± {h:5.0f}  n={len(d[k])}')
def show(a, b, tag=''):
    m, h = ci(dns(a, b)); g = gmr(a, b); print(f'  {tag:3s} {a}-{b}: {m:+7.1f} ± {h:5.1f} ns/call   ratio {g[0]:.4f} [{g[1]:.4f}, {g[2]:.4f}]'); return m, h
print('\npreregistered (PREREG-L.md)')
bands = {'L1': ('Lsys','Lcache',350,650), 'L2': ('Lsec','Lcache',30,140), 'L3': ('Lgcpu','Lown',60,180),
         'L4': ('Lclk','Lown',60,200), 'L5': ('Lpvr','Lown',150,400)}
res = {}
for k,(a,b,lo,hi) in bands.items():
    m, h = show(a, b, k); res[k] = m; print(f'      band {lo}..{hi}: {"HOLDS" if lo <= m <= hi else "MISS"}')
# L6 TOST, margin +-1.5% throughput, 90% CI of log ratio
rs = sorted(set(d['Lrt']) & set(d['Lown'])); lv = [math.log(d['Lrt'][r]/d['Lown'][r]) for r in rs]; m, h = ci(lv, T90)
show('Lrt','Lown','L6'); eq = math.log(1-0.015) < m-h and m+h < math.log(1+0.015)
print(f'      90% CI of ratio [{math.exp(m-h):.4f}, {math.exp(m+h):.4f}] within ±1.5%: {"HOLDS (equivalent)" if eq else "MISS"}')
mall, hall = show('Lalla','Lcache','L7'); pred = res['L1'] + res['L3'] + res['L4'] + res['L5']
print(f'      sum L1+L3+L4+L5 = {pred:+.1f}; measured/sum = {mall/pred:.3f}: {"HOLDS" if abs(mall/pred-1) <= 0.20 else "MISS"}')
print('\ndescriptive')
for a,b in [('Lown','P0'),('P0','B'),('Lown','B'),('SEC','B'),('Lcache','Lown'),('Lsec','Lsys')]: show(a,b)
print('\ndelivery audit: events + discarded vs 3 x requests (per run, min / median / max)')
for k in ['Lown','Lcache','Lsys','Lsec','Lgcpu','Lclk','Lpvr','Lrt','Lalla']:
    fr = [(int(r['events'])+int(r['discarded']))/(3*int(r['requests'])) for r in rows if r['config']==k and r['events'] not in ('-','')]
    disc = sum(int(r['discarded']) for r in rows if r['config']==k and r['discarded'] not in ('-',''))
    if fr: print(f'  {k:6s} {min(fr):.4f} / {st.median(fr):.4f} / {max(fr):.4f}   discarded total {disc}')
