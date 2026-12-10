# PB-loaded-20261123-try1

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-23), experiment PB. Results and the analysis are in `../../PB/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/PB-loaded-20261123-try1` on 2026-12-10 for the ATC 2027 data freeze.

What: pinbench under load: a 60 s B leg loads the nginx and wrk cores while pinbench runs on CPU 4 (pinbench-loaded.jsonl); idle figures are in E2-affinity-20261123/pinbench-idle.jsonl.

Paper use: loaded getpid 87.3 / gettid 84.0 / getuid+getgid 164.9 ns; cost model 83-91%.

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- none (B leg only: no bpftime build involved)

Runner, rules and predictions: `../../harness/run_paper.py` (one JSONL row per leg), `../../harness/session.sh`, plan in `plan.txt` (also `../../plans/`). This campaign has no per-session prediction files; the rules and expected outcomes were fixed before the first formal measurement in `../../harness/PREREGISTRATION.md` (sha256 in `../../harness/SHA256SUMS`). `log/` holds the session guard records (pin-state / pin-pinned / pin-restored, timers, check-before/after, freq log, kernel, image and container ids) where the session used session.sh.

Files: console.log, log/check-after.txt, log/check-before.txt, log/cleanup.log, log/container-id.txt, log/exit-status.txt, log/finished-at.txt, log/freq-log-marks.txt, log/freq-log.txt, log/image-id.txt, log/kernel.txt, log/pin-pinned.txt, log/pin-restored.txt, log/pin-state.txt, log/started-at.txt, log/timers.txt, log/top-before.txt, pbload-leg.log, pinbench-loaded.jsonl, plan.txt, rows.jsonl.

Not copied (listed with sha256 in `NOT-COPIED.txt`): the `cap/` capture dir (per-leg wrk / sslsniff / nginx captures), which stays on the NUC. `SHA256SUMS` covers every file here except itself.
