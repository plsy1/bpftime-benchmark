#!/usr/bin/env python3
"""check_sums.py OUTDIR...  (mbench, 2026-12-03): for 1531-1533 runs, the values' sum and
failed lookups from the loader's dump line in server.log ("map m type 153x: sum N, nonzero
words W, failed lookups F"), against the cell's 1534 ATTEMPTS (the probe's executions)."""
import collections, glob, json, os, re, sys
att = collections.defaultdict(set); sums = collections.defaultdict(list)
for p in sys.argv[1:]:
    tag = os.path.basename(p.rstrip('/'))
    for d in glob.glob(p + '/run-*'):
        m = re.match(r'([a-z0-9]+)-(.+)-(\d+)$', os.path.basename(d)[4:])
        cell, var = m.group(1), m.group(2)
        # the first fsel configuration's passes (set aside)
        key = cell + ('-old' if cell == 'fsel' and ('063925' in tag or '083437' in tag) else '')
        rd = os.path.realpath(d)
        if var == 'mo1534':
            att[key].add(json.load(open(rd + '/rec.json'))['status']['ATTEMPTS'])
        if var in ('mo1531', 'mo1532', 'mo1533'):
            s = open(rd + '/server.log', errors='replace').read()
            mm = re.search(r'type (153\d): sum (\d+), nonzero words (\d+), failed lookups (\d+)', s)
            sums[(key, var)].append(mm.groups() if mm else None)
for (c, v), rows in sorted(sums.items()):
    ok = [r for r in rows if r]
    vals = sorted(set(int(r[1]) for r in ok)); fl = sorted(set(int(r[3]) for r in ok))
    print('%-9s %-7s runs %2d sums %s failed lookups %s  1534 attempts %s  %s' % (
        c, v, len(rows), vals, fl, sorted(att.get(c, [])),
        'equal' if vals == sorted(att.get(c, [])) else 'DIFFERENT'))
