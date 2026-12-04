#!/usr/bin/env python3
"""Candidate-1 rerun: mean and 95% t-CI per config; paired differences and ratios by round."""
import csv, sys, math, statistics as st, collections
T = {9: 2.262, 8: 2.306, 7: 2.365, 6: 2.447, 5: 2.571, 4: 2.776, 3: 3.182, 2: 4.303}
rows = collections.defaultdict(dict)
for r in csv.DictReader(open(sys.argv[1] if len(sys.argv) > 1 else 'r10.csv')):
    try: rows[r['config']][int(r['round'])] = float(r['ns'])
    except ValueError: pass
def ci(v):
    m = st.mean(v); h = T[len(v)-1]*st.stdev(v)/math.sqrt(len(v)) if len(v) > 1 else float('nan'); return m, h
GHZ = st.mean(rows['freq-ghz-cpu2'].values())
print(f"CPU 2 frequency: {GHZ:.3f} GHz (min {min(rows['freq-ghz-cpu2'].values()):.3f}, max {max(rows['freq-ghz-cpu2'].values()):.3f}); n rounds = {len(rows['freq-ghz-cpu2'])}\n")
print(f"{'config':22s} {'mean ns':>9s} {'±95%':>7s} {'cycles':>8s}")
for k in sorted(rows):
    if k.startswith('freq'): continue
    m, h = ci(list(rows[k].values())); print(f"{k:22s} {m:9.2f} {h:7.2f} {m*GHZ:8.0f}")
def paired(a, b, op):
    rs = sorted(set(rows[a]) & set(rows[b])); v = [op(rows[a][r], rows[b][r]) for r in rs]; return ci(v)
print("\npaired differences (ns), a - b:")
for a, b in [('lttng:vtid','lttng:none'),('lttng:vpid','lttng:none'),('lttng:procname','lttng:none'),('lttng:vuid','lttng:none'),('lttng:all','lttng:none'),
             ('uftrace:record','uftrace:plain'),('uftrace:record-arg','uftrace:record')]:
    m, h = paired(a, b, lambda x, y: x-y); print(f"  {a:20s} - {b:15s} {m:8.2f} ± {h:.2f}")
print("\npaired ratios (geometric mean, 95% CI), a / b:")
for a, b in [(f'gvisor:{m}', f'native:{m}') for m in ['getpid','gettid','getuid','clock','getcpu','leaf']] + \
            [(f'dr:{m}', f'native:{m}') for m in ['getpid','getuid','clock','getcpu','leaf']]:
    m, h = paired(a, b, lambda x, y: math.log(x/y)); print(f"  {a:20s} / {b:18s} {math.exp(m):8.2f}  [{math.exp(m-h):.2f}, {math.exp(m+h):.2f}]")
