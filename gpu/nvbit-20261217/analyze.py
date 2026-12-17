#!/usr/bin/env python3
"""analyze.py: the timed passes of RULES-nvbit.md (gm-out/p<P>-<wl>-<item>.*)"""
import json, os, re, sys
D = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gm-out')
ITEMS = ['base', 'icx-empty', 'icx-orig', 'icx-gm', 'mtx-empty', 'mtx-orig', 'mtx-gm']
def bench(tag):
    t = open(os.path.join(D, tag + '.stdout')).read()
    m = re.search(r'\[\s*\{.*\}\s*\]', t, re.S)
    r = json.loads(m.group(0))[0]
    return r['avg_ts'], r['stddev_ts']
def tool(tag):
    p = os.path.join(D, tag + '.json')
    return json.load(open(p)) if os.path.exists(p) else None
for P in sys.argv[1:] or ['1', '2']:
    for wl in ['tg', 'pp']:
        b, bs = bench('p%s-%s-base' % (P, wl))
        ms_b = 1000 / b
        print('pass %s %s' % (P, wl))
        rows = {}
        for it in ITEMS:
            ts, sd = bench('p%s-%s-%s' % (P, wl, it))
            ms = 1000 / ts
            res = 1000 / (ts - sd) - ms  # one stddev in ms per token
            rows[it] = (ts, ms, res)
            j = tool('p%s-%s-%s' % (P, wl, it))
            extra = ''
            if j:
                extra = ' '.join('%s=%s' % (k, j[k]) for k in ('instructions', 'records', 'checksum', 'drops') if k in j)
            print('  %-10s %8.2f t/s  %+8.3f ms/tok  %5.1f%%  (1sd %.3f ms)  %s' % (
                it, ts, ms - ms_b, 100 * (1 - ts / b), res, extra))
        for a, c in [('icx-gm', 'icx-empty'), ('icx-orig', 'icx-gm'), ('mtx-gm', 'mtx-orig'), ('mtx-gm', 'mtx-empty')]:
            d = rows[a][1] - rows[c][1]
            r = rows[a][2] + rows[c][2]
            print('  %s - %s: %+.3f ms/tok (resolution %.3f)' % (a, c, d, r))
