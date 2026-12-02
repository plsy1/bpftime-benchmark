"""RULES-rcost.md addendum 4 (2026-12-02): the parts of 1532's cost, each against
the next item, per pass; resolution as rec-current addendum 1 (pass shifts, samples
3-5, the A/A pair empty / empty-aa); ns per thread execution [computed].
usage: python3 -I analyze_1532.py OUTDIR_p1 OUTDIR_p2"""
import os, re, statistics, sys

ATT = {'tg': 24510464, 'pp': 22528}  # thread executions of the probed kernel per token
passes = sys.argv[1:]


def samp(od, item):
    p = os.path.join(od, 'run-' + item.replace(':', '-'), 'client.log')
    if not os.path.exists(p):
        return None
    m = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', open(p).read())
    return [float(x) for x in m[-1].split(',')] if m else None


D = {}
for i, od in enumerate(passes):
    for d in os.listdir(od):
        if d.startswith('run-'):
            item = d[4:].replace('-', ':', 1)
            s = samp(od, item)
            if s:
                D.setdefault(item, {})[i] = s
med = lambda it, i: statistics.median(D[it][i])
tail = lambda it, i: 100 * (max(D[it][i][2:5]) - min(D[it][i][2:5])) / med(it, i)

print('== items: median tokens/s per pass [samples 3-5 max-min %]')
for it in sorted(D):
    print('  %-12s %s' % (it, '  |  '.join('%.2f [%.2f%%]' % (med(it, i), tail(it, i)) for i in sorted(D[it]))))


def diff(cell, a, z, ns=True):
    A, Z = cell + ':' + a, cell + ':' + z
    dr = [100 * (1 - med(A, i) / med(Z, i)) for i in range(len(passes))]
    nsv = [(1 / med(A, i) - 1 / med(Z, i)) / ATT[cell] * 1e9 for i in range(len(passes))]
    res = [tail(A, i) for i in range(len(passes))] + [tail(Z, i) for i in range(len(passes))]
    res += [100 * abs(med(A, 0) - med(A, 1)) / med(A, 0), 100 * abs(med(Z, 0) - med(Z, 1)) / med(Z, 0)]
    aa = cell + ':empty-aa', cell + ':empty'
    res += [100 * abs(med(aa[0], i) - med(aa[1], i)) / med(aa[1], i) for i in range(len(passes))]
    r = max(res)
    w = ', WITHIN' if all(abs(x) <= r for x in dr) else ''
    return '%s %%  (res %.2f%%%s)%s' % (' / '.join('%.2f' % x for x in dr), r, w,
                                         ('; ' + ' / '.join('%.4f' % x for x in nsv) + ' ns/thread') if ns else '')


print('\n== differences (drop of the first item against the second, per pass; resolution; ns per thread execution [computed])')
ROWS = [
    ('as built, against the empty probe', 'mo1532', 'empty'),
    ('1531 (reference), against the empty probe', 'mo1531', 'empty'),
    ('the type dispatch (as built - faithful)', 'mo1532', 'o-faithful'),
    ('the footprint (faithful - tidmask)', 'o-faithful', 'o-tidmask'),
    ('the remainder instead of the mask (tidmod - tidmask)', 'o-tidmod', 'o-tidmask'),
    ('index arithmetic, bounds, slot per thread in cache (tidmask - lane)', 'o-tidmask', 'o-lane'),
    ('the load and store alone (lane - null)', 'o-lane', 'o-null'),
    ('the call alone (null - empty)', 'o-null', 'empty'),
    ('warp-adjacent index against the current one (faithful - warpmajor)', 'o-faithful', 'o-warpmajor'),
    ('warp-adjacent index, against the empty probe', 'o-warpmajor', 'empty'),
    ('faithful, against the empty probe', 'o-faithful', 'empty'),
]
for cell in ('tg', 'pp'):
    print('-- %s' % cell)
    for label, a, z in ROWS:
        print('  %-68s %s' % (label, diff(cell, a, z)))
