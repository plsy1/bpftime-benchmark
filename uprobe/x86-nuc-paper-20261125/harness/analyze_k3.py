#!/usr/bin/env python3
"""K3 (12-09): kind 3 by the kernel's fault report (c1-hidden-tax/kind3/PREDICTIONS-k3.md). Usage: analyze_k3.py <rows.jsonl>
Same pairing and effects as analyze_u1.py; TOST +-1.5% on the log ratio for C1 (90% CI inside [0.985, 1.015])."""
import collections, json, math, sys
from analyze_c2 import index, pairs, tci
from analyze_u1 import effect, load, xs
KB = 'K+SSLSNIFF_PB_WAKEUP=32'
SIG = 'Dsigpc+BPFTIME_PROBE_READ_SIGNAL=1'
CSS = 'Dsigpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1+BPFTIME_PROBE_READ_SIGNAL=1'
LEGS = ['Dall', 'Dallpc', 'Dsigpc', SIG, CSS]
def tost90(prs):
    lv = [math.log(a / b) for a, b in ((p[0]['rps'], p[1]['rps']) if isinstance(p, tuple) else (p['a'], p['b']) for p in prs)]
    m, lo, hi, _ = tci(lv, 0.90)
    return math.exp(lo), math.exp(hi)
def main(path):
    allrows, rows = load(path)
    by = index(rows)
    print(f'rows {len(rows)}; pairs {len(by)}; invalid', dict(collections.Counter(r['leg'] for r in rows if not r.get('valid'))) or 'none')
    print('\n== ratio to the batched kernel (GMR [95% CI]); extra us/event over untraced nginx')
    for leg in LEGS:
        e = effect(pairs(by, leg, KB)); v = xs(by, leg); m, lo, hi, _ = tci(v, 0.95)
        print(f'  {leg:80s} {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}] n={e["n"]}   x {m:.3f} [{lo:.3f}, {hi:.3f}]')
    v = xs(by, KB); m, lo, hi, _ = tci(v, 0.95); print(f'  {KB:80s} x {m:.3f} [{lo:.3f}, {hi:.3f}]')
    print('\n== contrasts')
    for a, b, what in [('Dsigpc', 'Dallpc', 'C1 new build, switch off, vs Dallpc (TOST 1.5%)'),
                       (SIG, 'Dall', 'C2 signal checks vs no checks'),
                       (SIG, 'Dsigpc', 'signal checks vs process_vm_readv checks, same binary'),
                       ('Dallpc', 'Dall', 'process_vm_readv checks vs no checks (U1: 0.910)'),
                       (CSS, SIG, 'careful + notification on top of signal checks')]:
        prs = pairs(by, a, b); e = effect(prs)
        extra = ''
        if what.startswith('C1'):
            lo90, hi90 = e['gmr90']
            extra = f'  90% CI [{lo90:.4f}, {hi90:.4f}] -> {"equivalent" if lo90 > 0.985 and hi90 < 1.015 else "not shown equivalent"}'
        print(f'  {what}\n    {a} / {b}: {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}]  dx {e["dx"]:+.3f} [{e["dx95"][0]:+.3f}, {e["dx95"][1]:+.3f}] n={e["n"]}{extra}')
    print('\n== audit (rows): delivered/expected, unreported events, lost')
    for leg in [KB] + LEGS:
        rs = [r for r in rows if r['leg'] == leg]
        print(f'  {leg:80s} del/exp min {min(r.get("del_over_exp", float("nan")) for r in rs):.5f}  unreported max {max(r.get("unreported_ev", 0) for r in rs)}  lost max {max(r.get("cnt", {}).get("lost", 0) for r in rs)}')
if __name__ == '__main__':
    main(sys.argv[1])
