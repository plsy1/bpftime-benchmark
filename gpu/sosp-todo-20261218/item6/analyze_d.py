#!/usr/bin/env python3
# analyze_d.py (RULES-d.md): throughput lost against the pass's base, per pass
import re, statistics, sys
for p in sys.argv[1:]:
    v = {}
    for line in open('out-%s.log' % p):
        m = re.match(r'== (\S+) rc=\d+ .*"samples_ts": \[([^\]]*)\]', line)
        if m: v[m.group(1)] = statistics.median(float(x) for x in m.group(2).split(','))
    print('== pass', p)
    for w in ('pp', 'tg'):
        b = v[w + ':base']
        print(' %s base %.2f t/s' % (w, b))
        for k in sorted(v):
            if k.startswith(w + ':') and k != w + ':base':
                print('   %-14s %9.2f t/s  lost %6.2f%%' % (k, v[k], (1 - v[k] / b) * 100))
