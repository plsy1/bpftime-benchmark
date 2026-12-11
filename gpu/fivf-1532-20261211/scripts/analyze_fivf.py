#!/usr/bin/env python3
"""RULES-fivf.md amendment A1: medians per item and pass from run_fivf.sh's log, resolution per
build and pass (largest of |empty - empty-aa| and empty's max-min), and the comparisons named in A1.
usage: analyze_fivf.py LOG"""
import re, statistics, sys
units = {}  # (pass, item) -> [ms]
bad = []
cur = None
lines = open(sys.argv[1]).read().split('\n')
for i, l in enumerate(lines):
    m = re.match(r'acc pass (\S+) \d', l)
    if m:
        cur = m.group(1); continue
    m = re.match(r'===== UNIT (\S+)#\d+ rc=.* overrides=(\d+) .* (VALID|INVALID)$', l)
    if m:
        item, nov, val = m.groups()
        want = 1 if 'gateoff' in item else 0
        ms = None
        for l2 in lines[i + 1:i + 6]:
            mm = re.search(r'MB-METRIC ms=([\d.]+)', l2)
            if mm:
                ms = float(mm.group(1)); break
        if val != 'VALID' or int(nov) != want or ms is None:
            bad.append((cur, item, val, nov, ms)); continue
        units.setdefault((cur, item.split(':')[1]), []).append(ms)
print('units valid %d, rejected %d %s' % (sum(len(v) for v in units.values()), len(bad), bad))
passes = sorted(set(p for p, _ in units))
med = {k: statistics.median(v) for k, v in units.items()}
print('\nmedian ms per run (n, min-max)')
for b in ('p0', 's10'):
    for v in ('empty', 'empty-aa', 'mo1532', 'gateoff'):
        it = '%s-%s' % (v, b)
        print('  %-14s' % it + ' | '.join('%9.3f (%d, %.2f-%.2f)' % (med[(p, it)], len(units[(p, it)]), min(units[(p, it)]), max(units[(p, it)])) for p in passes))
res = {}
for p in passes:
    for b in ('p0', 's10'):
        e = units[(p, 'empty-%s' % b)]
        res[(p, b)] = max(abs(med[(p, 'empty-%s' % b)] - med[(p, 'empty-aa-%s' % b)]), max(e) - min(e))
print('\nresolution ms: ' + '  '.join('%s %s %.3f' % (p, b, res[(p, b)]) for p in passes for b in ('p0', 's10')))
def cmp(a, b, label):
    ba, bb = a.split('-')[-1], b.split('-')[-1]
    d = [med[(p, a)] - med[(p, b)] for p in passes]
    r = [res[(p, ba)] + res[(p, bb)] for p in passes]
    beyond = [abs(x) > y for x, y in zip(d, r)]
    verdict = 'beyond in both passes' if all(beyond) else ('beyond in one pass' if any(beyond) else 'within')
    print('  %-46s %s   (resolution sums %s)  %s' % (label, ' / '.join('%+.2f ms' % x for x in d), ' / '.join('%.2f' % x for x in r), verdict))
print('\ncomparisons (A1), per pass:')
cmp('gateoff-p0', 'empty-p0', 'gateoff-p0 - empty-p0 (main body, p0 form)')
cmp('gateoff-s10', 'empty-s10', 'gateoff-s10 - empty-s10 (main body, s10 form)')
cmp('mo1532-p0', 'gateoff-p0', 'mo1532-p0 - gateoff-p0 (probe itself, p0)')
cmp('mo1532-s10', 'gateoff-s10', 'mo1532-s10 - gateoff-s10 (probe itself, s10)')
cmp('mo1532-p0', 'empty-p0', 'mo1532-p0 - empty-p0 (cost as acc measured)')
cmp('mo1532-s10', 'empty-s10', 'mo1532-s10 - empty-s10 (cost as acc measured)')
cmp('mo1532-s10', 'mo1532-p0', 'mo1532-s10 - mo1532-p0 (acc finding)')
cmp('empty-s10', 'empty-p0', 'empty-s10 - empty-p0')
d = [(med[(p, 'mo1532-s10')] - med[(p, 'gateoff-s10')]) - (med[(p, 'mo1532-p0')] - med[(p, 'gateoff-p0')]) for p in passes]
print('  probe itself, s10 minus p0: %s ms' % ' / '.join('%+.2f' % x for x in d))
# Count check (A1 validity inherits acc-20261211's): every mo1532 unit's 1532 sum must equal
# 54,525,952 attempts; every gateoff unit's must be 0 (the probe never ran).
lines_all = open(sys.argv[1]).read().split('\n')
sums = {}
for i, l in enumerate(lines_all):
    m = re.match(r'===== UNIT fivf:(\S+?)#\d+ rc=', l)
    if not m or not re.search('mo1532|gateoff', m.group(1)):
        continue
    s = None
    for l2 in lines_all[i + 1:i + 8]:
        mm = re.search(r'type 1532: sum (\d+)', l2)
        if mm:
            s = int(mm.group(1)); break
        if l2.startswith('===== UNIT'):
            break
    sums.setdefault(m.group(1), []).append(s)
print('\n1532 sums per unit (want: mo1532 54525952, gateoff 0)')
for it in sorted(sums):
    want = 0 if it.startswith('gateoff') else 54525952
    ok = all(x == want for x in sums[it])
    print('  %-12s units %2d  sums %s  %s' % (it, len(sums[it]), sorted(set(sums[it]), key=str), 'OK' if ok else 'MISMATCH'))
