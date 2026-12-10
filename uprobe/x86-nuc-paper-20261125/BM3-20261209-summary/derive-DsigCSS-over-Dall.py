#!/usr/bin/env python3
"""Derived ratio DsigCSS/Dall (F4 "about 1%" bound), written 2026-12-10 during the local freeze.

DsigCSS = Dsigpc + BPFTIME_CAREFUL=1 + BPFTIME_SECCOMP_NOTIFY=1 + BPFTIME_PROBE_READ_SIGNAL=1 (careful + notification +
fault-report read); Dall = unchecked plain caches. Both legs ran in K3-20261209-try1 and BM3-20261209-s1..s3, but no
analysis file printed this contrast; the notes derived 0.9876 [0.9834, 0.9919] by hand from the per-session
DsigCSS/Kb and Dall/Kb GMRs. This script recomputes it from the committed rows with the same helpers as analyze_bm3.py
(analyze_c2.index/pairs, analyze_u1.effect/load; pairing unit (round, rep), warm-up rows excluded, valid pairs only).

Usage (from this directory):
  PYTHONPATH=../harness python3 derive-DsigCSS-over-Dall.py ../K3-20261209-try1/rows.jsonl \
      ../BM3-20261209-s1/rows.jsonl ../BM3-20261209-s2/rows.jsonl ../BM3-20261209-s3/rows.jsonl
No new measurement; reads rows only."""
import hashlib, math, statistics, sys
from scipy import stats
from analyze_c2 import index, pairs
from analyze_u1 import effect, load

KB = 'K+SSLSNIFF_PB_WAKEUP=32'
CSS = 'Dsigpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1+BPFTIME_PROBE_READ_SIGNAL=1'
DALL = 'Dall'


def between(vals, log=True):
    v = [math.log(x) for x in vals] if log else list(vals)
    k = len(v); m = statistics.fmean(v); sd = statistics.stdev(v)
    h = stats.t.ppf(0.975, k - 1) * sd / math.sqrt(k)
    return (math.exp(m), math.exp(m - h), math.exp(m + h), sd) if log else (m, m - h, m + h, sd)


A, B, D, DD, Gc, Gd = [], [], [], [], [], []
for path in sys.argv[1:]:
    sha = hashlib.sha256(open(path, 'rb').read()).hexdigest()
    _, rows = load(path); by = index(rows)
    ec, ed, ex = effect(pairs(by, CSS, KB)), effect(pairs(by, DALL, KB)), effect(pairs(by, CSS, DALL))
    keys_c = {k for k, _, _ in pairs(by, CSS, KB)}; keys_d = {k for k, _, _ in pairs(by, DALL, KB)}
    keys_x = {k for k, _, _ in pairs(by, CSS, DALL)}
    same = keys_c == keys_d == keys_x
    print(f'== {path}\n   sha256 {sha}  rows {len(rows)}  pair sets identical: {same} (n={ex["n"]})')
    print(f'   DsigCSS/Kb {ec["gmr"]:.4f}  dx {ec["dx"]:+.3f}   Dall/Kb {ed["gmr"]:.4f}  dx {ed["dx"]:+.3f}')
    r = ec['gmr'] / ed['gmr']; d = ec['dx'] - ed['dx']
    print(f'   (a) ratio of GMRs DsigCSS/Kb / Dall/Kb = {r:.4f}; dx difference {d:+.3f} us/event')
    print(f'   (b) direct paired DsigCSS/Dall {ex["gmr"]:.4f} [{ex["gmr95"][0]:.4f}, {ex["gmr95"][1]:.4f}] 90% '
          f'[{ex["gmr90"][0]:.4f}, {ex["gmr90"][1]:.4f}]  dx {ex["dx"]:+.3f} [{ex["dx95"][0]:+.3f}, {ex["dx95"][1]:+.3f}] us/event')
    A.append(r); B.append(ex['gmr']); D.append(d); DD.append(ex['dx']); Gc.append(ec['gmr']); Gd.append(ed['gmr'])

if len(A) > 1:
    print(f'\n== between sessions (k={len(A)}): mean of session log-ratios, t interval df=k-1 from between-session SD')
    m, lo, hi, sd = between(A)
    print(f'   (a) ratio of GMRs     sessions {" ".join(f"{x:.4f}" for x in A)}  mean {m:.4f} [{lo:.4f}, {hi:.4f}]  SD {sd*100:.2f}%')
    m, lo, hi, sd = between(B)
    print(f'   (b) direct paired     sessions {" ".join(f"{x:.4f}" for x in B)}  mean {m:.4f} [{lo:.4f}, {hi:.4f}]  SD {sd*100:.2f}%')
    m, lo, hi, sd = between(DD, log=False)
    print(f'   dx DsigCSS-Dall       sessions {" ".join(f"{x:+.3f}" for x in DD)}  mean {m:+.3f} [{lo:+.3f}, {hi:+.3f}] us/event'
          f'  range {min(DD):+.3f} to {max(DD):+.3f}')
    mc = between(Gc)[0]; md = between(Gd)[0]
    print(f'   check: mean DsigCSS/Kb {mc:.4f} / mean Dall/Kb {md:.4f} = {mc/md:.4f} (the hand derivation in the notes)')
