#!/usr/bin/env python3
"""RULES-k10.md: check K10 (from ../optck2/analyze_ok2.py, mode k9).
usage: analyze_k10.py OUT1 [OUT2]   (OUT = an out/k10-<pass>-* directory)
With one OUT (the pre-check) only every run's validity is printed. With two: medians per item per
pass, resolution (the largest of the empty A/A, empty's pass shift and the two compared items'
pass shifts), the parts, their shares of added and the rule's outcome."""
import os, re, statistics, sys

EXEC = 4456448
LAUNCHES = 68  # 4,456,448 / 65,536
WORDS = 65536
COUNTING = ('mo1532', 'o1532-faithful', 'o1532-inl')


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
    if it == 'o1532-nolk' and (not s or s[0] != 0 or s[1] != 0):
        return '1532 sum/nonzero %s' % (s,)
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
    outs = sys.argv[1:]
    print('== k10 fsel')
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
    added = [m['mo1532'] - m['empty'] for m in med]

    def row(label, a, b, share=True):
        d = [m[a] - m[b] for m in med]
        res = [max(aa[i], shift('empty'), shift(a), shift(b)) for i in range(2)]
        bey = 1 if all(x > r for x, r in zip(d, res)) else -1 if all(-x > r for x, r in zip(d, res)) else 0
        sh = [x / y if y else 0 for x, y in zip(d, added)]
        print('  %-38s %+8.3f / %+8.3f ms (resolution %.3f / %.3f); ns/exec %+.3f / %+.3f; per launch %+.1f / %+.1f µs  %s%s' % (
            label, d[0], d[1], res[0], res[1], d[0] * 1e6 / EXEC, d[1] * 1e6 / EXEC,
            d[0] * 1e3 / LAUNCHES, d[1] * 1e3 / LAUNCHES, {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}[bey],
            ('  share %.0f%% / %.0f%%' % (100 * sh[0], 100 * sh[1])) if share else ''))
        return dict(d=d, bey=bey, sh=sh)

    print('\n== differences (a - b, pass 1 / pass 2)')
    row('added     mo1532 - empty', 'mo1532', 'empty', share=False)
    P = {}
    P['dispatch'] = row('dispatch  mo1532 - o1532-faithful', 'mo1532', 'o1532-faithful')
    P['frame'] = row('frame     o1532-faithful - o1532-inl', 'o1532-faithful', 'o1532-inl')
    P['lookup'] = row('lookup    o1532-inl - o1532-nolk', 'o1532-inl', 'o1532-nolk')
    P['host'] = row('host      o1532-nolk - empty', 'o1532-nolk', 'empty')
    print('  (kernel  mo1532 - o1532-nolk, the sum of the first three)')
    row('kernel    mo1532 - o1532-nolk', 'mo1532', 'o1532-nolk')
    print('\n  for S1 [inferred]:')
    row('inline lookup  o1532-inl - empty', 'o1532-inl', 'empty')
    row('saved          mo1532 - o1532-inl', 'mo1532', 'o1532-inl')

    carriers = [k for k, p in P.items() if p['bey'] == 1 and all(s >= 1 / 3 for s in p['sh'])]
    print('\n== K10 outcome: carriers %s' % (', '.join(carriers) if carriers else 'none: spread'))
    dp = P['dispatch']
    if dp['bey'] == 0 or (dp['bey'] == 1 and all(s < 1 / 3 for s in dp['sh'])):
        reg = 'ruled out as the main cause (dispatch part %s, share %.0f%% / %.0f%%)' % (
            'within' if dp['bey'] == 0 else 'beyond', 100 * dp['sh'][0], 100 * dp['sh'][1])
    elif 'dispatch' in carriers:
        reg = 'still a candidate, with the dispatch code and the warning path (not separated)'
    else:
        reg = 'not decided by the rule (dispatch part %s, share %.0f%% / %.0f%%)' % (
            {1: 'beyond', -1: 'beyond, negative', 0: 'within'}[dp['bey']], 100 * dp['sh'][0], 100 * dp['sh'][1])
    print('== register candidate: %s' % reg)


main()
