#!/usr/bin/env python3
"""RULES-s5.md: the timed reading of step S5, as committed before the runs.
usage: analyze_s5.py LUDI_P1 LUDI_P2 TG_P1 TG_P2 S5_BUILD
  each a run_s5.sh output directory (out/s5-<pass>-*), S5_BUILD = the frozen S5 build.
Validity per run: rc 0, the right build's md5s, no override line; for the 1533 items the routing
log line (one lookup inline; on S5 one constant key's word, bound for m5, unbound for u5) and the
1533 sum of key 0 (m: ludi 176,865,280, tg equal on both builds in a pass; u: 0).
ludi: lud's ms; tg: us per token = 1e6 / median of samples 3-5 (tokens/s).
Per cell: medians, resolution, the rules' statements and bounds."""
import hashlib, json, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B6 = W + '/builds/s6-9fea623f1'
ITEMS = ('e6', 'ea6', 'e5', 'm6', 'm5', 'u6', 'u5')
LUDI_SUM = 176865280
BOUND = {'ludi': '2.83-2.94 ms, 27-28% of 1533 (K4 crow, on the 12-06 build)',
         'tg': '452-551 us per token, 33-37% (K4 crow)'}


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


def read_pass(out, want, cell):
    vals, tails, sums = {}, {}, {}
    log = open(os.path.join(out, 'driver.log'), errors='replace').read()
    print('  %s' % os.path.basename(out))
    for name, text in blocks(log):
        item, rep = name.split('#')
        c, var = item.split(':')
        if c != cell or var not in ITEMS:
            continue
        why = []
        m = re.search(r'agent=([0-9a-f]{32}) server=([0-9a-f]{32})', text)
        if not m or (m.group(1), m.group(2)) != want[var[-1]]:
            why.append('build md5')
        if 'client_rc=0' not in text or 'server_rc=0' not in text or not re.search(r' rc=0 ', text):
            why.append('rc')
        if not re.search(r'overrides=0\b', text):
            why.append('override')
        if var[0] in 'mu':
            hr = re.findall(r'hashroute: (\d+) lookups inline[^\n]*', text)
            if not hr or any(x != '1' for x in hr):
                why.append('routing line %s' % hr)
            if var[-1] == '5':
                # amendment A1: a word only for a key live at patch time
                w = re.search(r"constant keys' words: (\d+) made, (\d+) bound at patch time", text)
                want_b = '1' if var[0] == 'm' else '0'
                if not w or w.group(1) != want_b or w.group(2) != want_b:
                    why.append('words %s' % (w.groups() if w else None))
            s = re.search(r'map m type 1533: sum (\d+)', text)
            sv = int(s.group(1)) if s else None
            if var[0] == 'u' and sv != 0:
                why.append('sum %s' % sv)
            if var[0] == 'm':
                if sv is None or (cell == 'ludi' and sv != LUDI_SUM):
                    why.append('sum %s' % sv)
                sums[var] = sv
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
    if cell != 'ludi' and sums.get('m6') != sums.get('m5'):
        print('  INVALID: the 1533 sums differ between the builds: %s' % sums)
        vals.pop('m6', None); vals.pop('m5', None)
    return vals, tails


def main():
    lp1, lp2, tp1, tp2, s5 = sys.argv[1:6]
    want = {'6': (md5(B6 + '/runtime/agent/libbpftime-agent.so'), md5(B6 + '/runtime/syscall-server/libbpftime-syscall-server.so')),
            '5': (md5(s5 + '/runtime/agent/libbpftime-agent.so'), md5(s5 + '/runtime/syscall-server/libbpftime-syscall-server.so'))}
    print('== builds: S6 agent %s server %s; S5 agent %s server %s' % (want['6'][0][:8], want['6'][1][:8], want['5'][0][:8], want['5'][1][:8]))
    for cell, unit, dirs in (('ludi', 'ms per run, lud\'s timer', (lp1, lp2)),
                             ('tg', 'us per token, 1e6 / median of samples 3-5', (tp1, tp2))):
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
        aa = [abs(m['e6'] - m['ea6']) for m in med]
        def res(a, b):
            return [max(aa[i], sh('e6'), sh(a), sh(b), *(() if cell == 'ludi' else (tails[i][a], tails[i][b]))) for i in range(2)]
        diff = lambda a, b: [m[a] - m[b] for m in med]
        word = {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}
        v = {}
        rows = [('bound key on S6   m6 - e6', 'm6', 'e6'), ('bound key on S5   m5 - e5', 'm5', 'e5'),
                ('missing key on S6 u6 - e6', 'u6', 'e6'), ('missing key on S5 u5 - e5', 'u5', 'e5'),
                ('empty        e5 - e6', 'e5', 'e6'), ('bound key S5 - S6  m5 - m6', 'm5', 'm6'),
                ('missing key S5 - S6  u5 - u6', 'u5', 'u6'), ('A/A          ea6 - e6', 'ea6', 'e6')]
        for label, a, b in rows:
            d, r = diff(a, b), res(a, b)
            bey = 1 if all(x > y for x, y in zip(d, r)) else -1 if all(-x > y for x, y in zip(d, r)) else 0
            v[(a, b)] = bey
            print('  %-30s %s  (resolution %s) %s' % (label, ' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in r), word[bey]))
        for i, m in enumerate(med):
            c = m['m6'] - m['e6']
            cu = m['u6'] - m['e6']
            print('  pass %d: bound-key gain %.3f = %.1f%% of 1533\'s cost on S6 (%.3f); difference of costs %.3f; missing key %+.3f (cost on S6 %.3f)'
                  % (i + 1, m['m6'] - m['m5'], 100 * (m['m6'] - m['m5']) / c if c else float('nan'), c,
                     (m['m6'] - m['e6']) - (m['m5'] - m['e5']), m['u5'] - m['u6'], cu))
        print('  statements:')
        print('   1. empty unchanged (e5 - e6 within): %s' % ('yes' if v[('e5', 'e6')] == 0 else 'NO (gain read as the difference of the costs too)'))
        print('   2. S5 gains for a bound key (m5 below m6 beyond): %s' % ('yes' if v[('m5', 'm6')] == -1 else 'no'))
        print('   3. the missing key (u5 - u6, reported): %s' % word[v[('u5', 'u6')]])
        reg = [k for k in (('m5', 'm6'), ('u5', 'u6')) if v[k] == 1]
        print('   4. regression: %s' % ('YES (%s): S5 not kept as built' % reg if reg else 'none'))
        print('  plan bound: %s' % BOUND[cell])


main()
