"""RULES-rcost.md addendum 3 (2026-12-02): the four prototype maps against their
empty probe, per pass; resolution as rec-current addendum 1 (pass shifts, samples
3-5, the A/A pair empty / empty-aa); ns per thread execution [computed].
usage: python3 -I analyze_mo.py OUTDIR_m1 OUTDIR_m2"""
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


print('\n== differences (drop of the item against its zero point, per pass)')
for cell in ('tg', 'pp'):
    print('-- %s' % cell)
    print('  %-48s %s' % ('framework: empty probe (exit) vs no agent', diff(cell, 'empty', 'base', False)))
    print('  %-48s %s' % ('framework: entry + exit empty vs no agent', diff(cell, 'empty2', 'base', False)))
    print('  %-48s %s' % ('the entry probe (empty2 vs empty)', diff(cell, 'empty2', 'empty')))
    print('  %-48s %s' % ('1530 thread-local, vs entry+exit empty', diff(cell, 'mo1530', 'empty2')))
    for m, l in (('1531', 'sum array'), ('1532', 'device per-thread array'), ('1533', 'device hash, hit')):
        print('  %-48s %s' % ('%s %s, vs empty' % (m, l), diff(cell, 'mo' + m, 'empty')))
