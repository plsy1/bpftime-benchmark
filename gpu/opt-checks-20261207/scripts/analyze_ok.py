#!/usr/bin/env python3
"""RULES-ok.md: the optimization checks K1-K7.
usage: analyze_ok.py CELL DRIVER_LOG_PASS1 DRIVER_LOG_PASS2  (CELL ludi or tg)
Per pass: medians (lud ms over the item's processes; tg tokens/s, median of samples 3-5, as µs
per token); semantics of every run (sums, 1530l's check, 1534's identities); resolution (A/A
pair per pass, pass shift of empty); each check's differences and the rules' verdicts."""
import json, os, re, statistics, sys

cell, logs = sys.argv[1], sys.argv[2:]
THREADS = {'ludi': 176865280, 'tg': 24510464}[cell]
EXEC_LUD = 176865280

def runs_of(log):
    """[(item, rep, rc_ok, valid, value, rundir)] for this cell"""
    out, cur = [], None
    d = os.path.dirname(log)
    for l in open(log):
        m = re.match(r'===== UNIT (\S+):(\S+)#(\d+) \(', l)
        if m:
            cur = dict(cell=m.group(1), item=m.group(2), rep=m.group(3), val=None) if m.group(1) == cell else None
            continue
        if cur is None:
            continue
        m = re.match(r'===== UNIT \S+#\d+ rc=(\d+).* (VALID|INVALID)', l)
        if m:
            cur['ok'] = m.group(1) == '0' and m.group(2) == 'VALID'
            cur['dir'] = os.path.realpath(os.path.join(d, 'run-%s-%s-%s' % (cell, cur['item'], cur['rep'])))
            out.append(cur)
            continue
        m = re.match(r'\s+metric: Time consumed\(ms\): ([\d.]+)', l)
        if m and cell == 'ludi':
            cur['val'] = float(m.group(1))
        m = re.match(r'\s+"samples_ts": \[(.*)\]', l)
        if m and cell == 'tg':
            s = [float(x) for x in m.group(1).split(',')]
            cur['val'] = 1e6 / statistics.median(s[2:5] if len(s) >= 5 else s)  # µs per token (pre-check: -r 1)
    return out

def sums(rd):
    s = open(os.path.join(rd, 'server.log'), errors='replace').read()
    return {m.group(1): int(m.group(2)) for m in re.finditer(r'map (\w+) type 153\d: sum (\d+)', s)}

def stream(rd):
    p = os.path.join(rd, 'rec.json')
    return json.load(open(p))['status'] if os.path.exists(p) else None

def semantics(r, ref):
    """None if fine, else the reason; ref = the executions of one run"""
    it = r['item']
    if it in ('mo1531', 'o1531-nogate', 'o1531-cgate', 'o1531-sm', 'o1531-one', 'mo1531k', 'o1531k-sm',
              'mo1533', 'o1533-crow', 'o1533-weak'):
        s = sums(r['dir']).get('m')
        return None if s == ref else 'sum %s, executions %s' % (s, ref)
    if it in ('mo1530l', 'o1530l-reg'):
        s = sums(r['dir']).get('m_chk')
        return None if s == 0 else 'check sum %s' % s
    if it.startswith('mo1534') or it.startswith('o1534'):
        st = stream(r['dir'])
        if st is None:
            return 'no rec.json'
        drops = sum(v for k, v in st.items() if k.startswith('DROP_') and k != 'DROP_EXIT_QUEUE_FULL')
        bad = []
        if st['ATTEMPTS'] != ref: bad.append('ATTEMPTS %s != %s' % (st['ATTEMPTS'], ref))
        if st['ATTEMPTS'] != st['RESERVED'] + st['OPEN'] + drops: bad.append('ATTEMPTS != RESERVED+OPEN+DROPs')
        if st['RESERVED'] != st['ENQUEUED'] + st['PENDING'] + st['LOST_PENDING_AT_EXIT'] + st['DROP_EXIT_QUEUE_FULL']:
            bad.append('RESERVED != ENQUEUED+PENDING+exit words')
        if st['FAULTS'] or st['UNACCOUNTED_MAX']: bad.append('FAULTS/UNACCOUNTED')
        return '; '.join(bad) or None
    return None

passes = [runs_of(l) for l in logs]
print('== %s: %s' % (cell, ', '.join(logs)))
med = []
for i, rs in enumerate(passes):
    ref = EXEC_LUD
    if cell == 'tg':
        refs = [sums(r['dir']).get('m') for r in rs if r['item'] == 'mo1531' and r['ok']]
        ref = refs[0] if refs else None
    vals = {}
    for r in rs:
        why = None if r['ok'] else 'rc or override count'
        if why is None:
            why = semantics(r, ref)
        if why or r['val'] is None:
            print('  pass %d NOT READ %s#%s: %s' % (i + 1, r['item'], r['rep'], why or 'no value'))
            continue
        vals.setdefault(r['item'], []).append(r['val'])
    med.append({k: statistics.median(v) for k, v in vals.items()})
    print('  pass %d: %d runs, %d read; executions per run %s' % (i + 1, len(rs), sum(len(v) for v in vals.values()), ref))

U = 'ms' if cell == 'ludi' else 'µs/token'
print('\n== medians (%s) pass 1 | pass 2' % U)
for it in sorted(set().union(*med)):
    print('  %-14s %s' % (it, ' | '.join('%10.3f' % m[it] if it in m else '         -' for m in med)))

aa = [abs(m['empty'] - m['empty-aa']) for m in med]
shift = abs(med[0]['empty'] - med[1]['empty'])
print('\n== resolution: A/A %s %s; pass shift of empty %.3f' % (' / '.join('%.3f' % a for a in aa), U, shift))

def diff(a, b):
    return [m[a] - m[b] if a in m and b in m else None for m in med]

def beyond(d):
    """+1 / -1 if beyond resolution in both passes with the same sign, else 0"""
    if None in d:
        return 0
    if all(x > max(aa[i], shift) for i, x in enumerate(d)):
        return 1
    if all(-x > max(aa[i], shift) for i, x in enumerate(d)):
        return -1
    return 0

def show(label, a, b, base=None):
    d = diff(a, b)
    ns = ['%+.4f' % (x * (1e6 if cell == 'ludi' else 1e3) / THREADS) if x is not None else '-' for x in d]
    pct = ''
    if base:
        tot = diff(*base)
        pct = '  share ' + ' / '.join('%.0f%%' % (x / t * 100) if x is not None and t else '-' for x, t in zip(d, tot))
    b_ = beyond(d)
    print('  %-44s %s %s; ns/thread %s  %s%s' % (label, ' / '.join('%+.3f' % x if x is not None else '-' for x in d), U,
          ' / '.join(ns), {1: 'BEYOND (+)', -1: 'BEYOND (-)', 0: 'within'}[b_], pct))
    return b_

print('\n== maps against their zero points (drop %% = added / map time)')
for mp, z in (('mo1530', 'empty2'), ('mo1530l', 'empty2'), ('mo1531', 'empty'), ('mo1531k', 'empty'),
              ('mo1533', 'empty'), ('mo1534-absent', 'empty')):
    d = diff(mp, z)
    print('  %-14s vs %-7s %s %s  drop %s' % (mp, z, ' / '.join('%+.3f' % x if x is not None else '-' for x in d), U,
          ' / '.join('%.2f%%' % (x / m[mp] * 100) if x is not None else '-' for x, m in zip(d, med))))

print('\n== checks (a - b, pass 1 / pass 2)')
v = {}
v['K1'] = show('K1 mo1530l - o1530l-reg (carry in .reg)', 'mo1530l', 'o1530l-reg', ('mo1530l', 'empty2'))
show('   mo1530l - mo1530 (value used at exit)', 'mo1530l', 'mo1530')
v['K2a'] = show('K2 mo1531 - o1531-cgate (gate in .const)', 'mo1531', 'o1531-cgate', ('mo1531', 'empty'))
v['K2b'] = show('   o1531-cgate - o1531-nogate', 'o1531-cgate', 'o1531-nogate')
show('   mo1531 - o1531-nogate (the gate)', 'mo1531', 'o1531-nogate', ('mo1531', 'empty'))
v['K3a'] = show('K3 mo1531 - o1531-sm (one word per SM)', 'mo1531', 'o1531-sm', ('mo1531', 'empty'))
show('   mo1531 - o1531-one (one word)', 'mo1531', 'o1531-one', ('mo1531', 'empty'))
v['K3b'] = show('   o1531k-sm - mo1531k (lane key, per SM)', 'o1531k-sm', 'mo1531k', ('mo1531k', 'empty'))
v['K4'] = show('K4 mo1533 - o1533-crow (row from .const)', 'mo1533', 'o1533-crow', ('mo1533', 'empty'))
v['K5a'] = show('K5 mo1533 - o1533-weak', 'mo1533', 'o1533-weak', ('mo1533', 'empty'))
v['K5b'] = show('   mo1534-absent - o1534-weak', 'mo1534-absent', 'o1534-weak', ('mo1534-absent', 'empty'))
v['K6a'] = show('K6 mo1534-absent - o1534-inl', 'mo1534-absent', 'o1534-inl', ('mo1534-absent', 'empty'))
v['K6b'] = show('   o1534-inl - o1534-inlsm', 'o1534-inl', 'o1534-inlsm', ('mo1534-absent', 'empty'))
if cell == 'tg':
    show('K7 oe-jit - base (agent build)', 'oe-jit', 'base')
    show('   empty - oe-jit (the call)', 'empty', 'oe-jit')
    show('   empty - base (framework)', 'empty', 'base')
print('\n== verdict inputs for this cell: ' + ', '.join('%s %s' % (k, {1: '+', -1: '-', 0: '0'}[x]) for k, x in v.items()))
