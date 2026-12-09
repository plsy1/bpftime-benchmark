#!/usr/bin/env python3
"""RULES-s8.md (design section and A3): the timed reading of step S8, as written before the runs.
usage: analyze_s8.py P1 P2   (run_s8t.sh output directories, out/s8t-<pass>-*)
Validity per process: rc 0, the right build's md5s, the override count (csg 1, others 0), and the
1534 identities from rec.json: every attempt in one status term (ATTEMPTS = RESERVED + the DROP
terms), ENQUEUED = CONSUMED = records received, no fault, UNACCOUNTED_MAX 0; ATTEMPTS equal to the
probe's executions on csg, hot and lud.
Metric per process: csg MB-METRIC ms, hot Region-ms, lud Time consumed (ms), tg us per token
(1e6 / median of samples 3-5). Per cell and pass: medians of m7, ma7, m8; resolution = the A/A
difference |ma7 - m7| of that pass (tg: also the samples 3-5 spread of m7 and m8); S8 - S7 = m8 - m7,
beyond when both passes exceed their resolution with the same sign."""
import hashlib, json, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B = {'7': W + '/builds/s7-15199111a', '8': W + '/builds/s8-242f4264c'}
ITEMS = ('m7', 'ma7', 'm8')
CELLS = ('csg', 'hot', 'ludi', 'tg')
ATT = {'csg': 5963776, 'hot': 946688000, 'ludi': 176865280}
DROPS = ('DROP_FULL', 'DROP_CLOSED', 'DROP_SIZE', 'DROP_ALIGN', 'DROP_UNROUTED', 'DROP_NO_ROOM', 'DROP_NORING')
UNIT = {'csg': 'ms', 'hot': 'ms', 'ludi': 'ms', 'tg': 'us/token'}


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
    R = {}
    log = open(os.path.join(out, 'driver.log'), errors='replace').read()
    for name, text in blocks(log):
        item, rep = name.split('#')
        cell, var = item.split(':')
        if cell not in CELLS or var not in ITEMS:
            continue
        why = []
        m = re.search(r'agent=([0-9a-f]{32}) server=([0-9a-f]{32})', text)
        if not m or (m.group(1), m.group(2)) != want[var[-1]]:
            why.append('build md5')
        if 'client_rc=0' not in text or 'server_rc=0' not in text or not re.search(r' rc=0 ', text):
            why.append('rc')
        if not re.search(r' VALID ', text):
            why.append('driver: overrides or rc')
        n = re.search(r'^\S+ \((\S+)\) start:', text)
        rd = W + '/runs/' + n.group(1) if n else None
        rec = None
        try:
            rec = json.load(open(rd + '/rec.json'))
        except (OSError, ValueError, TypeError):
            why.append('no rec.json')
        st = {}
        if rec:
            st = rec.get('status') or {}
            if st.get('ATTEMPTS') != st.get('RESERVED', 0) + sum(st.get(k, 0) for k in DROPS):
                why.append('attempt terms')
            if not (st.get('ENQUEUED') == st.get('CONSUMED') == rec.get('records')):
                why.append('enqueued/consumed/received')
            if st.get('FAULTS') or st.get('UNACCOUNTED_MAX'):
                why.append('faults')
            if cell in ATT and st.get('ATTEMPTS') != ATT[cell]:
                why.append('ATTEMPTS %s' % st.get('ATTEMPTS'))
        v, spread = None, None
        if cell == 'tg':
            ms = re.findall(r'"samples_ts"\s*:\s*\[([^\]]*)\]', text)
            smp = [float(x) for x in ms[-1].split(',')] if ms else None
            if smp and len(smp) == 5:
                us = [1e6 / x for x in smp[2:5]]
                v, spread = 1e6 / statistics.median(smp[2:5]), max(us) - min(us)
        else:
            for pat in (r'MB-METRIC ms=([0-9.]+)', r'metric: Region-ms: ([0-9.]+)', r'metric: Time consumed\(ms\): ([0-9.]+)'):
                mm = re.search(pat, text)
                if mm:
                    v = float(mm.group(1))
                    break
        if v is None:
            why.append('no metric')
        R.setdefault((cell, var), []).append(dict(rep=int(rep), v=v, spread=spread, ok=not why, why=why,
                                                  records=rec.get('records') if rec else None,
                                                  deliv=st.get('DELIVERIES'), attempts=st.get('ATTEMPTS')))
    return R


def main():
    p1, p2 = sys.argv[1:3]
    want = {k: (md5(b + '/runtime/agent/libbpftime-agent.so'), md5(b + '/runtime/syscall-server/libbpftime-syscall-server.so')) for k, b in B.items()}
    print('== builds: S7 agent %s server %s; S8 agent %s server %s' % (want['7'][0][:8], want['7'][1][:8], want['8'][0][:8], want['8'][1][:8]))
    P = [read_pass(d, want) for d in (p1, p2)]
    word = {1: 'BEYOND (+, S8 slower)', -1: 'BEYOND (-, S8 faster)', 0: 'within'}
    verdict, rec_ok = {}, {}
    invalid = []
    for cell in CELLS:
        print('\n== %s (%s; lower is better)' % (cell, UNIT[cell]))
        med, res = [], []
        for i, R in enumerate(P):
            m = {}
            for var in ITEMS:
                rows = R.get((cell, var), [])
                bad = [r for r in rows if not r['ok']]
                invalid += [(i + 1, cell, var, r['rep'], r['why']) for r in bad]
                good = [r for r in rows if r['ok']]
                m[var] = statistics.median([r['v'] for r in good]) if good else None
                recs = sorted(set(r['records'] for r in good))
                dl = [r['deliv'] for r in good]
                print('  pass %d %-4s n %2d/%2d  median %10.3f  records %s  DELIVERIES %s'
                      % (i + 1, var, len(good), len(rows), m[var] if m[var] is not None else float('nan'),
                         recs if len(recs) <= 3 else '%d..%d (%d values)' % (recs[0], recs[-1], len(recs)),
                         '%d..%d' % (min(dl), max(dl)) if dl else '-'))
                rec_ok[(i, cell, var)] = [r['records'] for r in good]
                rec_ok[(i, cell, var, 'd')] = [r['deliv'] for r in good]
                if cell == 'tg':
                    m[var + '_spread'] = max([r['spread'] for r in good]) if good else None
            med.append(m)
            aa = abs(m['ma7'] - m['m7']) if None not in (m['ma7'], m['m7']) else float('nan')
            r_ = aa if cell != 'tg' else max(aa, m['m7_spread'] or 0, m['m8_spread'] or 0)
            res.append(r_)
        d = [m['m8'] - m['m7'] for m in med]
        bey = 1 if all(x > y for x, y in zip(d, res)) else -1 if all(-x > y for x, y in zip(d, res)) else 0
        aa_d = [m['ma7'] - m['m7'] for m in med]
        verdict[cell] = bey
        print('  A/A ma7 - m7: %s' % ' / '.join('%+.3f' % x for x in aa_d))
        print('  S8 - S7 m8 - m7: %s  (resolution %s) %s' % (' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in res), word[bey]))
        if cell == 'tg':
            print('  samples 3-5 spread m7 / m8: %s' % ' | '.join('%.2f / %.2f' % (m['m7_spread'], m['m8_spread']) for m in med))
    if invalid:
        print('\n== INVALID processes: %s' % invalid)
    print('\n== statements')
    csg8 = all(x > 65536 for i in range(2) for x in rec_ok[(i, 'csg', 'm8')]) and all(x > 12 for i in range(2) for x in rec_ok[(i, 'csg', 'm8', 'd')])
    csg7 = all(x == 32768 for i in range(2) for v in ('m7', 'ma7') for x in rec_ok[(i, 'csg', v)])
    print(' 1. csg delivers mid-run (S8 > 65,536 records and DELIVERIES > 12 in every valid process; S7 32,768): %s'
          % ('yes' if csg8 and csg7 else 'NO'))
    hot_same = all(x == 32768 for i in range(2) for v in ITEMS for x in rec_ok[(i, 'hot', v)])
    print(' 2. hot: records equal S7\'s (32,768 in every valid process): %s; region %s' % ('yes' if hot_same else 'NO', word[verdict['hot']]))
    print(' 3. lud %s; tg %s (records and DELIVERIES above)' % (word[verdict['ludi']], word[verdict['tg']]))
    reg = [c for c in ('tg', 'hot') if verdict[c] == 1]
    if verdict['csg'] == 1 and not csg8:
        reg.append('csg (slower without delivering)')
    if invalid and any('terms' in ' '.join(w) or 'enqueued' in ' '.join(w) for _, _, _, _, w in invalid):
        reg.append('identity')
    print(' 4. regression: %s' % ('YES %s: S8 stops' % reg if reg else 'none'))
    if verdict['csg'] == 1 and csg8:
        print('    csg slower beyond resolution while delivering: the price of the deliveries (reported per buffer)')


main()
