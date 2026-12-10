#!/usr/bin/env python3
"""P4 (12-11): kernel sslsniff probed past endbr64 on the unchanged kernel (P4-PREDICTIONS.md). Usage: analyze_p4.py <raw dir>"""
import collections, math, os, statistics, sys
sys.path.insert(0, '/home/y/src/bpftime-x86-runs/paper-20261124/harness')
sys.path.insert(0, '/home/y/src/livepatch-endbr/session')
from analyze_c2 import index, pairs, tci
from analyze_u1 import effect, load
from analyze_eb import fieller
KB0 = 'K+SSLSNIFF_PB_WAKEUP=32'; KB4 = 'K@S4off+SSLSNIFF_PB_WAKEUP=32+SSLSNIFF_FUNC_OFFSET=4'; KB0O = 'K@S4off+SSLSNIFF_PB_WAKEUP=32+SSLSNIFF_FUNC_OFFSET=0'
SH = {KB0: 'Kb0', KB4: 'Kb4', KB0O: 'Kb0off'}; sh = lambda l: SH.get(l, l)
x_of = lambda r, b: (1 / r['rps'] - 1 / b['rps']) * 1e6 / 2
def main(d):
    _, rows = load(os.path.join(d, 'rows.jsonl')); by = index(rows)
    bad = [r for r in rows if not r.get('valid')]
    print(f'rows {len(rows)}; pairs {len(by)}; invalid:', dict(collections.Counter((sh(r['leg']), tuple(r.get('invalid_reason') or [])) for r in bad)) or 'none')
    tr = [(k, x_of(v[KB0], v['B']) - x_of(v[KB4], v['B']), x_of(v[KB0], v['B']) - x_of(v['L3port'], v['B'])) for k, v in sorted(by.items()) if all(l in v for l in ('B', KB0, KB4, 'L3port'))]
    dl, hl = [t[1] for t in tr], [t[2] for t in tr]
    m, lo, hi, _ = tci(dl, 0.95); mh, loh, hih, _ = tci(hl, 0.95); s, slo, shi = fieller(dl, hl)
    print(f'Q1 Delta4 = x(Kb0)-x(Kb4): {m:.3f} [{lo:.3f}, {hi:.3f}] us/event, n={len(dl)}; band [0.95, 1.30]: {"HOLDS" if 0.95 <= m <= 1.30 else "MISS"}')
    print(f'   H = x(Kb0)-x(L3port): {mh:.3f} [{loh:.3f}, {hih:.3f}]')
    print(f'Q2 Delta4/H: {s:.3f} Fieller [{slo:.3f}, {shi:.3f}]; band [0.50, 0.66]: {"HOLDS" if 0.50 <= s <= 0.66 else "MISS"}')
    e = effect(pairs(by, KB0O, KB0)); g90 = e.get('gmr90') or e['gmr95']
    print(f'Q3 Kb0off/Kb0: {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}] n={e["n"]}; 90% {g90}; equivalent +-1.5%: {"HOLDS" if 0.985 < g90[0] and g90[1] < 1.015 else "MISS"}')
    e = effect(pairs(by, 'Dallpc', KB4))
    print(f'Q4 Dallpc/Kb4: {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}]; band [1.00, 1.10]: {"HOLDS" if 1.00 <= e["gmr"] <= 1.10 else "MISS"}')
    print(f'Q5 delivery: {"HOLDS" if not bad else "MISS"} ({len(bad)} invalid rows)')
    print('descriptive (GMR [95%], dx us/event):')
    for a, b in [(KB4, KB0), ('Dallpc', KB0), ('L3port', KB4), ('Dallpc', 'L3port')]:
        e = effect(pairs(by, a, b)); print(f'  {sh(a)}/{sh(b)} {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}] dx {e["dx"]:+.3f} [{e["dx95"][0]:+.3f}, {e["dx95"][1]:+.3f}] n={e["n"]}')
    for leg in ['B', KB0, KB4, KB0O, 'L3port', 'Dallpc']:
        xs = [x_of(v[leg], v['B']) for v in by.values() if leg in v and 'B' in v and leg != 'B']
        if xs: print(f'  x({sh(leg)}) = {statistics.fmean(xs):.3f} us/event (n={len(xs)})')
if __name__ == '__main__': main(sys.argv[1])
