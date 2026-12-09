#!/usr/bin/env python3
"""RULES-s6.md: the timed reading of step S6, as committed before the runs.
usage: analyze_s6.py LUDI_P1 LUDI_P2 LLAMA_P1 LLAMA_P2 S6_BUILD
  LUDI_* = run_s6.sh output directories of the ludi part of a pass, LLAMA_* = of its tg/ppk part
  (out/s6-<pass>-*), S6_BUILD = the frozen S6 build.
Validity per run: rc 0, the right build's md5s, no override line; for the 1534 items the routing
log line (one emit call, none counted, none left) and G3 from rec.json (identities, FAULTS and
UNACCOUNTED_MAX 0; ludi ATTEMPTS = 176,865,280; tg, ppk ATTEMPTS equal on both builds in a pass).
ludi: lud's ms; tg, ppk: us per token = 1e6 / median of samples 3-5 (tokens/s).
Per cell: medians, resolution, the rules' statements and bounds; ppk's kept share."""
import hashlib, json, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B3 = W + '/builds/s3-6fb19426b'
ITEMS = ('e3', 'ea3', 'e6', 'm3', 'm6')
LUDI_ATTEMPTS = 176865280
BOUND = {'ludi': '5.22 ms, 41% of 1534 (K6 inlsm; word smid & 7, on the 12-06 build)',
         'tg': '297-344 us per token, 17-20% (K6 inlsm)',
         'ppk': 'none (the kept-path regression cell)'}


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


def stream(out, cell, var, rep):
    p = os.path.join(out, 'run-%s-%s-%s' % (cell, var, rep), 'rec.json')
    try:
        return json.load(open(p)).get('status')
    except Exception:
        return None


def g3(st, cell):
    if st is None:
        return ['no rec.json']
    bad = []
    drops = sum(v for k, v in st.items() if k.startswith('DROP_') and k != 'DROP_EXIT_QUEUE_FULL')
    if st['ATTEMPTS'] != st['RESERVED'] + st['OPEN'] + drops:
        bad.append('ATTEMPTS != RESERVED+OPEN+DROPs')
    if st['RESERVED'] != st['ENQUEUED'] + st['PENDING'] + st['LOST_PENDING_AT_EXIT'] + st['DROP_EXIT_QUEUE_FULL']:
        bad.append('RESERVED != ENQUEUED+PENDING+exit words')
    if st['FAULTS'] or st['UNACCOUNTED_MAX']:
        bad.append('FAULTS/UNACCOUNTED_MAX')
    if cell == 'ludi' and st['ATTEMPTS'] != LUDI_ATTEMPTS:
        bad.append('ATTEMPTS %s' % st['ATTEMPTS'])
    return bad


def read_pass(out, want, cell):
    vals, tails, attempts, kept = {}, {}, {}, {}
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
        if var[0] == 'm':
            if not re.search(r'recroute: 1 output calls made emit calls, 0 made count calls, 0 left to the trampoline', text):
                why.append('routing line')
            st = stream(out, c, var, rep)
            why += g3(st, cell)
            if st:
                attempts[var] = st['ATTEMPTS']
                kept[var] = (st['RESERVED'], st['ATTEMPTS'])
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
    if cell != 'ludi' and 'm3' in attempts and 'm6' in attempts and attempts['m3'] != attempts['m6']:
        print('  INVALID: ATTEMPTS differ between the builds: %s' % attempts)
        vals.pop('m3', None); vals.pop('m6', None)
    for k, (r, a) in sorted(kept.items()):
        print('    %s: kept %d of %d attempts (%.1f%%)' % (k, r, a, 100.0 * r / a if a else 0))
    return vals, tails


def main():
    lp1, lp2, tp1, tp2, s6 = sys.argv[1:6]
    want = {'3': (md5(B3 + '/runtime/agent/libbpftime-agent.so'), md5(B3 + '/runtime/syscall-server/libbpftime-syscall-server.so')),
            '6': (md5(s6 + '/runtime/agent/libbpftime-agent.so'), md5(s6 + '/runtime/syscall-server/libbpftime-syscall-server.so'))}
    print('== builds: S3 agent %s server %s; S6 agent %s server %s' % (want['3'][0][:8], want['3'][1][:8], want['6'][0][:8], want['6'][1][:8]))
    for cell, unit, dirs in (('ludi', 'ms per run, lud\'s timer', (lp1, lp2)),
                             ('tg', 'us per token, 1e6 / median of samples 3-5', (tp1, tp2)),
                             ('ppk', 'us per token, 1e6 / median of samples 3-5', (tp1, tp2))):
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
        aa = [abs(m['e3'] - m['ea3']) for m in med]
        def res(a, b):
            return [max(aa[i], sh('e3'), sh(a), sh(b), *(() if cell == 'ludi' else (tails[i][a], tails[i][b]))) for i in range(2)]
        diff = lambda a, b: [m[a] - m[b] for m in med]
        word = {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}
        v = {}
        rows = [('cost of 1534 on S3  m3 - e3', 'm3', 'e3'), ('cost of 1534 on S6  m6 - e6', 'm6', 'e6'),
                ('empty        e6 - e3', 'e6', 'e3'), ('S6 against S3  m6 - m3', 'm6', 'm3'),
                ('A/A          ea3 - e3', 'ea3', 'e3')]
        for label, a, b in rows:
            d, r = diff(a, b), res(a, b)
            bey = 1 if all(x > y for x, y in zip(d, r)) else -1 if all(-x > y for x, y in zip(d, r)) else 0
            v[(a, b)] = bey
            print('  %-30s %s  (resolution %s) %s' % (label, ' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in r), word[bey]))
        for i, m in enumerate(med):
            c = m['m3'] - m['e3']
            print('  pass %d: gain %.3f = %.1f%% of 1534\'s cost on S3 (%.3f)' % (i + 1, m['m3'] - m['m6'], 100 * (m['m3'] - m['m6']) / c if c else float('nan'), c))
        print('  statements:')
        print('   1. empty unchanged (e6 - e3 within): %s' % ('yes' if v[('e6', 'e3')] == 0 else 'NO'))
        if cell != 'ppk':
            print('   2. S6 gains (m6 below m3 beyond): %s' % ('yes' if v[('m6', 'm3')] == -1 else 'no'))
        else:
            print('   3. the kept path (m6 - m3, reported): %s' % word[v[('m6', 'm3')]])
        print('   4. regression (m6 above m3 beyond): %s' % ('YES: S6 not kept as built' if v[('m6', 'm3')] == 1 else 'none'))
        print('  plan bound: %s' % BOUND[cell])


main()
