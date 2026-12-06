#!/usr/bin/env python3
"""U1 (unified x86 session, 12-05): main-table ratios, headline contrasts and the Figure 1 stage ladder.

Usage: analyze_u1.py <rows.jsonl>
Pairing unit (round, rep); warm-up rows excluded; a pair only if both rows are valid. Effects: paired GMR with 95 % t-CI
(analyze_c2.effect); x = (1/rps_leg - 1/rps_B) 1e6 / 2 us per event (two SSL events per request), mean with 95 % t-CI.
"""
import collections, json, sys, statistics
from analyze_c2 import index, pairs, tci
from analyze_c2 import effect as _effect


def effect(prs):
    if len(prs) < 2:
        return dict(n=len(prs), gmr=float('nan'), gmr95=(float('nan'),) * 2, dx=float('nan'), dx95=(float('nan'),) * 2, p_ratio=float('nan'))
    return _effect(prs)

KB = 'K+SSLSNIFF_PB_WAKEUP=32'
CS = '+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1'
MAIN = ['K', 'O', 'L3port', 'Ol', 'Olpc', 'Dall', 'Dallpc', 'Dall' + CS, 'Dallpc+BPFTIME_CAREFUL=1', 'Dallpc' + CS,
        'Dallpc+BPFTIME_DIAG_EXACT=1']
CONTRASTS = [('Dallpc' + CS, 'Olpc', 'headline: Tern+seccomp (checked) vs current bpftime (checked)'),
             ('Dall' + CS, 'Ol', 'unchecked: Tern+seccomp vs current bpftime'),
             ('Dallpc' + CS, 'Dallpc+BPFTIME_CAREFUL=1', 'cost of notification over careful (checked)'),
             ('Dallpc' + CS, 'Dallpc', 'cost of notification over plain caches (checked)'),
             ('Dallpc+BPFTIME_DIAG_EXACT=1', 'Dallpc' + CS, 'exact by system calls vs exact by notification'),
             ('Dallpc', 'Olpc', 'Tern vs current bpftime (checked)'),
             ('Dall', 'Ol', 'Tern vs current bpftime (unchecked)')]
LADDERS = [('kernel', 'K', ['K@S1', 'K@S2h', 'K@S2hm', 'K@S3'], ['K', KB]),
           ('current bpftime', 'Ol', ['Ol@S1', 'Ol@S2h', 'Ol@S2hm', 'Ol@S3'], ['Ol']),
           ('Tern', 'Dall', ['Dall@S1', 'Dall@S2h', 'Dall@S2hm', 'Dall@S3'], ['Dall']),
           ('Tern+seccomp', 'Dall' + CS, [f'Dall@{s}' + CS for s in ('S1', 'S2h', 'S2hm', 'S3')], ['Dall' + CS])]


def load(path):
    rows = [json.loads(l) for l in open(path)]
    return rows, [r for r in rows if not r.get('warmup') and r.get('kind', 'leg') in ('leg', None) and 'rps' in r]


def xs(by, leg):
    return [(1 / d[leg]['rps'] - 1 / d['B']['rps']) * 1e6 / 2 for k, d in sorted(by.items()) if leg in d and 'B' in d]


def main(path):
    allrows, rows = load(path)
    by = index(rows)
    legs = sorted({r['leg'] for r in rows})
    print(f'rows {len(rows)}; pairs (round, rep) {len(by)}')
    bad = collections.Counter(r['leg'] for r in rows if not r.get('valid'))
    print('invalid rows per leg:', dict(bad) if bad else 'none')
    reasons = collections.Counter(str(r.get('invalid') or r.get('problems') or r.get('reason')) for r in rows if not r.get('valid'))
    if reasons: print('  reasons:', dict(reasons))
    print('\n== main table: ratio to the batched kernel (GMR [95% CI], n)')
    for leg in MAIN:
        e = effect(pairs(by, leg, KB))
        e2 = effect(pairs(by, leg, 'K'))
        print(f'  {leg:44s} {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}] n={e["n"]}   vs stock K {e2["gmr"]:.4f}')
    print('\n== contrasts (GMR [95% CI]; dx us/event [95% CI])')
    for a, b, what in CONTRASTS:
        e = effect(pairs(by, a, b))
        print(f'  {what}\n    {a} / {b}: {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}]  '
              f'dx {e["dx"]:+.3f} [{e["dx95"][0]:+.3f}, {e["dx95"][1]:+.3f}] n={e["n"]} p={e["p_ratio"]:.2g}')
    print('\n== Figure 1 ladder: extra time over untraced nginx, us per event (mean [95% CI]); segments = stage differences')
    for name, _, stages, finals in LADDERS:
        prev = 0.0; line = []
        for leg in stages + finals:
            v = xs(by, leg)
            if len(v) < 2: line.append(f'{leg}: n<2'); continue
            m, lo, hi, _ = tci(v, 0.95)
            line.append(f'{leg.split("+")[0] if "@" in leg else leg}: {m:.3f} [{lo:.3f},{hi:.3f}] (+{m - prev:.3f})')
            if leg in stages: prev = m
        print(f'  {name}:'); [print('    ' + l) for l in line]
    print('\n== stage segments, paired differences (us/event [95% CI])')
    for name, _, stages, finals in LADDERS:
        seq = stages + finals[:1]
        lo_leg = 'B'
        for leg in seq:
            prs = pairs(by, leg, lo_leg) if lo_leg != 'B' else pairs(by, leg, 'B')
            e = effect(prs)
            print(f'  {name:16s} {leg:52s} - {lo_leg:22s} {e["dx"]:+.3f} [{e["dx95"][0]:+.3f}, {e["dx95"][1]:+.3f}]')
            lo_leg = leg


if __name__ == '__main__':
    main(sys.argv[1])
