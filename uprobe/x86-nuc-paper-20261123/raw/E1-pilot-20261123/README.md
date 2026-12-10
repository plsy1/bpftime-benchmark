# E1-pilot-20261123

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-23), experiment E1. Results and the analysis are in `../../E1/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/E1-pilot-20261123` on 2026-12-10 for the ATC 2027 data freeze.

What: Method-gate pilot (reps 0-9): B, K, O, Odiag, D, D+AOT0, stock-loader legs, O177frozen (official 177a1dc4 build), 16 B and 256 KB.

Paper use: TOST K and D gates; D+AOT0/D 0.9906 (with E1-extend).

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- `D` = build `dev`, commit 9ccda7e8 (tag `atc27-submission/dev`)
- `O` = build `official`, commit 4708f409 (tag `atc27-submission/official`)
- `Odiag` = build `odiag`, commit 016a5151 (tag `atc27-submission/odiag`)
- `O177frozen` = the earlier frozen official 177a1dc4 build (`/builds177/official` in harness/config-x86.json); its CPU runtime is identical to 4708f409.

Runner, rules and predictions: `../../harness/run_paper.py` (one JSONL row per leg), `../../harness/session.sh`, plan in `plan.txt` (also `../../plans/`). This campaign has no per-session prediction files; the rules and expected outcomes were fixed before the first formal measurement in `../../harness/PREREGISTRATION.md` (sha256 in `../../harness/SHA256SUMS`). `log/` holds the session guard records (pin-state / pin-pinned / pin-restored, timers, check-before/after, freq log, kernel, image and container ids) where the session used session.sh.

Files: console.log, log/check-after.txt, log/check-before.txt, log/cleanup.log, log/container-id.txt, log/exit-status.txt, log/finished-at.txt, log/freq-log-marks.txt, log/freq-log.txt, log/image-id.txt, log/kernel.txt, log/pin-pinned.txt, log/pin-restored.txt, log/pin-state.txt, log/started-at.txt, log/timers.txt, log/top-before.txt, plan.txt, rows.jsonl.

Not copied (listed with sha256 in `NOT-COPIED.txt`): the `cap/` capture dir (per-leg wrk / sslsniff / nginx captures), which stays on the NUC. `SHA256SUMS` covers every file here except itself.
