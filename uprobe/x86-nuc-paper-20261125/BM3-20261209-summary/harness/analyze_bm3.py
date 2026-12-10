#!/usr/bin/env python3
"""BM3 (12-09): three bare-metal sessions; per-session paired GMRs and between-session summary (plans/BM3-PREDICTIONS.md).
Usage: analyze_bm3.py <rows.jsonl> [<rows.jsonl> ...]"""
import collections, math, statistics, sys
from scipy import stats
from analyze_c2 import index, pairs, tci
from analyze_u1 import effect, load
KB = 'K+SSLSNIFF_PB_WAKEUP=32'
CS = 'Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1'
SIG = 'Dsigpc+BPFTIME_PROBE_READ_SIGNAL=1'
CSS = 'Dsigpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1+BPFTIME_PROBE_READ_SIGNAL=1'
SHORT = {KB: 'Kb', CS: 'Dallpc+CS', SIG: 'DsigS', CSS: 'DsigCSS'}
sh = lambda l: SHORT.get(l, l)
CONTRASTS = [('Dall', KB), ('Dallpc', KB), (CS, KB), (SIG, KB), (CSS, KB), ('Olpc', KB),
             (SIG, 'Dall'), (SIG, 'Dallpc'), (CS, 'Dallpc'), (CSS, CS), (CS, 'Olpc'), ('Dallpc', 'Dall')]
per = collections.defaultdict(list)
for path in sys.argv[1:]:
    allrows, rows = load(path); by = index(rows)
    print(f'== {path}: rows {len(rows)}, invalid', dict(collections.Counter(r['leg'] for r in rows if not r.get('valid'))) or 'none')
    for a, b in CONTRASTS:
        e = effect(pairs(by, a, b))
        if not e['n']: continue
        lo90, hi90 = e['gmr90']; per[(a, b)].append(e['gmr'])
        print(f'  {sh(a):10s}/{sh(b):10s} {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}] 90% [{lo90:.4f}, {hi90:.4f}]'
              f'  dx {e["dx"]:+.3f} [{e["dx95"][0]:+.3f}, {e["dx95"][1]:+.3f}] n={e["n"]}')
    for leg in [KB, 'Dall', 'Dallpc', CS, SIG, CSS, 'Olpc']:
        rs = [r for r in rows if r['leg'] == leg]
        if rs: print(f'    audit {sh(leg):10s} del/exp min {min(r.get("del_over_exp", float("nan")) for r in rs):.5f}'
                     f'  unreported max {max(r.get("unreported_ev", 0) for r in rs)}  lost max {max(r.get("cnt", {}).get("lost", 0) for r in rs)}')
if len(sys.argv) > 2:
    print('\n== between sessions: mean of session log-GMRs, t interval (df = k-1) from the between-session SD; max/min')
    for (a, b), g in per.items():
        lv = [math.log(x) for x in g]; k = len(lv); m = statistics.fmean(lv); sd = statistics.stdev(lv)
        t = stats.t.ppf(0.975, k - 1); h = t * sd / math.sqrt(k)
        print(f'  {sh(a):10s}/{sh(b):10s} sessions {" ".join(f"{x:.4f}" for x in g)}  mean {math.exp(m):.4f} [{math.exp(m-h):.4f}, {math.exp(m+h):.4f}]'
              f'  SD {sd*100:.2f}%  max/min {max(g)/min(g):.4f}')
