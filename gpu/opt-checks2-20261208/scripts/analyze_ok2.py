#!/usr/bin/env python3
"""RULES-ok2.md: checks K8 and K9.
usage: analyze_ok2.py k8 CELL OUT1 [OUT2]   (CELL ludi or tg; OUT = an out/ok2-<pass>-* directory)
       analyze_ok2.py k9 OUT1 [OUT2]        (OUT = an out/k9-<pass>-* directory)
With one OUT (the pre-check) only every run's validity is printed. With two: medians per item
per pass, resolution (the largest of the empty A/A, empty's pass shift, K8's loaded A/A and the
two compared items' pass shifts), the differences and the rule's outcome."""
import glob, os, re, statistics, sys

EXEC = {'ludi': 176865280, 'tg': 24510464, 'fsel': 4456448}
LAUNCHES_FSEL = 68  # 4,456,448 / 65,536


def text(p):
    try:
        return open(p, errors='replace').read()
    except OSError:
        return ''


def meta_ok(rd):
    m = text(rd + '/meta.txt')
    return 'client_rc=0' in m and 'server_rc=0' in m


def driver_runs(out, cell):
    """[(item, rep, rc_and_override_ok, value, rundir)] from the driver log of one pass"""
    rs, cur = [], None
    for l in open(os.path.join(out, 'driver.log'), errors='replace'):
        m = re.match(r'===== UNIT (\S+):(\S+)#(\d+) \(', l)
        if m:
            cur = dict(item=m.group(2), rep=int(m.group(3)), val=None) if m.group(1) == cell else None
            continue
        if cur is None:
            continue
        m = re.match(r'===== UNIT \S+#\d+ rc=(\d+).* (VALID|INVALID)', l)
        if m:
            cur['ok'] = m.group(1) == '0' and m.group(2) == 'VALID'
            cur['dir'] = os.path.realpath(os.path.join(out, 'run-%s-%s-%s' % (cell, cur['item'], cur['rep'])))
            rs.append(cur)
            continue
        m = re.match(r'\s+metric: Time consumed\(ms\): ([\d.]+)', l)
        if m and cell == 'ludi':
            cur['val'] = float(m.group(1))
        m = re.match(r'\s+metric: MB-METRIC ms=([\d.]+)', l)
        if m and cell == 'fsel':
            cur['val'] = float(m.group(1))
        m = re.match(r'\s+"samples_ts": \[(.*)\]', l)
        if m and cell == 'tg':
            s = [float(x) for x in m.group(1).split(',')]
            cur['val'] = 1e6 / statistics.median(s[2:5] if len(s) >= 5 else s)
    return rs


def sum_of(rd, typ):
    m = re.search(r'map \w+ type %d: sum (\d+), nonzero words (\d+)(?:, failed lookups (\d+))?' % typ,
                  text(rd + '/server.log'))
    return tuple(int(x) if x is not None else None for x in m.groups()) if m else None


MAPLINE = re.compile(r'GPU map delivery: map \((\d+) words, (\d+) shards\): (\d+) deliveries')


def why_not(cell, r, ref):
    if not r['ok']:
        return 'rc or override count'
    if not meta_ok(r['dir']):
        return 'rc (meta)'
    if r['val'] is None:
        return 'no metric'
    it = r['item']
    if cell in ('ludi', 'tg') and it != 'empty' and it != 'empty-aa':
        s = sum_of(r['dir'], 1531)
        if not s or s[0] != ref:
            return '1531 sum %s, executions %s' % (s and s[0], ref)
    if cell == 'fsel' and it == 'mo1532':
        s = sum_of(r['dir'], 1532)
        if not s or s[0] != EXEC['fsel'] or s[2] != 0:
            return '1532 sum/failed %s' % (s,)
    if cell == 'fsel' and it == 'o1532-nolk':
        s = sum_of(r['dir'], 1532)
        if not s or s[0] != 0 or s[1] != 0:
            return '1532 sum/nonzero %s' % (s,)
        m = MAPLINE.search(text(r['dir'] + '/client.log'))
        if not m or int(m.group(3)) < 2:
            return 'map deliveries %s' % (m and m.group(3))
    return None


def read_pass(cell, out, k):
    rs = driver_runs(out, cell)
    ref = EXEC['ludi'] if cell == 'ludi' else None
    if cell == 'tg':
        refs = [sum_of(r['dir'], 1531) for r in rs if r['item'] == 'mo1531' and r['ok']]
        ref = refs[0][0] if refs and refs[0] else None
    vals = {}
    for r in rs:
        why = why_not(cell, r, ref)
        if why:
            print('  pass %d NOT READ %s#%d: %s' % (k, r['item'], r['rep'], why))
            continue
        vals.setdefault(r['item'], []).append(r['val'])
    print('  pass %d (%s): %d runs, %d read; reference executions %s' % (
        k, os.path.basename(out), len(rs), sum(len(v) for v in vals.values()), ref))
    if cell == 'fsel':
        for r in rs:
            m = MAPLINE.search(text(r['dir'] + '/client.log'))
            if m:
                print('    %-11s #%d map deliveries %s' % (r['item'], r['rep'], m.group(3)))
    return vals


def main():
    mode = sys.argv[1]
    if mode == 'k8':
        cell, outs = sys.argv[2], sys.argv[3:]
    else:
        cell, outs = 'fsel', sys.argv[2:]
    U = {'ludi': 'ms', 'tg': 'µs/token', 'fsel': 'ms'}[cell]
    print('== %s %s' % (mode, cell))
    passes = [read_pass(cell, o, k) for k, o in enumerate(outs, 1)]
    if len(passes) < 2:
        return
    med = [{k: statistics.median(v) for k, v in p.items()} for p in passes]
    print('\n== medians (%s), pass 1 | pass 2 | shift' % U)
    for it in sorted(set(med[0]) | set(med[1])):
        a, b = med[0].get(it), med[1].get(it)
        print('  %-12s %11s | %11s | %s' % (it, '%.3f' % a if a else '-', '%.3f' % b if b else '-',
                                           '%.3f' % abs(a - b) if a and b else '-'))
    shift = lambda it: abs(med[0][it] - med[1][it])
    aa = [abs(m['empty'] - m['empty-aa']) for m in med]
    laa = [abs(m['mo1531k'] - m['mo1531k-aa']) for m in med] if mode == 'k8' else [0, 0]
    print('\n== resolution parts: empty A/A %.3f / %.3f, empty shift %.3f%s' % (
        aa[0], aa[1], shift('empty'),
        ', loaded A/A %.3f / %.3f' % tuple(laa) if mode == 'k8' else ''))

    def row(label, a, b, total=None):
        d = [m[a] - m[b] for m in med]
        res = [max(aa[i], shift('empty'), laa[i], shift(a), shift(b)) for i in range(2)]
        if all(x > r for x, r in zip(d, res)):
            bey = 1
        elif all(-x > r for x, r in zip(d, res)):
            bey = -1
        else:
            bey = 0
        sc = 1e6 if U == 'ms' else 1e3
        ns = ' / '.join('%+.4f' % (x * sc / EXEC[cell]) for x in d)
        extra = ''
        if total:
            t = [m[total[0]] - m[total[1]] for m in med]
            extra = '  share %s' % ' / '.join('%.0f%%' % (100 * x / y) if y else '-' for x, y in zip(d, t))
        if cell == 'fsel':
            extra += '  per launch %s µs' % ' / '.join('%+.1f' % (x * 1e3 / LAUNCHES_FSEL) for x in d)
        print('  %-40s %+.3f / %+.3f %s (resolution %.3f / %.3f); ns/thread %s  %s%s' % (
            label, d[0], d[1], U, res[0], res[1], ns, {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}[bey], extra))
        return d, bey

    print('\n== differences (a - b, pass 1 / pass 2)')
    if mode == 'k8':
        row('mo1531 - empty (1531 as built)', 'mo1531', 'empty')
        row('mo1531k - empty (lane-key probe)', 'mo1531k', 'empty')
        _, c1 = row('K8a mo1531 - o1531-one', 'mo1531', 'o1531-one', ('mo1531', 'empty'))
        _, c2 = row('K8b o1531k-one - mo1531k', 'o1531k-one', 'mo1531k', ('mo1531k', 'empty'))
        row('    o1531k-one - mo1531k-aa', 'o1531k-one', 'mo1531k-aa')
        print('\n== K8 inputs for %s: a %s (needs +), b %s (needs not +)' % (
            cell, {1: '+', -1: '-', 0: '0'}[c1], {1: '+', -1: '-', 0: '0'}[c2]))
    else:
        add, ba = row('added   mo1532 - empty', 'mo1532', 'empty')
        ker, bk = row('kernel  mo1532 - o1532-nolk', 'mo1532', 'o1532-nolk', ('mo1532', 'empty'))
        hos, bh = row('host    o1532-nolk - empty', 'o1532-nolk', 'empty', ('mo1532', 'empty'))
        fk = [k / a if a else 0 for k, a in zip(ker, add)]
        fh = [h / a if a else 0 for h, a in zip(hos, add)]
        if bk == 1 and all(f >= 2 / 3 for f in fk):
            out = 'kernel side'
        elif bh == 1 and all(f >= 2 / 3 for f in fh):
            out = 'host side'
        else:
            out = 'split (kernel part %s, host part %s)' % (
                {1: 'beyond', -1: 'beyond, negative', 0: 'within'}[bk], {1: 'beyond', -1: 'beyond, negative', 0: 'within'}[bh])
        print('\n== K9 outcome: %s (kernel share %.0f%% / %.0f%%, host share %.0f%% / %.0f%%)' % (
            out, 100 * fk[0], 100 * fk[1], 100 * fh[0], 100 * fh[1]))


main()
