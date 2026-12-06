#!/usr/bin/env python3
"""Namespace test summary: per setting and leg, which fields differ from the kernel's answer in each scenario.
P2 W8b is void (the target renames itself through /proc/<namespace pid>, which the host /proc does not have)."""
import json
from collections import defaultdict
rows = [json.loads(l) for l in open('results/NS-20261206.cmp.jsonl')]
t = defaultdict(dict)
for r in rows: t[(r['setting'], r['leg'], r['side'])][(r['scenario'], r['field'])] = r
F = ('tgid', 'tid', 'uid', 'gid', 'comm')
for key in sorted(t):
    d = t[key]; out = []
    for s in sorted({s for s, _ in d}):
        if key[0] == 'P2' and s == 'W8b': continue
        n = d[(s, 'tgid')]['n']; miss = d[(s, 'tgid')]['missing']
        bad = [f"{f}{'' if d[(s, f)]['wrong'] == n else '(%d/%d)' % (d[(s, f)]['wrong'], n)}" for f in F if d[(s, f)]['wrong']]
        out.append(f"{s}:{'/'.join(bad) or '-'}" + (f"[n={n},missing={miss}]" if miss or not n else ''))
    side = 'syscall truth' if key[2] == 'T' else 'bpftime'
    print(f"{key[0]} {key[1]:52s} {side:13s} " + ' '.join(out))
