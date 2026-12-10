# E11-churn-20261123-try1

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-24), experiment E11. Results and the analysis are in `../../E11/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/E11-churn-20261123-try1` on 2026-12-10 for the ATC 2027 data freeze.

What: Map churn microbenchmark on 1/2/4/6 threads (insert at entry, lookup + delete at exit) for none / kernel / official / dev; churn.jsonl is the row file (harness in ../../churn/).

Paper use: official map part rises to 2.31 us at 6 threads.

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- `D` = build `dev`, commit 9ccda7e8 (tag `atc27-submission/dev`)
- `O` = build `official`, commit 4708f409 (tag `atc27-submission/official`)

Runner: `../../churn/run_churn.py` via `../../churn/run-e11.sh` (sources and sha256 in `../../churn/`); pin-state.txt and check-before/after.txt are the session guard records. This session has no prediction file; the campaign's rules are in `../../harness/PREREGISTRATION.md` (sha256 in `../../harness/SHA256SUMS`).

Files: check-after.txt, check-before.txt, churn.jsonl, console.log, exit-status.txt, pin-state.txt.

Not copied: nothing; every regular file of the source session is copied (`NOT-COPIED.txt` says so). `SHA256SUMS` covers every file here except itself.
