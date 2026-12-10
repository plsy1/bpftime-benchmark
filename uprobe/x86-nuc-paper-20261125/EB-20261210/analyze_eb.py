#!/usr/bin/env python3
"""EB (12-10): bare-metal endbr64 single step vs emulation (EB-PREDICTIONS.md). Written and hashed before the run.
Usage:
  analyze_eb.py --audit <EBaudit0 dir> <EBaudit1 dir>   exit 1 unless the audit criteria (M3) hold
  analyze_eb.py --smoke <EBsmoke dir>                    exit 1 unless every smoke row is valid and emu checks pass
  analyze_eb.py <EB dir> [--entries E]                   main analysis; E = probed entries per event from the audit
Per-event cost x = (1/rps - 1/rps_B) * 1e6 / 2 (two events per request). Pairing unit (round, rep), warm-up dropped;
complete-pair rule: an invalid row removes only the pairs that use it."""
import collections, json, math, os, random, re, statistics, sys
sys.path.insert(0, '/home/y/src/bpftime-x86-runs/paper-20261124/harness')
from scipy import stats
from analyze_c2 import index, pairs, tci
from analyze_u1 import effect, load

KB0, KB1 = 'K+SSLSNIFF_PB_WAKEUP=32+ENDBR_EMU=0', 'K+SSLSNIFF_PB_WAKEUP=32+ENDBR_EMU=1'
K0, K1 = 'K+ENDBR_EMU=0', 'K+ENDBR_EMU=1'
CS = 'Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1'
SHORT = {KB0: 'Kb0', KB1: 'Kb1', K0: 'K0', K1: 'K1', CS: 'DallpcCS'}
sh = lambda l: SHORT.get(l, l)
MICRO_DIFF_US = (1392 - 479) / 1000  # single-stepped vs emulated probe, bare-metal microbenchmark (trap SUMMARY)
H_C2 = 1.920


def rows_of(d):
    return [json.loads(l) for l in open(os.path.join(d, 'rows.jsonl'))]


def bt_counts(d):
    txt = open(os.path.join(d, 'audit-bpftrace.txt')).read()
    return {k: int(v) for k, v in re.findall(r'@(\w+): (\d+)', txt)}


def emu_ok(r):
    return r.get('valid') and 'emu_manip' not in (r.get('invalid_reason') or [])


def audit(d0, d1):
    ok, entries = True, []
    for m, d in ((0, d0), (1, d1)):
        rs = [r for r in rows_of(d) if r.get('leg', '').startswith('K') and not r.get('warmup')]
        c = bt_counts(d)
        if len(rs) != 1:
            print(f'mode {m}: expected one K row, got {len(rs)}'); ok = False; continue
        r = rs[0]
        rw = next((s['run_cnt'] for s in r.get('bpf_stats', []) if s['prog'] == 'probe_SSL_rw_enter'), None)
        req = r.get('req_nginx') or 0
        pre, emu = c.get('prexol', 0), c.get('emu', 0)
        print(f'mode {m}: valid={r.get("valid")} reasons={r.get("invalid_reason")} conv_d={r.get("emu_converted_d1")} '
              f'an_d={r.get("emu_analyzed_d1")} rw_enter={rw} req={req} prexol={pre} emu={emu} '
              f'other prexol={c.get("prexol_other", 0)} emu={c.get("emu_other", 0)}')
        if not (emu_ok(r) and rw and req):
            ok = False; continue
        hit, miss = (pre, emu) if m == 0 else (emu, pre)
        f1, f2 = hit / rw, rw / req
        print(f'  path/rw_enter {f1:.4f} (want 0.99-1.01), other path {miss} (want 0), rw_enter/req {f2:.3f} (want 2.95-3.05)')
        ok &= 0.99 <= f1 <= 1.01 and miss == 0 and 2.95 <= f2 <= 3.05
        entries.append(rw / (2 * req))
    if entries:
        print(f'probed entries per event: {statistics.fmean(entries):.4f}')
    print('AUDIT', 'PASS' if ok else 'FAIL')
    return ok


def smoke(d):
    rs = [r for r in rows_of(d) if 'rps' in r and not r.get('warmup')]
    legs = {r['leg'] for r in rs}
    ok = len(rs) == 10 and all(r.get('valid') for r in rs)
    for r in rs:
        extra = ''
        if 'ENDBR_EMU' in r['leg']:
            extra = f' conv_d1={r.get("emu_converted_d1")} conv_d2={r.get("emu_converted_d2")} an_d1={r.get("emu_analyzed_d1")} reset={r.get("emu_reset")}'
        print(f'{sh(r["leg"]):10s} valid={r.get("valid")} {r.get("invalid_reason")} rps={r.get("rps"):.0f} del/exp={r.get("del_over_exp")}{extra}')
    print(f'rows {len(rs)} legs {len(legs)}; SMOKE', 'PASS' if ok else 'FAIL')
    return ok


def x_of(r, b):
    return (1 / r['rps'] - 1 / b['rps']) * 1e6 / 2


def triples(by):
    out = []
    for k in sorted(by):
        d = by[k]
        if all(l in d for l in ('B', KB0, KB1, 'L3port')):
            out.append((k, x_of(d[KB0], d['B']) - x_of(d[KB1], d['B']), x_of(d[KB0], d['B']) - x_of(d['L3port'], d['B'])))
    return out


def fieller(a, b, level=0.95):
    """CI for mean(a)/mean(b), paired samples (Fieller with covariance)."""
    n = len(a); ma, mb = statistics.fmean(a), statistics.fmean(b)
    va, vb = statistics.variance(a) / n, statistics.variance(b) / n
    cab = sum((x - ma) * (y - mb) for x, y in zip(a, b)) / (n - 1) / n
    t = stats.t.ppf(0.5 + level / 2, n - 1)
    A = mb * mb - t * t * vb; B = ma * mb - t * t * cab; C = ma * ma - t * t * va
    disc = B * B - A * C
    if A <= 0 or disc < 0:
        return ma / mb, float('nan'), float('nan')
    return ma / mb, (B - math.sqrt(disc)) / A, (B + math.sqrt(disc)) / A


def main(d, entries):
    allrows, rows = load(os.path.join(d, 'rows.jsonl'))
    by = index(rows)
    print(f'rows {len(rows)}; pairs (round, rep) {len(by)}')
    bad = [r for r in rows if not r.get('valid')]
    print('invalid rows:', dict(collections.Counter((sh(r['leg']), tuple(r.get('invalid_reason') or [])) for r in bad)) or 'none')
    for r in bad:
        print(f'  excluded {sh(r["leg"])} round {r["round"]} rep {r["rep"]} pred_leg {sh(r.get("pred_leg") or "")}')
    tr = triples(by)
    dl, hl = [t[1] for t in tr], [t[2] for t in tr]
    m, lo, hi, _ = tci(dl, 0.95); mh, loh, hih, _ = tci(hl, 0.95)
    print(f'\n== P1 Delta = x(Kb0) - x(Kb1): {m:.3f} [{lo:.3f}, {hi:.3f}] us/event, n={len(dl)}')
    print(f'== P3 H = x(Kb0) - x(L3port): {mh:.3f} [{loh:.3f}, {hih:.3f}] us/event (C2 {H_C2})')
    s, slo, shi = fieller(dl, hl)
    rng = random.Random(20261210); boots = []
    for _ in range(10000):
        smp = [tr[rng.randrange(len(tr))] for _ in tr]
        boots.append(statistics.fmean(t[1] for t in smp) / statistics.fmean(t[2] for t in smp))
    boots.sort()
    print(f'== P2 share Delta/H: {s:.3f} Fieller 95% [{slo:.3f}, {shi:.3f}]; paired bootstrap 95% [{boots[249]:.3f}, {boots[9749]:.3f}]')
    print(f'   paper wording rule: "most" only if the Fieller lower bound >= 0.50 -> {"most" if slo >= 0.50 else "report value and CI"}')
    if entries:
        tau = m / (entries * MICRO_DIFF_US)
        cls = 'microbenchmark overstates (<0.9)' if tau < 0.9 else 'transfers (0.9-1.15)' if tau <= 1.15 else 'in-application amplification (>1.15)'
        print(f'== tau = Delta / ({entries:.3f} entries/event x {MICRO_DIFF_US:.3f} us) = {tau:.3f}: {cls}')
    print('\n== P4/P5 ratios (paired GMR [95% CI]; dx us/event), descriptive')
    for a, b in [('Dallpc', KB1), ('Dall', KB1), (CS, KB1), ('Olpc', KB1), ('Dallpc', KB0), ('Dall', KB0),
                 (KB1, KB0), ('Dallpc', 'Dall'), (K1, K0), (KB0, K0), (KB1, K1)]:
        e = effect(pairs(by, a, b))
        if e['n']:
            print(f'  {sh(a):9s}/{sh(b):9s} {e["gmr"]:.4f} [{e["gmr95"][0]:.4f}, {e["gmr95"][1]:.4f}]  dx {e["dx"]:+.3f} [{e["dx95"][0]:+.3f}, {e["dx95"][1]:+.3f}] n={e["n"]}')
    print('\n== P4b per-leg x (us/event, mean of pairs with B)')
    for leg in [KB0, KB1, K0, K1, 'L3port', 'Dall', 'Dallpc', CS, 'Olpc']:
        xs = [x_of(dd[leg], dd['B']) for dd in by.values() if leg in dd and 'B' in dd]
        if xs: print(f'  {sh(leg):9s} {statistics.fmean(xs):.3f} (n={len(xs)})')
    kp = [(x_of(dd[K0], dd['B']) - x_of(dd[K1], dd['B'])) - (x_of(dd[KB0], dd['B']) - x_of(dd[KB1], dd['B']))
          for dd in by.values() if all(l in dd for l in ('B', K0, K1, KB0, KB1))]
    if len(kp) > 1:
        mk, lk, hk, _ = tci(kp, 0.95)
        print(f'\n== exploratory: Delta_K - Delta_Kb = {mk:+.3f} [{lk:+.3f}, {hk:+.3f}] us/event (additivity: want within +-0.10)')
    print('\n== sensitivity: Delta and share dropping the first rep of each round / noisy pairs')
    for kw in (dict(drop_first=True), dict(drop_noisy=True)):
        p1 = {k for k, _, _ in pairs(by, KB0, KB1, **kw)} & {k for k, _, _ in pairs(by, KB0, 'L3port', **kw)}
        t2 = [t for t in tr if t[0] in p1]
        if len(t2) > 2:
            mm = statistics.fmean(t[1] for t in t2); ss = fieller([t[1] for t in t2], [t[2] for t in t2])
            print(f'  {kw}: Delta {mm:.3f}, share {ss[0]:.3f} [{ss[1]:.3f}, {ss[2]:.3f}] n={len(t2)}')
    print('\n== carry-over: x(Kb0) and x(Kb1) by predecessor leg')
    for leg in (KB0, KB1):
        g = collections.defaultdict(list)
        for r in rows:
            if r['leg'] == leg and r.get('valid'):
                dd = by[(r['round'], r['rep'])]
                if 'B' in dd: g[sh(r.get('pred_leg') or 'first')].append(x_of(r, dd['B']))
        print(f'  {sh(leg)}: ' + ', '.join(f'{k} {statistics.fmean(v):.3f} (n={len(v)})' for k, v in sorted(g.items())))
    print('\n== audit per leg: del/exp min, unreported max; emu checks on K legs')
    for leg in sorted({r['leg'] for r in rows}):
        rs = [r for r in rows if r['leg'] == leg]
        extra = ''
        if 'ENDBR_EMU' in leg:
            extra = f'  conv_d1 {sorted({r.get("emu_converted_d1") for r in rs})} conv_d2 {sorted({r.get("emu_converted_d2") for r in rs})}'
        print(f'  {sh(leg):9s} del/exp min {min(r.get("del_over_exp", float("nan")) for r in rs):.5f}'
              f'  unreported max {max(r.get("unreported_ev", 0) or 0 for r in rs)}{extra}')


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[:1] == ['--audit']:
        sys.exit(0 if audit(a[1], a[2]) else 1)
    if a[:1] == ['--smoke']:
        sys.exit(0 if smoke(a[1]) else 1)
    ent = float(a[a.index('--entries') + 1]) if '--entries' in a else None
    main(a[0], ent)
