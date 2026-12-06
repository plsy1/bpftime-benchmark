#!/usr/bin/env python3
"""12-06 costs: libidc ops (modes 0-3), filter overhead vs system-call rate, system-call-heavy programs. Paired by round."""
import csv, math, statistics as st, sys
from collections import defaultdict
T = {9: 2.262, 8: 2.306, 7: 2.365, 6: 2.447, 5: 2.571, 4: 2.776, 3: 3.182, 2: 4.303}
def ci(v):
    m = st.mean(v); return m, (T.get(len(v) - 1, 2.0) * st.stdev(v) / math.sqrt(len(v)) if len(v) > 1 else float('nan'))
d = defaultdict(dict); fails = defaultdict(int)
for r in csv.DictReader(open(sys.argv[1] if len(sys.argv) > 1 else 'cost2-r10.csv')):
    if r['value'].startswith('FAIL'): fails[r['config']] += 1; continue
    try: d[r['config']][int(r['round'])] = float(r['value'])
    except ValueError: fails[r['config']] += 1
def pair(a, b, f=lambda x, y: x - y):
    rs = sorted(set(d[a]) & set(d[b])); return ci([f(d[a][r], d[b][r]) for r in rs]) if len(rs) > 1 else (float('nan'),) * 2
print('== ops (ns per op, mean ± 95% CI; paired differences)')
for w in ['query', 'getppid', 'setname', 'setresuid', 'fork']:
    row = ' | '.join(f'm{m} {ci(list(d[f"op:m{m}:{w}"].values()))[0]:10.1f}' for m in range(4))
    d10 = pair(f'op:m1:{w}', f'op:m0:{w}'); d30 = pair(f'op:m3:{w}', f'op:m0:{w}'); d31 = pair(f'op:m3:{w}', f'op:m1:{w}')
    print(f'  {w:10s} {row} | m1-m0 {d10[0]:+9.1f} ±{d10[1]:.1f} | m3-m0 {d30[0]:+9.1f} ±{d30[1]:.1f} | m3-m1 {d31[0]:+9.1f} ±{d31[1]:.1f}')
print('\n== rate sweep: ns per iteration (W work + getppid), system calls/s at m0, overhead (paired ratio - 1)')
for W in [0, 25, 100, 400, 1600, 6400]:
    m0 = ci(list(d[f'rate:m0:{W}'].values()))[0]
    o1 = pair(f'rate:m1:{W}', f'rate:m0:{W}', lambda x, y: x / y - 1); o3 = pair(f'rate:m3:{W}', f'rate:m0:{W}', lambda x, y: x / y - 1)
    a1 = pair(f'rate:m1:{W}', f'rate:m0:{W}'); a3 = pair(f'rate:m3:{W}', f'rate:m0:{W}')
    print(f'  W={W:5d}  {m0:8.1f} ns  {1e9 / m0 / 1e6:6.2f} M/s  m1 {100 * o1[0]:+6.2f}% ±{100 * o1[1]:.2f} ({a1[0]:+.1f} ns)  m3 {100 * o3[0]:+6.2f}% ±{100 * o3[1]:.2f} ({a3[0]:+.1f} ns)')
print('\n== programs: seconds (mean), ratio to no preload and to mode 0 (paired); failures')
for a in ['dd', 'find', 'git', 'tar']:
    base = ci(list(d[f'app:mnone:{a}'].values()))[0]
    parts = [f'none {base:.3f}s']
    for m in ['0', '1', '3']:
        k = f'app:m{m}:{a}'
        if not d[k]: parts.append(f'm{m} FAIL {fails[k]}/10'); continue
        rn = pair(k, f'app:mnone:{a}', lambda x, y: x / y); r0 = pair(k, f'app:m0:{a}', lambda x, y: x / y) if m != '0' else (float('nan'),) * 2
        parts.append(f'm{m} {rn[0]:.3f}x ±{rn[1]:.3f}' + (f' (vs m0 {r0[0]:.3f}x ±{r0[1]:.3f})' if m != '0' else '') + (f' fail {fails[k]}' if fails[k] else ''))
    print(f'  {a:5s} ' + ' | '.join(parts))
