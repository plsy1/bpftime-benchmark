#!/usr/bin/env python3
"""RULES-s3.md: the timed reading of step S3, as committed before the runs.
usage: analyze_s3.py LUDI_P1 LUDI_P2 TG_P1 TG_P2 S3_BUILD
  each a run_s3.sh output directory (out/s3-<pass>-*), S3_BUILD = the frozen S3 build.
Validity per run: rc 0 (client, server), the right build's md5s, no override line; for mo1530l
and mo1530 the by-value log line with one kernel and none kept in memory; for mo1530l a check
sum (m_chk) of 0. ludi: lud's ms; tg: µs per token = 1e6 / median of samples 3-5 (tokens/s).
Per cell: medians, resolution, the rules' four statements, the plan's bounds."""
import hashlib, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B1 = W + '/builds/s1-efbc0cad3'
ITEMS = ('e1', 'ea1', 'e3', 'l1', 'l3', 'd1', 'd3')
BOUND = {'ludi': 'live value: 3.89-3.91 ms, 66-67% of mo1530l (K1 reg); dead value: up to 90% (12-06 o1530-notv, report-only)',
         'tg': 'live value: 174-189 us per token, 19-20% (K1 reg)'}


def md5(p):
    return hashlib.md5(open(p, 'rb').read()).hexdigest()


def blocks(log):
    parts = re.split(r'^===== UNIT ', log, flags=re.M)[1:]
    out, start = [], None
    for p in parts:
        first = p.split('\n', 1)[0]
        if ' start:' in first:
            start = p
        elif start is not None and ' rc=' in first and p.split()[0] == start.split()[0]:
            out.append((start.split()[0], start + p))
            start = None
    return out


def why_not(var, text, want):
    why = []
    m = re.search(r'agent=([0-9a-f]{32}) server=([0-9a-f]{32})', text)
    if not m or (m.group(1), m.group(2)) != want[var[-1]]:
        why.append('build md5')
    if 'client_rc=0' not in text or 'server_rc=0' not in text or not re.search(r' rc=0 ', text):
        why.append('rc')
    if not re.search(r'overrides=0\b', text):
        why.append('override')
    if var[0] in 'ld':
        bv = re.findall(r'byvalue: (\d+) kernels .*; (\d+) kernels kept the area in memory', text)
        if not any(k == '1' and mem == '0' for k, mem in bv):
            why.append('by-value line %s' % (bv,))
    if var[0] == 'l':
        s = re.search(r'map m_chk type 1531: sum (\d+)', text)
        if not s or s.group(1) != '0':
            why.append('check sum %s' % (s.group(1) if s else None))
    return why


def read_pass(out, want, cell):
    vals, tails = {}, {}
    log = open(os.path.join(out, 'driver.log'), errors='replace').read()
    print('  %s' % os.path.basename(out))
    for name, text in blocks(log):
        item = name.split('#')[0]
        c, var = item.split(':')
        if c != cell or var not in ITEMS:
            continue
        why = why_not(var, text, want)
        if cell == 'ludi':
            m = re.search(r'Time consumed\(ms\): ([\d.]+)', text)
            v = float(m.group(1)) if m else None
            shown = '%.3f' % v if v is not None else '-'
        else:
            m = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', text)
            s = [float(x) for x in m[-1].split(',')] if m else None
            v = 1e6 / statistics.median(s[2:5]) if s and len(s) == 5 else None
            shown = ' '.join('%.2f' % x for x in s) if s else '-'
            if v is not None:
                us = [1e6 / x for x in s[2:5]]
                tails[var] = max(us) - min(us)
        if v is None:
            why.append('no metric')
        print('    %-10s %s  %s' % (name, shown, 'VALID' if not why else 'INVALID ' + ', '.join(why)))
        if not why:
            vals.setdefault(var, []).append(v)
    return vals, tails


def main():
    lp1, lp2, tp1, tp2, s3 = sys.argv[1:6]
    want = {'1': (md5(B1 + '/runtime/agent/libbpftime-agent.so'), md5(B1 + '/runtime/syscall-server/libbpftime-syscall-server.so')),
            '3': (md5(s3 + '/runtime/agent/libbpftime-agent.so'), md5(s3 + '/runtime/syscall-server/libbpftime-syscall-server.so'))}
    print('== builds: S1 agent %s server %s; S3 agent %s server %s' % (want['1'][0][:8], want['1'][1][:8], want['3'][0][:8], want['3'][1][:8]))
    for cell, unit, dirs in (('ludi', 'ms per run, lud\'s timer', (lp1, lp2)), ('tg', 'us per token, 1e6 / median of samples 3-5', (tp1, tp2))):
        print('\n== %s (%s; lower is better)' % (cell, unit))
        R = [read_pass(d, want, cell) for d in dirs]
        need = 4 if cell == 'ludi' else 1
        bad = [(i + 1, v) for i, (vals, _) in enumerate(R) for v in ITEMS if len(vals.get(v, [])) < need]
        if bad:
            print('  INVALID: too few valid runs %s' % bad)
            continue
        med = [{k: statistics.median(v) for k, v in vals.items()} for vals, _ in R]
        tails = [t for _, t in R]
        print('  medians, pass 1 | pass 2 | shift%s' % ('' if cell == 'ludi' else '   [samples 3-5 spread, us per token]'))
        for it in ITEMS:
            extra = '' if cell == 'ludi' else '   [%.2f | %.2f]' % (tails[0][it], tails[1][it])
            print('    %-4s %10.3f | %10.3f | %.3f%s' % (it, med[0][it], med[1][it], abs(med[0][it] - med[1][it]), extra))
        sh = lambda it: abs(med[0][it] - med[1][it])
        aa = [abs(m['e1'] - m['ea1']) for m in med]
        def res(a, b):
            return [max(aa[i], sh('e1'), sh(a), sh(b), *(() if cell == 'ludi' else (tails[i][a], tails[i][b]))) for i in range(2)]
        diff = lambda a, b: [m[a] - m[b] for m in med]
        word = {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}
        v = {}
        rows = [('cost of mo1530l on S1  l1 - e1', 'l1', 'e1'), ('cost of mo1530l on S3  l3 - e3', 'l3', 'e3'),
                ('cost of mo1530 on S1   d1 - e1', 'd1', 'e1'), ('cost of mo1530 on S3   d3 - e3', 'd3', 'e3'),
                ('empty        e3 - e1', 'e3', 'e1'), ('live value   l3 - l1', 'l3', 'l1'),
                ('dead value   d3 - d1', 'd3', 'd1'), ('A/A          ea1 - e1', 'ea1', 'e1')]
        for label, a, b in rows:
            d, r = diff(a, b), res(a, b)
            bey = 1 if all(x > y for x, y in zip(d, r)) else -1 if all(-x > y for x, y in zip(d, r)) else 0
            v[(a, b)] = bey
            print('  %-32s %s  (resolution %s) %s' % (label, ' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in r), word[bey]))
        for i, m in enumerate(med):
            cl, cd = m['l1'] - m['e1'], m['d1'] - m['e1']
            print('  pass %d: live-value gain %.3f = %.1f%% of mo1530l\'s cost on S1 (%.3f); dead-value gain %.3f = %.1f%% of mo1530\'s cost on S1 (%.3f)'
                  % (i + 1, m['l1'] - m['l3'], 100 * (m['l1'] - m['l3']) / cl if cl else float('nan'), cl,
                     m['d1'] - m['d3'], 100 * (m['d1'] - m['d3']) / cd if cd else float('nan'), cd))
        print('  statements:')
        print('   1. empty unchanged (e3 - e1 within): %s' % ('yes' if v[('e3', 'e1')] == 0 else 'NO'))
        print('   2. S3 gains with a live value (l3 below l1 beyond): %s' % ('yes' if v[('l3', 'l1')] == -1 else 'no'))
        print('   3. dead value (d1 - d3, report-only): %s' % word[v[('d3', 'd1')]])
        reg = [k for k in (('l3', 'l1'), ('d3', 'd1')) if v[k] == 1]
        print('   4. regression: %s' % ('YES (%s): S3 not kept as built' % reg if reg else 'none'))
        print('  plan bound: %s' % BOUND[cell])


main()
