#!/usr/bin/env python3
"""RULES-s10.md: the timed reading of step S10, as written before the runs (from ../s8/analyze_s8.py).
usage: analyze_s10.py P1 P2   (run_s10.sh output directories, out/s10-<pass>-*)
Validity per process: rc 0, the right build's md5s, the override count (csg 1, others 0); for the 1534
items the identities from rec.json: every attempt in one status term (ATTEMPTS = RESERVED + the DROP
terms), ENQUEUED = CONSUMED = records received, no fault, UNACCOUNTED_MAX 0; ATTEMPTS equal to the
probe's executions on csg, hot and lud. The empty items (hot e7, ea7, e10) have no stream.
Metric per process: csg MB-METRIC ms, hot Region-ms, lud Time consumed (ms), tg us per token
(1e6 / median of samples 3-5). Per cell and pass: medians; resolution = |ma7 - m7| of that pass (tg:
also the samples 3-5 spread of m7 and m10); S10 - S7 = m10 - m7, beyond when both passes exceed their
resolution with the same sign."""
import hashlib, json, os, re, statistics, sys

W = '/home/jetson/src/bpftime-gpu-work'
B = {'S7': W + '/builds/s7-15199111a', 'S10': W + '/builds/' + os.environ.get('S10_BUILD', 's10')}
ITEMS = ('m7', 'ma7', 'm10')
EITEMS = ('e7', 'ea7', 'e10')
CELLS = ('csg', 'hot', 'ludi', 'tg')
ATT = {'csg': 5963776, 'hot': 946688000, 'ludi': 176865280}
DROPS = ('DROP_FULL', 'DROP_CLOSED', 'DROP_SIZE', 'DROP_ALIGN', 'DROP_UNROUTED', 'DROP_NO_ROOM', 'DROP_NORING')
UNIT = {'csg': 'ms', 'hot': 'ms', 'ludi': 'ms', 'tg': 'us/token'}
S7_DELIV = {'hot': 10, 'ludi': 6}


def md5(p):
    return hashlib.md5(open(p, 'rb').read()).hexdigest()


def build_of(var):
    return 'S10' if var.endswith('10') else 'S7'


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
        if cell not in CELLS or var not in ITEMS + EITEMS:
            continue
        empty = var in EITEMS
        why = []
        m = re.search(r'agent=([0-9a-f]{32}) server=([0-9a-f]{32})', text)
        if not m or (m.group(1), m.group(2)) != want[build_of(var)]:
            why.append('build md5')
        if 'client_rc=0' not in text or 'server_rc=0' not in text or not re.search(r' rc=0 ', text):
            why.append('rc')
        if not re.search(r' VALID ', text):
            why.append('driver: overrides or rc')
        n = re.search(r'^\S+ \((\S+)\) start:', text)
        rd = W + '/runs/' + n.group(1) if n else None
        rec, st = None, {}
        if not empty:
            try:
                rec = json.load(open(rd + '/rec.json'))
            except (OSError, ValueError, TypeError):
                why.append('no rec.json')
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


def table(P, cell, items, invalid, rec_ok):
    med, res = [], []
    for i, R in enumerate(P):
        m = {}
        for var in items:
            rows = R.get((cell, var), [])
            invalid += [(i + 1, cell, var, r['rep'], r['why']) for r in rows if not r['ok']]
            good = [r for r in rows if r['ok']]
            m[var] = statistics.median([r['v'] for r in good]) if good else None
            recs = sorted(set(r['records'] for r in good if r['records'] is not None))
            dl = [r['deliv'] for r in good if r['deliv'] is not None]
            print('  pass %d %-4s n %2d/%2d  median %10.3f  records %s  DELIVERIES %s'
                  % (i + 1, var, len(good), len(rows), m[var] if m[var] is not None else float('nan'),
                     (recs if len(recs) <= 3 else '%d..%d (%d values)' % (recs[0], recs[-1], len(recs))) if recs else '-',
                     '%d..%d' % (min(dl), max(dl)) if dl else '-'))
            rec_ok[(i, cell, var)] = [r['records'] for r in good]
            rec_ok[(i, cell, var, 'd')] = [r['deliv'] for r in good]
            if cell == 'tg':
                m[var + '_spread'] = max([r['spread'] for r in good]) if good else None
        med.append(m)
        a, b = items[0], items[1]
        aa = abs(m[b] - m[a]) if None not in (m[b], m[a]) else float('nan')
        res.append(aa if cell != 'tg' else max(aa, m[a + '_spread'] or 0, m[items[2] + '_spread'] or 0))
    d = [m[items[2]] - m[items[0]] for m in med]
    bey = 1 if all(x > y for x, y in zip(d, res)) else -1 if all(-x > y for x, y in zip(d, res)) else 0
    return med, res, d, bey


def main():
    p1, p2 = sys.argv[1:3]
    want = {k: (md5(b + '/runtime/agent/libbpftime-agent.so'), md5(b + '/runtime/syscall-server/libbpftime-syscall-server.so')) for k, b in B.items()}
    print('== builds: S7 agent %s server %s; S10 (%s) agent %s server %s'
          % (want['S7'][0][:8], want['S7'][1][:8], B['S10'], want['S10'][0][:8], want['S10'][1][:8]))
    P = [read_pass(d, want) for d in (p1, p2)]
    word = {1: 'BEYOND (+, S10 slower)', -1: 'BEYOND (-, S10 faster)', 0: 'within'}
    verdict, rec_ok, invalid, diff = {}, {}, [], {}
    for cell in CELLS:
        print('\n== %s (%s; lower is better)' % (cell, UNIT[cell]))
        med, res, d, bey = table(P, cell, ITEMS, invalid, rec_ok)
        verdict[cell] = bey
        diff[cell] = (d, res)
        print('  A/A ma7 - m7: %s' % ' / '.join('%+.3f' % (m['ma7'] - m['m7']) for m in med))
        print('  S10 - S7 m10 - m7: %s  (resolution %s) %s' % (' / '.join('%+.3f' % x for x in d), ' / '.join('%.3f' % x for x in res), word[bey]))
        if cell == 'tg':
            print('  samples 3-5 spread m7 / m10: %s' % ' | '.join('%.2f / %.2f' % (m['m7_spread'], m['m10_spread']) for m in med))
    print('\n== hot, empty probe (attribution only)')
    emed, eres, ed, ebey = table(P, 'hot', EITEMS, invalid, rec_ok)
    print('  A/A ea7 - e7: %s' % ' / '.join('%+.3f' % (m['ea7'] - m['e7']) for m in emed))
    print('  e10 - e7: %s  (resolution %s) %s' % (' / '.join('%+.3f' % x for x in ed), ' / '.join('%.3f' % x for x in eres), word[ebey]))
    if invalid:
        print('\n== INVALID processes: %s' % invalid)

    def all_(i_vars, cell, f, key=None):
        return all(f(x) for i in range(2) for v in i_vars for x in rec_ok[(i, cell, v) if key is None else (i, cell, v, key)])

    print('\n== statements')
    csg10 = all_(['m10'], 'csg', lambda x: x > 65536) and all_(['m10'], 'csg', lambda x: x > 12, 'd')
    csg7 = all_(['m7', 'ma7'], 'csg', lambda x: x == 32768)
    per = [(i + 1, x, y) for i in range(2) for x, y in zip(rec_ok[(i, 'csg', 'm10')], rec_ok[(i, 'csg', 'm10', 'd')])]
    print(' 1. csg delivers mid-run (S10 > 65,536 records and DELIVERIES > 12 in every valid process; S7 32,768): %s'
          % ('yes' if csg10 and csg7 else 'NO'))
    print('    per process (pass, records, DELIVERIES): %s' % per)
    hot_rec = all_(ITEMS, 'hot', lambda x: x == 32768)
    hot_dl = all_(['m10'], 'hot', lambda x: x == S7_DELIV['hot'], 'd') and all_(['m7', 'ma7'], 'hot', lambda x: x == S7_DELIV['hot'], 'd')
    print(' 2. hot: records 32,768 in every valid process: %s; DELIVERIES 10 in every valid process: %s; region %s'
          % ('yes' if hot_rec else 'NO', 'yes' if hot_dl else 'NO (a wrong prediction about hot\'s schedule)', word[verdict['hot']]))
    lud_rec = all_(ITEMS, 'ludi', lambda x: x == 32768)
    lud_dl = all_(ITEMS, 'ludi', lambda x: x == S7_DELIV['ludi'], 'd')
    lud_more = all_(['m10'], 'ludi', lambda x: x > S7_DELIV['ludi'], 'd')
    print(' 3. lud: records 32,768: %s; DELIVERIES 6: %s; time %s. tg %s'
          % ('yes' if lud_rec else 'NO', 'yes' if lud_dl else 'NO', word[verdict['ludi']], word[verdict['tg']]))
    reg = [c for c in ('tg', 'hot') if verdict[c] == 1]
    if verdict['ludi'] == 1 and not lud_more:
        reg.append('ludi')
    csg_more = any(x > 32768 for i in range(2) for x in rec_ok[(i, 'csg', 'm10')])
    if verdict['csg'] == 1 and not csg_more:
        reg.append('csg (slower without delivering more)')
    if invalid and any('terms' in ' '.join(w) or 'enqueued' in ' '.join(w) for _, _, _, _, w in invalid):
        reg.append('identity')
    print(' 4. regression: %s' % ('YES %s: S10 not kept' % reg if reg else 'none'))
    if verdict['csg'] == 1 and csg_more:
        print('    csg slower beyond resolution while delivering: the price of the deliveries (reported per buffer)')
    if verdict['ludi'] == 1 and lud_more:
        print('    lud slower beyond resolution while delivering more: read as csg')
    if not (csg10 and csg7) and not reg:
        print('    statement 1 failed with nothing slower: S10 not kept (adds nothing measurable)')
    if verdict['hot'] == 1:
        same = ebey == 1 and all(e >= 0.5 * m for e, m in zip(ed, diff['hot'][0]))
        print('    hot attribution: %s' % ('the difference comes with the build or the per-launch check (seen on the empty probe)'
                                         if same else 'not shown on the empty probe'))
    print('\nverdict: %s' % ('NOT KEPT (regression)' if reg else 'KEPT' if csg10 and csg7 else 'NOT KEPT (goal not reached)'))


main()
