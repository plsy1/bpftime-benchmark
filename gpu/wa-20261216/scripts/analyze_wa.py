#!/usr/bin/env python3
# analyze_wa.py (RULES-wa.md): per pass, A (run_wl) overhead vs base, ceiling, gains; B (run_wa) added time vs empty.
import glob, json, re, statistics, sys
def wl(pas):
    d = sorted(glob.glob('out/%s-2*/driver.log' % pas))[-1]
    t = open(d).read().split('===== ITEM ')
    v = {}
    for blk in t[1:]:
        m = re.match(r'(\S+) rc=', blk)
        if not m: continue
        item = m.group(1)
        end = blk.split('\n===== ITEM ')[0]
        rc = re.search(r'rc=(\d+) .*client_rc=(\d+).*overrides=(\d+)', blk)
        s = re.search(r'"samples_ts": \[([^\]]*)\]', blk)
        if not rc or not s: continue
        want = '~' in item
        ok = rc.group(1) == '0' and rc.group(2) == '0' and ((int(rc.group(3)) > 0) == want)
        if ok:
            v[item] = statistics.median([float(x) for x in s.group(1).split(',')])
        else:
            print('  INVALID', pas, item)
    return v
def wa(pas):
    d = sorted(glob.glob('out/wa-%s-2*/driver.log' % pas))[-1]
    v = {}
    cur = None
    for line in open(d):
        m = re.match(r'===== UNIT (\S+)#\d+ rc=.* (VALID|INVALID)$', line.strip())
        if m:
            cur = m.group(1) if m.group(2) == 'VALID' else None
            if not cur: print('  INVALID', pas, line.strip()[:80])
            continue
        if cur:
            m = re.search(r'Time consumed\(ms\): ([\d.]+)', line)
            if m: v.setdefault(cur, []).append(float(m.group(1))); cur = None; continue
            m = re.search(r'"samples_ts": \[([^\]]*)\]', line)
            if m: v.setdefault(cur, []).append(statistics.median([float(x) for x in m.group(1).split(',')])); cur = None
    return {k: statistics.mean(x) for k, x in v.items()}, {k: len(x) for k, x in v.items()}
for pas in sys.argv[1:]:
    print('== pass', pas)
    v = wl(pas)
    for w in ('tg', 'pp'):
        b, ba = v.get(w + ':base'), v.get(w + ':base-aa')
        if not b: continue
        res = abs(b - ba) / b * 100
        ov = lambda k: (1 - v[w + ':' + k] / b) * 100
        print(' %s t/s: %s' % (w, '  '.join('%s %.2f' % (k.split(':')[1], x) for k, x in sorted(v.items()) if k.startswith(w + ':'))))
        print(' %s resolution %.3f%%; overhead lat %.2f%%, lat~same %.2f%%, lat~grp %.2f%%, carryonly %.2f%%' % (w, res, ov('lat'), ov('lat~same'), ov('lat~grp'), ov('carryonly')))
        ceil = ov('lat') - ov('carryonly'); gain = ov('lat~same') - ov('lat~grp')
        print(' %s ceiling (lat - carryonly) %.2f pts; gain (same - grp) %.2f pts; same - lat %.2f pts' % (w, ceil, gain, ov('lat~same') - ov('lat')))
    m, n = wa(pas)
    for c in ('ludi', 'tg'):
        e, ea = m.get(c + ':empty'), m.get(c + ':empty-aa')
        if not e: continue
        unit = 'ms' if c == 'ludi' else 't/s'
        print(' %s %s: %s' % (c, unit, '  '.join('%s %.3f(n%d)' % (k.split(':')[1], x, n[k]) for k, x in sorted(m.items()) if k.startswith(c + ':'))))
        if c == 'ludi':
            add = lambda k: m[c + ':' + k] - e
            print(' ludi resolution %.3f ms; added vs empty: mo1531k %.3f, same %.3f, grp %.3f ms; gain same-grp %.3f ms' % (abs(e - ea), add('mo1531k'), add('o1531k-same'), add('o1531k-grp'), add('o1531k-same') - add('o1531k-grp')))
        else:
            drop = lambda k: (1 - m[c + ':' + k] / e) * 100
            print(' tg resolution %.3f%%; drop vs empty: mo1531k %.2f%%, same %.2f%%, grp %.2f%%' % (abs(e - ea) / e * 100, drop('mo1531k'), drop('o1531k-same'), drop('o1531k-grp')))
