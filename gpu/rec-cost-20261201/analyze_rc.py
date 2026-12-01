"""RULES-rcost.md (2026-12-01): drops against the zero point of each difference,
per pass, with the resolution of addendum 1 of rec-current; ns per attempt [computed].
usage: python3 -I analyze_rc.py OUTDIR_PASS1 OUTDIR_PASS2"""
import json, os, re, statistics, sys

ATT = {  # attempts per token (rec-current-20261128, RULES-rcost.md)
    ('tg', 't'): 24510464, ('tg', 'w'): 765952,
    ('pp', 't'): 22528, ('pp', 'w'): 704,
}


def samples(outdir, item):
    p = os.path.join(outdir, 'run-' + item.replace(':', '-'), 'client.log')
    if not os.path.exists(p):
        return None
    m = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', open(p).read())
    if not m:
        return None
    return [float(x) for x in m[-1].split(',')]


def overrides(outdir, item):
    p = os.path.join(outdir, 'run-' + item.replace(':', '-'), 'client.log')
    return open(p).read().count('PTX override') if os.path.exists(p) else -1


passes = sys.argv[1:]
data = {}
for i, od in enumerate(passes):
    for d in os.listdir(od):
        if d.startswith('run-'):
            item = d[4:].replace('-', ':', 1)
            s = samples(od, item)
            if s:
                data.setdefault(item, {})[i] = s

print('== items: median tokens/s per pass [samples 3-5 max-min %] (overrides applied)')
for item in sorted(data):
    row = []
    for i in range(len(passes)):
        s = data[item].get(i)
        if not s:
            row.append('missing')
            continue
        tail = s[2:5] or s
        row.append('%.2f [%.2f%%] (%d)' % (statistics.median(s), 100 * (max(tail) - min(tail)) / statistics.median(s), overrides(passes[i], item)))
    print('  %-14s %s' % (item, '  |  '.join(row)))


def med(item, i):
    return statistics.median(data[item][i])


def tailspread(item, i):
    t = data[item][i][2:5] or data[item][i]
    return 100 * (max(t) - min(t)) / statistics.median(data[item][i])


def diff(cell, a, z, rate=None):
    A, Z = '%s:%s' % (cell, a), '%s:%s' % (cell, z)
    if A not in data or Z not in data:
        return None
    drops, nss = [], []
    for i in range(len(passes)):
        if i not in data[A] or i not in data[Z]:
            continue
        ta, tz = med(A, i), med(Z, i)
        drops.append(100 * (1 - ta / tz))
        if rate:
            nss.append((1 / ta - 1 / tz) / ATT[(cell, rate)] * 1e9)
    res = [tailspread(A, i) for i in data[A]] + [tailspread(Z, i) for i in data[Z]]
    if len(passes) > 1 and all(i in data[A] for i in range(2)) and all(i in data[Z] for i in range(2)):
        res += [100 * abs(med(A, 0) - med(A, 1)) / med(A, 0), 100 * abs(med(Z, 0) - med(Z, 1)) / med(Z, 0)]
    aa = '%s:empty-aa' % cell, '%s:empty' % cell
    if aa[0] in data and aa[1] in data:
        res += [100 * abs(med(aa[0], i) - med(aa[1], i)) / med(aa[1], i) for i in range(len(passes)) if i in data[aa[0]] and i in data[aa[1]]]
    return drops, nss, max(res) if res else float('nan')


print('\n== differences: drop of the item against its zero point, per pass; resolution; ns per attempt [computed]')
ROWS = [('F1 agent loaded, no probe on llama kernels', 'agent', 'base', None),
        ('F2 empty probe (framework, L0)', 'empty', 'base', None)]
for r in ('t', 'w'):
    ROWS += [
        ('T  tool side (lane read%s, record built) [%s]' % (', lane test' if r == 'w' else '', r), 'none-' + r, 'empty', r),
        ('C  the call alone [%s]' % r, 'ret-' + r, 'none-' + r, r),
        ('D  dropped attempt, without the call [%s]' % r, 'drop-' + r, 'ret-' + r, r),
        ('K1 kept record, one word, without the call [%s]' % r, 'kept1-' + r, 'ret-' + r, r),
        ('K8 kept record, 8 SM words, without the call [%s]' % r, 'kept8-' + r, 'ret-' + r, r),
        ('D+C dropped attempt with the call, vs empty probe [%s]' % r, 'drop-' + r, 'empty', None),
        ('K1+C kept, one word, with the call, vs empty probe [%s]' % r, 'kept1-' + r, 'empty', None),
        ('K8+C kept, 8 words, with the call, vs empty probe [%s]' % r, 'kept8-' + r, 'empty', None),
        ('map vs record built (drop - none) [%s]' % r, 'drop-' + r, 'none-' + r, r),
        ('map vs record built (kept1 - none) [%s]' % r, 'kept1-' + r, 'none-' + r, r),
        ('map vs record built (kept8 - none) [%s]' % r, 'kept8-' + r, 'none-' + r, r),
    ]
ROWS += [
    ('L4 I  idle passes every 2 ms (fixed cost)', 'l4-idle-2000', 'empty', None),
    ('L4    refill stand-in alone, 2 ms (not charged)', 'l4-refill-2000', 'empty', None),
    ('L4 R  reader moving 32,768 records every 2 ms', 'l4-full-2000', 'l4-refill-2000', None),
    ('L4    refill stand-in alone, 5 ms (not charged)', 'l4-refill-5000', 'empty', None),
    ('L4 R  reader moving 32,768 records every 5 ms', 'l4-full-5000', 'l4-refill-5000', None),
    ('L4    full, 2 ms, against the empty probe', 'l4-full-2000', 'empty', None),
]
for r in ('t', 'w'):
    ROWS += [
        ('A  kept1, add relaxed (kept1a - ret) [%s]' % r, 'kept1a-' + r, 'ret-' + r, r),
        ('A  kept1, commit relaxed (kept1c - ret) [%s]' % r, 'kept1c-' + r, 'ret-' + r, r),
        ('A  kept1, both relaxed (kept1n - ret) [%s]' % r, 'kept1n-' + r, 'ret-' + r, r),
        ('A  acq_rel add over relaxed add (kept1 - kept1a) [%s]' % r, 'kept1-' + r, 'kept1a-' + r, r),
        ('A  release commit over relaxed (kept1 - kept1c) [%s]' % r, 'kept1-' + r, 'kept1c-' + r, r),
        ('A  both orderings (kept1 - kept1n) [%s]' % r, 'kept1-' + r, 'kept1n-' + r, r),
    ]
print('\n== reader shim per item and pass: passes/s, skipped, records/s (M), pass ms mean / max, CPU copy ms per pass')
for item in sorted(data):
    if ':l4-' not in item:
        continue
    row = []
    for i, od in enumerate(passes):
        jp = os.path.join(od, 'run-' + item.replace(':', '-'), 'rc_reader.json')
        if not os.path.exists(jp):
            row.append('missing')
            continue
        j = json.load(open(jp))
        rs = j['run_s'] or 1
        row.append('%.0f/s skip %d rec %.1fM/s pass %.3f/%.1f ms copy %.3f ms err %d untaken %d' % (
            j['passes'] / rs, j['skipped'], j['records'] / rs / 1e6, j['pass_ms_mean'], j['pass_ms_max'],
            j['cpu_copy_ms'] / max(j['passes'], 1), j['err_stage'], j['untaken']))
    print('  %-20s %s' % (item, '  |  '.join(row)))
for cell in ('tg', 'pp'):
    print('-- %s' % cell)
    for label, a, z, rate in ROWS:
        d = diff(cell, a, z, rate)
        if d is None:
            continue
        drops, nss, res = d
        within = all(abs(x) <= res for x in drops)
        ns = ('; %s ns/attempt' % ' / '.join('%.4f' % x for x in nss)) if nss else ''
        print('  %-62s %s %%  (res %.2f%%%s)%s' % (label, ' / '.join('%.2f' % x for x in drops), res, ', WITHIN' if within else '', ns))
