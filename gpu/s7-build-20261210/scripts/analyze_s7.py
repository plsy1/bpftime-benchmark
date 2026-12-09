#!/usr/bin/env python3
"""RULES-s7.md: the timed reading of step S7, as committed before the runs.
usage: analyze_s7.py TG_P1 TG_P2 S7_BUILD
  each a run_s7.sh output directory (out/s7-<pass>-*), S7_BUILD = the frozen S7 build.
Validity per run: rc 0, the right build's md5s, no override line; for the 1533 items the routing
line (one lookup inline, the word made and bound), the 1533 sum of key 0 (equal on both builds in a
pass, per map size) and the exit delivery line. tg: us per token = 1e6 / median of samples 3-5.
Reported per run: deliveries, us per delivery, deliveries that skipped the directory (S7)."""
import hashlib, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B5 = W + '/builds/s5-0d1ee3987'
ITEMS = ('e5', 'ea5', 'e7', 'b5', 'b7', 's5', 's7')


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


def read_pass(out, want):
    vals, tails, sums, dl = {}, {}, {}, {}
    log = open(os.path.join(out, 'driver.log'), errors='replace').read()
    print('  %s' % os.path.basename(out))
    for name, text in blocks(log):
        item = name.split('#')[0]
        c, var = item.split(':')
        if var not in ITEMS:
            continue
        why = []
        m = re.search(r'agent=([0-9a-f]{32}) server=([0-9a-f]{32})', text)
        if not m or (m.group(1), m.group(2)) != want[var[-1]]:
            why.append('build md5')
        if 'client_rc=0' not in text or 'server_rc=0' not in text or not re.search(r' rc=0 ', text):
            why.append('rc')
        if not re.search(r'overrides=0\b', text):
            why.append('override')
        if var[0] in 'bs':
            hr = re.findall(r'hashroute: (\d+) lookups inline[^\n]*', text)
            if not hr or any(x != '1' for x in hr):
                why.append('routing %s' % hr)
            if not re.search(r"constant keys' words: 1 made, 1 bound at patch time", text):
                why.append('word')
            s = re.search(r'map m type 1533: sum (\d+)', text)
            sums[var] = int(s.group(1)) if s else None
            if s is None or sums[var] == 0:
                why.append('sum %s' % (s.group(1) if s else None))
            d = re.search(r'delivery: device hash map \((\d+) entries, \d+ shards\): (\d+) deliveries, (\d+) us in all, longest (\d+) us, syncs covered \d+(?:, (\d+) skipped the directory)?', text)
            if not d:
                why.append('no delivery line')
            else:
                dl[var] = (int(d.group(2)), int(d.group(3)), int(d.group(4)), int(d.group(5)) if d.group(5) else None, int(d.group(1)))
        ms = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', text)
        smp = [float(x) for x in ms[-1].split(',')] if ms else None
        v = 1e6 / statistics.median(smp[2:5]) if smp and len(smp) == 5 else None
        if v is None:
            why.append('no metric')
        else:
            us = [1e6 / x for x in smp[2:5]]
            tails[var] = max(us) - min(us)
        extra = ''
        if var in dl:
            n, t, lg, sk, ent = dl[var]
            extra = '  [%d entries: %d deliveries, %.1f us each, longest %d us, skipped %s]' % (ent, n, t / n if n else 0, lg, sk)
        print('    %-8s %s  %s%s' % (name, ' '.join('%.2f' % x for x in smp) if smp else '-', 'VALID' if not why else 'INVALID ' + ', '.join(why), extra))
        if not why:
            vals[var] = v
    for a, b in (('b5', 'b7'), ('s5', 's7')):
        if sums.get(a) != sums.get(b):
            print('  INVALID: the 1533 sums of %s and %s differ: %s / %s' % (a, b, sums.get(a), sums.get(b)))
            vals.pop(a, None); vals.pop(b, None)
    return vals, tails, dl


def main():
    p1, p2, s7 = sys.argv[1:4]
    want = {'5': (md5(B5 + '/runtime/agent/libbpftime-agent.so'), md5(B5 + '/runtime/syscall-server/libbpftime-syscall-server.so')),
            '7': (md5(s7 + '/runtime/agent/libbpftime-agent.so'), md5(s7 + '/runtime/syscall-server/libbpftime-syscall-server.so'))}
    print('== builds: S5 variant agent %s server %s; S7 agent %s server %s' % (want['5'][0][:8], want['5'][1][:8], want['7'][0][:8], want['7'][1][:8]))
    print('\n== tg (us per token, 1e6 / median of samples 3-5; lower is better)')
    R = [read_pass(d, want) for d in (p1, p2)]
    bad = [(i + 1, v) for i, (vals, _, _) in enumerate(R) for v in ITEMS if v not in vals]
    if bad:
        print('  INVALID: missing or invalid %s' % bad)
        return
    med = [vals for vals, _, _ in R]
    tails = [t for _, t, _ in R]
    print('  per token, pass 1 | pass 2 | shift   [samples 3-5 spread]')
    for it in ITEMS:
        print('    %-4s %10.3f | %10.3f | %.3f   [%.2f | %.2f]' % (it, med[0][it], med[1][it], abs(med[0][it] - med[1][it]), tails[0][it], tails[1][it]))
    sh = lambda it: abs(med[0][it] - med[1][it])
    aa = [abs(m['e5'] - m['ea5']) for m in med]
    res = lambda a, b: [max(aa[i], sh('e5'), sh(a), sh(b), tails[i][a], tails[i][b]) for i in range(2)]
    diff = lambda a, b: [m[a] - m[b] for m in med]
    word = {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}
    v = {}
    for label, a, b in (('large map on S5   b5 - e5', 'b5', 'e5'), ('large map on S7   b7 - e7', 'b7', 'e7'),
                        ('small map on S5   s5 - e5', 's5', 'e5'), ('small map on S7   s7 - e7', 's7', 'e7'),
                        ('empty        e7 - e5', 'e7', 'e5'), ('large map S7 - S5  b7 - b5', 'b7', 'b5'),
                        ('small map S7 - S5  s7 - s5', 's7', 's5'), ('A/A          ea5 - e5', 'ea5', 'e5')):
        d, r = diff(a, b), res(a, b)
        bey = 1 if all(x > y for x, y in zip(d, r)) else -1 if all(-x > y for x, y in zip(d, r)) else 0
        v[(a, b)] = bey
        print('  %-30s %s  (resolution %s) %s' % (label, ' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in r), word[bey]))
    for i, m in enumerate(med):
        print('  pass %d: large map gain %.1f us per token (%.1f%% of its cost on S5, %.1f); as a difference of costs %.1f; small map %+.1f'
              % (i + 1, m['b5'] - m['b7'], 100 * (m['b5'] - m['b7']) / (m['b5'] - m['e5']), m['b5'] - m['e5'],
                 (m['b5'] - m['e5']) - (m['b7'] - m['e7']), m['s7'] - m['s5']))
    print('  per delivery (us), pass 1 | pass 2:')
    for it in ('b5', 'b7', 's5', 's7'):
        print('    %-3s %s' % (it, ' | '.join('%d deliveries, %.1f us each, skipped %s' % (R[i][2][it][0], R[i][2][it][1] / R[i][2][it][0], R[i][2][it][3]) for i in range(2))))
    print('  statements:')
    print('   1. empty unchanged (e7 - e5 within): %s' % ('yes' if v[('e7', 'e5')] == 0 else 'NO (the costs\' difference reported too)'))
    print('   2. S7 gains on the large map (b7 below b5 beyond): %s' % ('yes' if v[('b7', 'b5')] == -1 else 'no'))
    print('   3. the small map (s7 - s5, reported): %s' % word[v[('s7', 's5')]])
    reg = [k for k in (('b7', 'b5'), ('s7', 's5')) if v[k] == 1]
    print('   4. regression: %s' % ('YES (%s): S7 not kept as built' % reg if reg else 'none'))
    print('  bound: about 0.05-0.07 s per tg128 run on the large map; per delivery 7.2-7.8 ms toward 0.3-0.5 ms')


main()
