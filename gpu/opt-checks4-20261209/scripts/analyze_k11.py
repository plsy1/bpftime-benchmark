#!/usr/bin/env python3
"""RULES-k11.md: check K11 (a copy of analyze_k10.py with K11's items and amendment A3's reading).
usage: analyze_k11.py OUT1 [OUT2 [OCC_TXT]]   (OUT = an out/k11-<pass>-* directory; OCC_TXT the
occupancy calculator's occ-k11.txt, which replaces ncu's block limits under amendment A4)
With one OUT (the pre-check) only every run's validity is printed. With two: medians per item per
pass, resolution (the largest of the empty A/A, empty's pass shift and the two compared items'
pass shifts), each rung's share of the dispatch part, its class, the pattern and the outcome."""
import os, re, statistics, sys

EXEC = 4456448
LAUNCHES = 68  # 4,456,448 / 65,536
WORDS = 65536
COUNTING = ('mo1532', 'o1532-faithful', 'o1532-r48', 'o1532-nowarn', 'o1532-nohost', 'o1532-bare')
RUNGS = ('o1532-nohost', 'o1532-nowarn', 'o1532-bare', 'o1532-r48')


def text(p):
    try:
        return open(p, errors='replace').read()
    except OSError:
        return ''


def meta_ok(rd):
    m = text(rd + '/meta.txt')
    return 'client_rc=0' in m and 'server_rc=0' in m


def driver_runs(out):
    rs, cur = [], None
    for l in open(os.path.join(out, 'driver.log'), errors='replace'):
        m = re.match(r'===== UNIT fsel:(\S+)#(\d+) \(', l)
        if m:
            cur = dict(item=m.group(1), rep=int(m.group(2)), val=None)
            continue
        if cur is None:
            continue
        m = re.match(r'===== UNIT \S+#\d+ rc=(\d+).* (VALID|INVALID)', l)
        if m:
            cur['ok'] = m.group(1) == '0' and m.group(2) == 'VALID'
            cur['dir'] = os.path.realpath(os.path.join(out, 'run-fsel-%s-%s' % (cur['item'], cur['rep'])))
            rs.append(cur)
            continue
        m = re.match(r'\s+metric: MB-METRIC ms=([\d.]+)', l)
        if m:
            cur['val'] = float(m.group(1))
    return rs


def sum_of(rd):
    m = re.search(r'map \w+ type 1532: sum (\d+), nonzero words (\d+), failed lookups (\d+)',
                  text(rd + '/server.log'))
    return tuple(int(x) for x in m.groups()) if m else None


MAPLINE = re.compile(r'GPU map delivery: map \((\d+) words, (\d+) shards\): (\d+) deliveries')


def deliveries(rd):
    m = MAPLINE.search(text(rd + '/client.log'))
    return int(m.group(3)) if m else None


def why_not(r):
    if not r['ok']:
        return 'rc or override count'
    if not meta_ok(r['dir']):
        return 'rc (meta)'
    if r['val'] is None:
        return 'no metric'
    it = r['item']
    if it in ('empty', 'empty-aa'):
        return None
    s = sum_of(r['dir'])
    if it in COUNTING and s != (EXEC, WORDS, 0):
        return '1532 sum/nonzero/failed %s' % (s,)
    d = deliveries(r['dir'])
    if d is None or d < 2:
        return 'map deliveries %s' % d
    return None


def read_pass(out, k):
    rs = driver_runs(out)
    vals = {}
    for r in rs:
        why = why_not(r)
        if why:
            print('  pass %d NOT READ %s#%d: %s' % (k, r['item'], r['rep'], why))
            continue
        vals.setdefault(r['item'], []).append(r['val'])
    print('  pass %d (%s): %d runs, %d read' % (k, os.path.basename(out), len(rs), sum(len(v) for v in vals.values())))
    for r in sorted(rs, key=lambda r: (r['item'], r['rep'])):
        if r['item'] in ('empty', 'empty-aa'):
            continue
        print('    %-15s #%d  1532 sum/nonzero/failed %-26s deliveries %s  %s ms' % (
            r['item'], r['rep'], sum_of(r['dir']), deliveries(r['dir']), r['val']))
    few = [it for it in sorted(set(r['item'] for r in rs)) if len(vals.get(it, [])) < 4]
    if few:
        print('  pass %d INVALID: fewer than 4 valid runs for %s' % (k, ', '.join(few)))
    return vals


def main():
    outs = sys.argv[1:3]
    bl = None
    if len(sys.argv) > 3:
        # A4: the calculator's blocks per SM replace ncu's block limit (registers)
        bl = {m.group(1): int(m.group(2)) for m in
              re.finditer(r'^\s+(\S+)\s+regs.*->\s+(\d+) blocks/SM', text(sys.argv[3]), re.M)}
    print('== k11 fsel')
    passes = [read_pass(o, k) for k, o in enumerate(outs, 1)]
    if len(passes) < 2:
        return
    med = [{k: statistics.median(v) for k, v in p.items()} for p in passes]
    print('\n== medians (ms), pass 1 | pass 2 | shift')
    for it in sorted(set(med[0]) | set(med[1])):
        a, b = med[0].get(it), med[1].get(it)
        print('  %-16s %11s | %11s | %s' % (it, '%.3f' % a if a else '-', '%.3f' % b if b else '-',
                                           '%.3f' % abs(a - b) if a and b else '-'))
    shift = lambda it: abs(med[0][it] - med[1][it])
    aa = [abs(m['empty'] - m['empty-aa']) for m in med]
    print('\n== resolution parts: empty A/A %.3f / %.3f, empty shift %.3f' % (aa[0], aa[1], shift('empty')))
    disp = [m['mo1532'] - m['o1532-faithful'] for m in med]

    def row(label, a, b, share=True):
        d = [m[a] - m[b] for m in med]
        res = [max(aa[i], shift('empty'), shift(a), shift(b)) for i in range(2)]
        bey = 1 if all(x > r for x, r in zip(d, res)) else -1 if all(-x > r for x, r in zip(d, res)) else 0
        sh = [x / y if y else 0 for x, y in zip(d, disp)]
        print('  %-38s %+8.3f / %+8.3f ms (resolution %.3f / %.3f); ns/exec %+.3f / %+.3f; per launch %+.1f / %+.1f us  %s%s' % (
            label, d[0], d[1], res[0], res[1], d[0] * 1e6 / EXEC, d[1] * 1e6 / EXEC,
            d[0] * 1e3 / LAUNCHES, d[1] * 1e3 / LAUNCHES, {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}[bey],
            ('  share of dispatch %.0f%% / %.0f%%' % (100 * sh[0], 100 * sh[1])) if share else ''))
        return dict(d=d, bey=bey, sh=sh)

    print('\n== differences (a - b, pass 1 / pass 2); shares are of the dispatch part')
    row('added     mo1532 - empty', 'mo1532', 'empty', share=False)
    D = row('dispatch  mo1532 - o1532-faithful', 'mo1532', 'o1532-faithful')
    cls = {}
    for X in RUNGS:
        x = row('d_X       %s - o1532-faithful' % X, X, 'o1532-faithful')
        y = row('          mo1532 - %s' % X, 'mo1532', X)
        if x['bey'] == 1 and all(s >= 2 / 3 for s in x['sh']):
            cls[X] = 'keeps'
        elif y['bey'] == 1 and all(s <= 1 / 3 for s in x['sh']):
            cls[X] = 'loses'
        else:
            cls[X] = 'partly'
    print('\n  also reported:')
    row('nohost - mo1532 (host path, 1 register)', 'o1532-nohost', 'mo1532')
    row('bare - faithful (dispatch code only)', 'o1532-bare', 'o1532-faithful')
    rf = row('r48 - faithful', 'o1532-r48', 'o1532-faithful')

    print('\n== classes: ' + ', '.join('%s %s' % (X.replace('o1532-', ''), cls[X]) for X in RUNGS))
    if D['bey'] != 1:
        print('== NOTE: the dispatch part is not beyond resolution in K11; the classes rest on it')
    PAT = {
        '(a) residency or (b) the as-built body: the cost follows the block limit': ('keeps', 'loses', 'loses', 'loses'),
        '(c1) the vprintf sites present': ('keeps', 'loses', 'loses', 'keeps'),
        '(c2) the host-call path present': ('loses', 'keeps', 'loses', 'keeps'),
        '(c3) the dispatch chain and the other device branches present': ('keeps', 'keeps', 'keeps', 'keeps'),
    }
    got = tuple(cls[X] for X in RUNGS)
    named = [k for k, v in PAT.items() if v == got]
    print('== pattern (nohost, nowarn, bare, r48) = %s: %s' % (got, named[0] if named else 'none named; reported as measured'))
    if named and named[0].startswith('(a)'):
        print('   a body compiled differently costs in itself: ruled out (nowarn and r48, bodies of their own, lose the cost)')
        if bl:
            print('   calculator blocks per SM (A4): %s' % ', '.join('%s %s' % (k.replace('o1532-', ''), v) for k, v in bl.items()))
            if bl.get('mo1532') is not None and bl.get('mo1532') == bl.get('o1532-faithful'):
                print('   residency ruled out (mo1532 and faithful at the same block limit): (b), the as-built body')
            elif rf['bey'] == -1 and (bl.get('o1532-r48') or 0) > (bl.get('o1532-faithful') or 0) > (bl.get('mo1532') or 0):
                print('   residency supported over the as-built body (r48 below faithful beyond resolution, block limits mo1532 < faithful < r48)')
            else:
                print('   residency and the as-built body: not separated (r48 - faithful %s)' % {1: 'beyond (+)', -1: 'beyond (-)', 0: 'within'}[rf['bey']])
        else:
            print('   (no calculator readings given: residency vs the as-built body not decided here)')
    if named and named[0].startswith('(c1)'):
        print('   written: the vprintf sites, or residency with r48\'s own body slower; not separated by timing')


main()
