#!/usr/bin/env python3
"""s1_coverage.py: which rows of the table, jobs and writer outcomes the runs reach (states in
which an ACT just happened carry the row; the job kinds and the take outcomes are read the same way)."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import s1mc
from collections import Counter
for name, kw in (('w211', dict(writers=(2, 1, 1))), ('exit-111', dict(writers=(1, 1, 1), exit=True)),
                 ('stale-111', dict(writers=(1, 1, 1), hint='stale')), ('fail-111', dict(writers=(1, 1, 1), scan_fail=True)),
                 ('absent-q2-21', dict(writers=(2, 1), consumer='absent', QE=2))):
    m = s1mc.build(**kw)
    r = s1mc.search(m, liveness=False)
    rows, jobs, phases = Counter(), Counter(), Counter()
    clamp = closed_att = over = 0
    for s in r['states_list']:
        rd, rs = s[5], s[2]
        phases[rd[0]] += 1
        if rd[0] in ('S', 'C') and rd[4]:
            rows[s1mc.ROWS[rd[4]]] += 1
            jobs[('NONE', 'FIRST', 'RESCAN')[rs[10]]] += 1
        over = max(over, rs[13]); closed_att = max(closed_att, rs[14])
    print('%-14s states %d rows %s jobs %s phases %s max over %d max closed_cur %d' % (
        name, r['states'], dict(sorted(rows.items())), dict(jobs), dict(phases), over, closed_att))
