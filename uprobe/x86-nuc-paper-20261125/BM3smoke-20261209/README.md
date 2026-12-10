# BM3 smoke (bare metal, 2026-12-09)

Smoke run before the three BM3 sessions: every BM3 leg once for 3 s (plan.txt = plans/BM3smoke.txt), 8 rows, all valid,
exit 0 at 16:59 (scripts/chain-BM3.sh stops the chain if the smoke fails). Not used for any reported number.
Files: rows.jsonl, console.log, plan.txt, log/ (session guard records incl. pin-state, timers, kernel).
Predictions, chain script and timers-restore record: ../BM3-20261209-summary.

Builds (binaries stay on the NUC under /home/y/src/bpftime-x86-runs/paper-20261124/builds; per-row binary sha256 in rows.jsonl `build_sha256`):
- Dall, Dallpc (legs Dall, Dallpc, Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1): builds/dall, builds/dallpc, commit ffd8e69b
  (branch ladder/dall-a8888d42), tagged locally atc27-submission/dall and atc27-submission/dallpc.
- Dsigpc (legs Dsigpc+BPFTIME_PROBE_READ_SIGNAL=1 = "DsigS", and Dsigpc+CAREFUL+SECCOMP_NOTIFY+PROBE_READ_SIGNAL = "DsigCSS"):
  builds/dsigpc, built from ffd8e69b + dsig.diff; committed as 68aee53e on branch ladder/dsigpc-ffd8e69b, tagged atc27-submission/dsigpc.
- Olpc (checked current upstream bpftime): builds/olatestpc, commit 70f7bc1f (ladder/olatest-70f7bc1f), tagged atc27-submission/olatestpc.
- B (nginx alone) and K+SSLSNIFF_PB_WAKEUP=32 = "Kb" (kernel sslsniff, batched perf-buffer wakeups): no bpftime build.
Harness: ../harness/run_paper.py and ../harness/session.sh as committed in this directory (the NUC copy of run_paper.py was
changed only on 12-10 for EB, after BM3; its pre-EB backup is byte-identical to the committed file).

Not copied (see NOT-COPIED.txt): cap/ (per-run loader stderr, stays on the NUC) and the duplicate logs/BM3smoke-20261209.out.

Harness note (12-10 freeze): "as committed" above means the harness committed before 12-10. In this commit
../harness/run_paper.py became the EB version; the version this session ran is ../harness/run_paper.py.pre-eb
(sha256 7962a972ec5ad94aca7f01f746e76fa5467d8cbfe2a7ec58353f1da77984b3af).
The harness config BM3 ran with is ../harness/config-x86.json.pre-cc (sha256 55dd2d76d80e0c3b026b2b8c6f6d0155046cde99fe9b52049b3a931e92b2fd58):
the earlier config plus "Dsigpc": "/builds/dsigpc", which the DsigS and DsigCSS legs need.
