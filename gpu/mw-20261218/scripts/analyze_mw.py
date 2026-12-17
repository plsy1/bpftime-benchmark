#!/usr/bin/env python3
"""analyze_mw.py: medians of out/mw.tsv (RULES-mw.md) per framework, cell, tool, item."""
import collections, os, statistics
D = os.path.dirname(os.path.abspath(__file__))
v = collections.defaultdict(list); bad = collections.Counter()
for l in open(os.path.join(D, 'out', 'mw.tsv')):
    P, fw, c, t, it, r, rc, ms = l.rstrip('\n').split('\t')
    if rc != '0' or not ms:
        bad[(fw, c, t, it)] += 1; continue
    v[(fw, c, t, it)].append((P, float(ms)))
def med(k):
    x = [m for _, m in v.get(k, [])]
    return statistics.median(x) if x else None
def per_pass(k):
    return ' / '.join('%.1f' % statistics.median([m for P, m in v[k] if P == p]) for p in '12' if any(P == p for P, _ in v[k]))
base = {}
for c in ['hots', 'luds', 'hot', 'ludi', 'csg']:
    for k in [('nv', c, 'icx', 'base'), ('nv', c, 'bsx', 'base')]:
        if med(k): base[c] = med(k)
for k in sorted(v):
    fw, c, t, it = k
    m = med(k); b = base.get(c)
    print('%-3s %-5s %-12s %-9s n=%d median %10.1f ms  (passes %s)  over base %+10.1f ms' % (fw, c, t, it, len(v[k]), m, per_pass(k), m - b if b else float('nan')))
for k, n in bad.items(): print('FAILED', k, n)
