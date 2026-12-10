#!/usr/bin/env python3
"""Fair-baseline VM session (12-07): paired ratios (GMR [95% CI]) to Kb1 (batched kernel, endbr64 emulated) and Kb0."""
import json, math, statistics as st, sys
from collections import defaultdict
T = {19: 2.093, 18: 2.101, 17: 2.110, 16: 2.120, 15: 2.131, 14: 2.145, 13: 2.160, 12: 2.179, 11: 2.201, 10: 2.228, 9: 2.262}
def ci(v): m = st.mean(v); return m, T.get(len(v) - 1, 2.0) * st.stdev(v) / math.sqrt(len(v))
d = defaultdict(dict); audit = defaultdict(list)
for l in open(sys.argv[1]).read().splitlines()[1:]:
    r, leg, rps, req, cnt = l.split('|')
    if rps in ('None', ''): continue
    d[leg][int(r)] = float(rps)
    if cnt:
        c = json.loads(cnt); audit[leg].append(((c['read_ev'] + c['write_ev']) / 2 / int(req), c['lost']))
print('rps mean (n)'); [print(f'  {k:9s} {st.mean(v.values()):9.0f} ({len(v)})') for k, v in d.items()]
def ratio(a, b):
    rs = sorted(set(d[a]) & set(d[b])); lv = [math.log(d[a][x] / d[b][x]) for x in rs]; m, h = ci(lv)
    du = [(1 / d[a][x] - 1 / d[b][x]) * 1e6 / 2 for x in rs]; dm, dh = ci(du)
    return f'{a:9s} / {b}: {math.exp(m):.4f} [{math.exp(m - h):.4f}, {math.exp(m + h):.4f}]  dx {dm:+.3f} ± {dh:.3f} us/event  n={len(rs)}'
print('\nagainst the fair kernel (Kb1, endbr64 emulated)')
for a in ["Dall","Dallpc","Olpc","B","Kb0","K1","K0"]: print('  ' + ratio(a, 'Kb1'))
print('\nagainst the VM stock kernel (Kb0; single step ~3x dearer under KVM: not the bare-metal baseline)')
for a in ['Dall', 'Dallpc', 'Kb1', 'K0']: print('  ' + ratio(a, 'Kb0'))
print('\nwake per event, VM'); print('  ' + ratio('K1', 'Kb1')); print('  ' + ratio('K0', 'Kb0')); print('  ' + ratio('Dallpc', 'Dall')); print('  ' + ratio('Olpc', 'Dallpc'))
print('\naudit: events per request (1.0 = one read + one write), max unreported-loss counter')
for k, v in audit.items(): print(f'  {k:9s} min {min(x for x, _ in v):.5f} max {max(x for x, _ in v):.5f} lost max {max(y for _, y in v)}')
