# E0-diag-20261123

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-23), experiment E0. Results and the analysis are in `../../E0/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/E0-diag-20261123` on 2026-12-10 for the ATC 2027 data freeze.

What: Odiag switch smoke check (one rep per switch setting, 16 B, plus K), verifying the switch path counters of Odiag 016a5151.

Paper use: functional check behind E0 (Odiag switches work).

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- `Odiag` = build `odiag`, commit 016a5151 (tag `atc27-submission/odiag`)

Runner, rules and predictions: `../../harness/run_paper.py` (one JSONL row per leg), `../../harness/session.sh`, plan in `plan.txt` (also `../../plans/`). This campaign has no per-session prediction files; the rules and expected outcomes were fixed before the first formal measurement in `../../harness/PREREGISTRATION.md` (sha256 in `../../harness/SHA256SUMS`). `log/` holds the session guard records (pin-state / pin-pinned / pin-restored, timers, check-before/after, freq log, kernel, image and container ids) where the session used session.sh.

Files: console.log, log/check-after.txt, log/check-before.txt, log/claude-taskset.txt, log/cleanup.log, log/container-id.txt, log/exit-status.txt, log/finished-at.txt, log/freq-log-marks.txt, log/freq-log.txt, log/image-id.txt, log/kernel.txt, log/pin-pinned.txt, log/pin-restored.txt, log/pin-state.txt, log/started-at.txt, log/timers.txt, log/top-before.txt, plan.txt, rows.jsonl.

Not copied (listed with sha256 in `NOT-COPIED.txt`): the `cap/` capture dir (per-leg wrk / sslsniff / nginx captures), which stays on the NUC. `SHA256SUMS` covers every file here except itself.
