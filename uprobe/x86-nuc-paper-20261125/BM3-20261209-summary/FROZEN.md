# BM3 summary: what this directory holds (local freeze, 2026-12-10)

README.md and analysis.txt are the chain's own summary (written 12-09); pooled-U1-K3-BM3.txt is analyze_bm3.py run over
U1-20261205-try1, K3-20261209-try1 and the three BM3 sessions (between-session table over up to 5 sessions).
Paths in README.md (plans/, scripts/, logs/, harness/) refer to the NUC run root; the files are copied here under the same
relative paths:
- plans/BM3.txt, plans/BM3smoke.txt; predictions plans/BM3-PREDICTIONS.md with plans/BM3.sha256 (hashed before any run;
  `sha256sum -c plans/BM3.sha256` passes in this directory).
- scripts/chain-BM3.sh (pauses timers, smoke, s1-s3, restores timers); logs/chain-BM3.out (exit codes and times).
- harness/analyze_bm3.py (imports analyze_c2.py and analyze_u1.py from ../harness, byte-identical to the committed ones).
- logs/BM3-timers-restore.txt and timers-paused-20261209bm3/ (active-before, paused-at, restored-at, RESTORE.sh).
Per-session pin-state records: ../BM3-20261209-s{1,2,3}/log/pin-*.txt.

Builds (binaries stay on the NUC under /home/y/src/bpftime-x86-runs/paper-20261124/builds; per-row binary sha256 in rows.jsonl `build_sha256`):
- Dall, Dallpc (legs Dall, Dallpc, Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1): builds/dall, builds/dallpc, commit ffd8e69b
  (branch ladder/dall-a8888d42), tagged locally atc27-submission/dall and atc27-submission/dallpc.
- Dsigpc (legs Dsigpc+BPFTIME_PROBE_READ_SIGNAL=1 = "DsigS", and Dsigpc+CAREFUL+SECCOMP_NOTIFY+PROBE_READ_SIGNAL = "DsigCSS"):
  builds/dsigpc, built from ffd8e69b + dsig.diff; committed as 68aee53e on branch ladder/dsigpc-ffd8e69b, tagged atc27-submission/dsigpc.
- Olpc (checked current upstream bpftime): builds/olatestpc, commit 70f7bc1f (ladder/olatest-70f7bc1f), tagged atc27-submission/olatestpc.
- B (nginx alone) and K+SSLSNIFF_PB_WAKEUP=32 = "Kb" (kernel sslsniff, batched perf-buffer wakeups): no bpftime build.
Harness: ../harness/run_paper.py and ../harness/session.sh as committed in this directory (the NUC copy of run_paper.py was
changed only on 12-10 for EB, after BM3; its pre-EB backup is byte-identical to the committed file).

Not copied (see NOT-COPIED.txt): logs/BM3-net-before.txt (network interfaces and addresses) and the build directories.

Harness note (12-10 freeze): "as committed" above means the harness committed before 12-10. In this commit
../harness/run_paper.py became the EB version; the version this session ran is ../harness/run_paper.py.pre-eb
(sha256 7962a972ec5ad94aca7f01f746e76fa5467d8cbfe2a7ec58353f1da77984b3af).
The harness config BM3 ran with is ../harness/config-x86.json.pre-cc (sha256 55dd2d76d80e0c3b026b2b8c6f6d0155046cde99fe9b52049b3a931e92b2fd58):
the earlier config plus "Dsigpc": "/builds/dsigpc", which the DsigS and DsigCSS legs need.

Derived at the freeze (12-10, no new measurement): derive-DsigCSS-over-Dall.py and its output derived-DsigCSS-over-Dall.txt
compute careful+notification+fault-report / unchecked Dall = 0.9876 [0.9834, 0.9919] and the per-session +0.057..+0.092
us/event from the rows of ../K3-20261209-try1 and BM3-20261209-s1..s3 (the paper's "about 1%", a cross-build bound).
pooled-U1-K3-BM3.txt names '../raw/U1-20261205-try1/rows.jsonl' (NUC layout); in this repo that file is ../U1-20261205-try1/rows.jsonl.
