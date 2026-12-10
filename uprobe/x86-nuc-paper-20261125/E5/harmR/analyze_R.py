#!/usr/bin/env python3
"""E5-harm R analysis: per workload x leg x comm group, sums over runs: truth, pairs, wrong-ID (tgid/tid/uid/gid)."""
import json, sys, collections
RUNC = {'runc', 'runc:[0:PARENT]', 'runc:[1:CHILD]', 'runc:[2:INIT]', 'memfd:runc_clon', 'exe'}
agg = collections.defaultdict(lambda: collections.Counter())
env = collections.defaultdict(set); ok = collections.Counter()
for l in open(sys.argv[1]):
    r = json.loads(l)
    if r.get('kind') == 'item':
        ok[(r['workload'], r['leg'], r.get('ok'))] += 1
        if r['workload'] == 'R': env[r['leg']].add(r.get('workload_info', {}).get('init_env_has_ld_preload'))
    if r.get('kind') != 'byproc':
        continue
    w = r['workload']
    g = ('runc' if r['comm'] in RUNC else 'driver') if w == 'R' else ('launcher' if r['comm'] == 'gospawn' else ('echo' if r['comm'] == 'echo' else 'other'))
    m = r.get('mismatch', {})
    k = (w, r['leg'], g, r['probe_kind'])
    agg[k]['truth'] += r['truth']; agg[k]['pairs'] += r['pairs']
    agg[k]['idwrong'] += max(m.get(f, 0) for f in ('tgid', 'tid', 'uid', 'gid'))
print('items:', dict(ok)); print('runc init env has LD_PRELOAD, by leg:', {k: sorted(v) for k, v in env.items()})
for k in sorted(agg):
    c = agg[k]; print(*k, f"truth {c['truth']} pairs {c['pairs']} idwrong>= {c['idwrong']}")
