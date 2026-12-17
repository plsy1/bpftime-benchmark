#!/usr/bin/env python3
"""analyze_bsx.py: the timed passes of RULES-bsx.md (gm-out/b<P>-<cell>-<item>.*)"""
import json, os, re
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gm-out')
ITEMS = ['base', 'empty', 'ns', 'orig', 'gm', 'gmw']
def bench(tag):
    t = open(os.path.join(D, tag + '.stdout')).read()
    r = json.loads(re.search(r'\[\s*\{.*\}\s*\]', t, re.S).group(0))[0]
    return r['avg_ts'], r['stddev_ts']
def tool(tag):
    p = os.path.join(D, tag + '.json')
    return json.loads(open(p).readline()) if os.path.exists(p) else None
for c in ['mmvq', 'rope']:
    print(c)
    print('  %-6s %18s %24s %22s %12s %s' % ('item', 't/s (p1 / p2)', 'ms/token over base', 'storage over ns', '1sd ms', 'records/drops'))
    for it in ITEMS:
        v = []
        for P in '12':
            ts, sd = bench('b%s-%s-%s' % (P, c, it)); bts, _ = bench('b%s-%s-base' % (P, c)); nts, _ = bench('b%s-%s-ns' % (P, c))
            v.append((ts, 1000/ts - 1000/bts, 1000/ts - 1000/nts, 1000/(ts-sd) - 1000/ts, tool('b%s-%s-%s' % (P, c, it))))
        j = v[0][4]
        print('  %-6s %8.2f / %6.2f %11.3f / %9.3f %10.3f / %8.3f %5.3f/%5.3f %s' % (it, v[0][0], v[1][0], v[0][1], v[1][1], v[0][2], v[1][2], v[0][3], v[1][3],
              ('%s / %s' % (j['records'], j['drops'])) if j and it in ('orig', 'gm', 'gmw') else ''))
