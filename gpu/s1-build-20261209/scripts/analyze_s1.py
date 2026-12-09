#!/usr/bin/env python3
"""RULES-s1.md: the timed reading of step S1, as committed before the runs.
usage: analyze_s1.py FSEL_P1 FSEL_P2 LLAMA_P1 LLAMA_P2 S1_BUILD
  FSEL_* = out/s1f-<pass>-* (run_s1f.sh), LLAMA_* = out/s1l-<pass>-* (run_s1l.sh),
  S1_BUILD = the frozen S1 build (its agent's and server's md5 are the valid ones for *1 items).
Validity per run: rc 0 (client, server), the right build's md5s, no override line, and for the
1532 items the exact counts. Per cell: medians, resolution, and the rules' four statements."""
import hashlib, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B2 = W + '/builds/s2-c4982a786'
COUNTS = {'fsel': (4456448, 65536, 0), 'tg': (15711207424, 720896, 0), 'pp': (69206016, 524288, 0)}
BOUND = {'fsel': 'about all of P14 (3.4-3.6% in K10)',
         'tg': 'about 8-9 points of 24.8% (dispatch, index and bounds, call; rec-cost 5b)',
         'pp': 'about 9 of 9.7-9.9% (the warp-adjacent index; rec-cost 5b)'}
ITEMS = ('e2', 'ea2', 'm2', 'e1', 'm1')


def md5(p):
    return hashlib.md5(open(p, 'rb').read()).hexdigest()


def builds(s1):
    return {'2': (md5(B2 + '/runtime/agent/libbpftime-agent.so'),
                  md5(B2 + '/runtime/syscall-server/libbpftime-syscall-server.so')),
            '1': (md5(s1 + '/runtime/agent/libbpftime-agent.so'),
                  md5(s1 + '/runtime/syscall-server/libbpftime-syscall-server.so'))}


def blocks(log, head):
    """(name, text) per unit/item block of a driver log: from its start line to the next."""
    parts = re.split(r'^===== %s ' % head, log, flags=re.M)[1:]
    out = []
    start = None
    for p in parts:
        first = p.split('\n', 1)[0]
        if ' start:' in first:
            start = p
        elif start is not None and ' rc=' in first and \
                p.split()[0] == start.split()[0]:
            out.append((start.split()[0], start + p))
            start = None
    return out


def why_not(var, text, want, cell):
    why = []
    m = re.search(r'agent=([0-9a-f]{32}) server=([0-9a-f]{32})', text)
    if not m or (m.group(1), m.group(2)) != want[var[-1]]:
        why.append('build md5')
    if 'client_rc=0' not in text or 'server_rc=0' not in text:
        why.append('rc')
    if not re.search(r'overrides=0\b', text):
        why.append('override')
    if var.startswith('m'):
        s = re.search(r'type 1532: sum (\d+), nonzero words (\d+), failed lookups (\d+)', text)
        s = tuple(int(x) for x in s.groups()) if s else None
        if s != COUNTS[cell]:
            why.append('1532 %s' % (s,))
    return why


def fsel_pass(out, want):
    vals = {}
    log = open(os.path.join(out, 'driver.log'), errors='replace').read()
    print('  %s' % os.path.basename(out))
    for name, text in blocks(log, 'UNIT'):
        item = name.split('#')[0]
        cell, var = item.split(':')
        if var not in ITEMS:
            continue
        m = re.search(r'MB-METRIC ms=([\d.]+)', text)
        why = why_not(var, text, want, cell) + ([] if m else ['no metric'])
        print('    %-12s %8s  %s' % (name, m.group(1) if m else '-', 'VALID' if not why else 'INVALID ' + ', '.join(why)))
        if not why:
            vals.setdefault(var, []).append(float(m.group(1)))
    few = [v for v in ITEMS if len(vals.get(v, [])) < 4]
    if few:
        print('  INVALID pass: fewer than 4 valid runs for %s' % ', '.join(few))
    return vals


def llama_pass(out, want):
    vals = {}
    log = open(os.path.join(out, 'driver.log'), errors='replace').read()
    print('  %s' % os.path.basename(out))
    for name, text in blocks(log, 'ITEM'):
        cell, var = name.split(':')
        if var not in ITEMS:
            continue
        m = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', text)
        s = [float(x) for x in m[-1].split(',')] if m else None
        why = why_not(var, text, want, cell) + ([] if s and len(s) == 5 else ['samples'])
        print('    %-8s %s  %s' % (name, ' '.join('%.2f' % x for x in s) if s else '-', 'VALID' if not why else 'INVALID ' + ', '.join(why)))
        if not why:
            vals.setdefault(cell, {})[var] = s
    return vals


def statements(cell, med, res_of, diff, unit):
    """the rules' four statements; diff(a, b) -> per-pass values, + = a worse than b"""
    def verdict(a, b):
        d = diff(a, b)
        r = res_of(a, b)
        bey = 1 if all(x > y for x, y in zip(d, r)) else -1 if all(-x > y for x, y in zip(d, r)) else 0
        return d, r, bey
    word = {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}
    rows = [('cost on S2   m2 - e2', 'm2', 'e2'), ('cost on S1   m1 - e1', 'm1', 'e1'),
            ('empty        e1 - e2', 'e1', 'e2'), ('S1 against S2, 1532  m1 - m2', 'm1', 'm2'),
            ('A/A          ea2 - e2', 'ea2', 'e2')]
    v = {}
    for label, a, b in rows:
        d, r, bey = verdict(a, b)
        v[(a, b)] = bey
        print('  %-30s %s  (resolution %s) %s' % (label, ' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in r), word[bey]))
    print('  statements:')
    print('   1. empty unchanged: %s' % ('yes' if v[('e1', 'e2')] == 0 else 'NO (gain read as cost2 - cost1)'))
    print('   2. S1 gains: %s' % ('yes' if v[('m1', 'm2')] == -1 else 'no'))
    if cell == 'fsel':
        print('   3. P14 removed (m1 - e1 within): %s' % ('yes' if v[('m1', 'e1')] == 0 else 'no'))
    print('   4. regression (m1 worse than m2 beyond): %s' % ('YES: S1 not kept as built' if v[('m1', 'm2')] == 1 else 'none'))
    print('  plan bound: %s' % BOUND[cell])


def main():
    f1, f2, l1, l2, s1 = sys.argv[1:6]
    want = builds(s1)
    print('== builds: S2 agent %s server %s; S1 agent %s server %s' % (want['2'][0][:8], want['2'][1][:8], want['1'][0][:8], want['1'][1][:8]))

    print('\n== fsel (ms per run, FAISS region timer; lower is better)')
    P = [fsel_pass(f1, want), fsel_pass(f2, want)]
    med = [{k: statistics.median(v) for k, v in p.items()} for p in P]
    print('  medians, pass 1 | pass 2 | shift')
    for it in ITEMS:
        a, b = med[0].get(it), med[1].get(it)
        print('    %-4s %10s | %10s | %s' % (it, '%.3f' % a if a else '-', '%.3f' % b if b else '-', '%.3f' % abs(a - b) if a and b else '-'))
    sh = lambda it: abs(med[0][it] - med[1][it])
    aa = [abs(m['e2'] - m['ea2']) for m in med]
    res = lambda a, b: [max(aa[i], sh('e2'), sh(a), sh(b)) for i in range(2)]
    diff = lambda a, b: [m[a] - m[b] for m in med]
    statements('fsel', med, res, diff, 'ms')
    for i, m in enumerate(med):
        print('  pass %d: cost on S2 %.2f%%, on S1 %.2f%% of e' % (i + 1, 100 * (m['m2'] - m['e2']) / m['e2'], 100 * (m['m1'] - m['e1']) / m['e1']))
    # the two levels (RULES-s1.md: reported, not read)
    allv = [x for p in P for v in p.values() for x in v]
    print('  (two-level check after the runs: see the per-run list; levels are reported in the README)')

    print('\n== tg / pp (tokens/s, llama-bench samples; drop % of the first against the second)')
    L = [llama_pass(l1, want), llama_pass(l2, want)]
    for cell in ('tg', 'pp'):
        if not all(cell in p and all(v in p[cell] for v in ITEMS) for p in L):
            print('  %s: INVALID (an item missing or invalid in a pass)' % cell)
            continue
        D = [p[cell] for p in L]
        med = [{k: statistics.median(v) for k, v in d.items()} for d in D]
        tail = lambda it, i: 100 * (max(D[i][it][2:5]) - min(D[i][it][2:5])) / med[i][it]
        print('\n  %s medians [samples 3-5 spread %%], pass 1 | pass 2' % cell)
        for it in ITEMS:
            print('    %-4s %s' % (it, '  |  '.join('%.2f [%.2f%%]' % (med[i][it], tail(it, i)) for i in range(2))))
        shp = lambda it: 100 * abs(med[0][it] - med[1][it]) / med[0][it]
        aap = [100 * abs(med[i]['ea2'] - med[i]['e2']) / med[i]['e2'] for i in range(2)]
        res = lambda a, b: [max(aap[i], shp('e2'), shp(a), shp(b), tail(a, i), tail(b, i)) for i in range(2)]
        diff = lambda a, b: [100 * (1 - med[i][a] / med[i][b]) for i in range(2)]
        statements(cell, med, res, diff, '%')


main()
