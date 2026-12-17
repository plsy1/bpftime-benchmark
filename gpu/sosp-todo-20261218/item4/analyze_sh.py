#!/usr/bin/env python3
# analyze_sh.py (RULES-sh.md): per pass, lud ms over empty, tg % throughput lost vs empty, lat % vs base.
import sys, statistics
sys.argv_saved = sys.argv; sys.argv = [sys.argv[0]]
exec(open('analyze_wa.py').read().split('for pas in sys.argv[1:]:')[0])
for pas in ('s1', 's2'):
    print('== pass', pas)
    v = wl(pas)
    for w in ('pp', 'tg'):
        b = v[w + ':base']
        print(' lat %s: base %.2f t/s; ' % (w, b) + '  '.join('%s %.2f t/s (%.2f%%)' % (f, v[w + ':lat~' + f], (1 - v[w + ':lat~' + f] / b) * 100) for f in ('same', 'persm', 'one')))
    m, n = wa(pas)
    e = m['ludi:empty']
    for p in ('o1531', 'o1531k'):
        print(' lud %s: empty %.1f ms; ' % (p, e) + '  '.join('%s +%.1f ms' % (f, m['ludi:%s-%s' % (p, f)] - e) for f in ('same', 'persm', 'one')))
    e = m['tg:empty']
    for p in ('o1531', 'o1531k'):
        print(' tg %s: empty %.2f t/s; ' % (p, e) + '  '.join('%s %.2f (%.2f%%)' % (f, m['tg:%s-%s' % (p, f)], (1 - m['tg:%s-%s' % (p, f)] / e) * 100) for f in ('same', 'persm', 'one')))
