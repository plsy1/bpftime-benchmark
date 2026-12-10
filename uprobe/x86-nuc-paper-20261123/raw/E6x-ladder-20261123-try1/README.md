# E6x-ladder-20261123-try1

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-23), experiment E6x. Results and the analysis are in `../../E6x/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/E6x-ladder-20261123-try1` on 2026-12-10 for the ATC 2027 data freeze.

What: Real-patch ladder O -> L1 -> L2 -> L3port next to the Odiag switch legs, plus K and B (policy M, 16 B, 2 x 10 reps, 200 rows).

Paper use: n=20 L1 1.3331 / L2 1.4601 / L3 1.5089 vs K; TOST L1; O-L1 = 95% of H; real-patch steps 0.562 / 0.190.

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- `L1` = build `l1`, commit f14b7c0d (tag `atc27-submission/l1`)
- `L2` = build `l2`, commit be93dd87 (tag `atc27-submission/l2`)
- `L3port` = build `l3port`, commit 8ac1ec70 (tag `atc27-submission/l3port`)
- `O` = build `official`, commit 4708f409 (tag `atc27-submission/official`)
- `Odiag` = build `odiag`, commit 016a5151 (tag `atc27-submission/odiag`)

Runner, rules and predictions: `../../harness/run_paper.py` (one JSONL row per leg), `../../harness/session.sh`, plan in `plan.txt` (also `../../plans/`). This campaign has no per-session prediction files; the rules and expected outcomes were fixed before the first formal measurement in `../../harness/PREREGISTRATION.md` (sha256 in `../../harness/SHA256SUMS`). `log/` holds the session guard records (pin-state / pin-pinned / pin-restored, timers, check-before/after, freq log, kernel, image and container ids) where the session used session.sh.

Files: console.log, log/check-after.txt, log/check-before.txt, log/cleanup.log, log/container-id.txt, log/exit-status.txt, log/finished-at.txt, log/freq-log-marks.txt, log/freq-log.txt, log/image-id.txt, log/kernel.txt, log/pin-pinned.txt, log/pin-restored.txt, log/pin-state.txt, log/started-at.txt, log/timers.txt, log/top-before.txt, plan.txt, rows.jsonl.

Not copied (listed with sha256 in `NOT-COPIED.txt`): the `cap/` capture dir (per-leg wrk / sslsniff / nginx captures), which stays on the NUC. `SHA256SUMS` covers every file here except itself.
