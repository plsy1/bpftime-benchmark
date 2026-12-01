"""RULES-rcost.md addendum 1: each item against the empty probe, chained through
none (c1/c2 item / none) x (c3/c4 none / empty), pass i with pass i+2.
usage: python3 -I summary_rc.py"""
import glob, re, statistics, os
def med(od, item):
    p = os.path.join(od, 'run-' + item.replace(':', '-'), 'client.log')
    m = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', open(p).read())
    return statistics.median(float(x) for x in m[-1].split(','))
P = {k: sorted(glob.glob('out/%s-*' % k))[-1] for k in ('c1', 'c2', 'c3', 'c4', 'c5', 'c6')}
ATT = {('tg', 't'): 24510464, ('tg', 'w'): 765952, ('pp', 't'): 22528, ('pp', 'w'): 704}
print('item against the empty probe (throughput drop %, two pass pairs); ns per attempt [computed]')
for cell in ('tg', 'pp'):
    for r in ('t', 'w'):
        for b in ('none', 'ret', 'drop', 'kept1', 'kept8'):
            v, ns = [], []
            for a, z in (('c1', 'c3'), ('c2', 'c4')):
                ratio = med(P[a], '%s:%s-%s' % (cell, b, r)) / med(P[a], '%s:none-%s' % (cell, r)) * med(P[z], '%s:none-%s' % (cell, r)) / med(P[z], '%s:empty' % cell)
                v.append(100 * (1 - ratio))
                te = med(P[z], '%s:empty' % cell)
                ns.append((1 / (te * ratio) - 1 / te) / ATT[(cell, r)] * 1e9)
            print('  %s-%s %-6s %6.2f / %6.2f %%   %8.4f / %8.4f ns' % (cell, r, b, v[0], v[1], ns[0], ns[1]))
