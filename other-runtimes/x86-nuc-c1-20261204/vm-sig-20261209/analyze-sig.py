#!/usr/bin/env python3
"""VM signal-read session (12-09): paired ratios (GMR [95% CI], 90% CI for TOST) against Kb1 and between Tern legs."""
import json, math, statistics as st, sys
from collections import defaultdict
T95 = {19: 2.093, 18: 2.101, 17: 2.110, 16: 2.120, 15: 2.131}; T90 = {19: 1.729, 18: 1.734, 17: 1.740, 16: 1.746, 15: 1.753}
d = defaultdict(dict); audit = defaultdict(list)
for l in open(sys.argv[1]).read().splitlines()[1:]:
    r, leg, rps, req, cnt = l.split('|')
    if rps in ('None', ''): continue
    d[leg][int(r)] = float(rps)
    if cnt:
        c = json.loads(cnt); audit[leg].append(((c['read_ev'] + c['write_ev']) / 2 / int(req), c['lost']))
print('rps mean (n)'); [print(f'  {k:10s} {st.mean(v.values()):9.0f} ({len(v)})') for k, v in d.items()]
def ratio(a, b):
    rs = sorted(set(d[a]) & set(d[b])); lv = [math.log(d[a][x] / d[b][x]) for x in rs]
    m, s, n = st.mean(lv), st.stdev(lv) / math.sqrt(len(lv)), len(lv)
    h95, h90 = T95.get(n - 1, 2.1) * s, T90.get(n - 1, 1.75) * s
    du = [(1 / d[a][x] - 1 / d[b][x]) * 1e6 / 2 for x in rs]; dm, dh = st.mean(du), T95.get(n - 1, 2.1) * st.stdev(du) / math.sqrt(n)
    return (f'{a:10s} / {b:9s}: {math.exp(m):.4f} [{math.exp(m - h95):.4f}, {math.exp(m + h95):.4f}]'
            f'  90% [{math.exp(m - h90):.4f}, {math.exp(m + h90):.4f}]  dx {dm:+.3f} ± {dh:.3f} us/event  n={n}')
print('\nagainst the fair kernel (Kb1, endbr64 emulated)')
for a in ['Dall', 'Dallpc', 'DallpcCS', 'DsigpcS', 'DsigpcCSS']: print('  ' + ratio(a, 'Kb1'))
print('\nbetween Tern legs')
for a, b in [('DsigpcS', 'Dall'), ('DsigpcS', 'Dallpc'), ('DsigpcCSS', 'DallpcCS'), ('DsigpcCSS', 'DsigpcS'), ('DallpcCS', 'Dallpc'), ('Dallpc', 'Dall')]:
    print('  ' + ratio(a, b))
print('\naudit: events per request (1.0 = one read + one write), max unreported-loss counter')
for k, v in audit.items(): print(f'  {k:10s} min {min(x for x, _ in v):.5f} max {max(x for x, _ in v):.5f} lost max {max(y for _, y in v)}')
