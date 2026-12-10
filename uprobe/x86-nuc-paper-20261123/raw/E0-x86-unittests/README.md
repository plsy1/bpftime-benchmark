# E0-x86-unittests

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-24), experiment E0. Results and the analysis are in `../../E0/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/E0-x86-unittests` on 2026-12-10 for the ATC 2027 data freeze.

What: dev 9ccda7e8 runtime unit tests (build-unittest, LTO off, one process per case): first pass (summary.txt, fail-*.log) and the escaped-comma rerun (rerun.txt, rerun-last.log).

Paper use: 280 cases, 277 pass, 3 skipped by design, 0 failures.

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- `D` = build `dev`, commit 9ccda7e8 (tag `atc27-submission/dev`)
- Unit tests were built from dev 9ccda7e8 as a separate `build-unittest` tree (not one of the benchmark builds).

Runner: `../../scripts/run-unittests.sh` (first pass) and `../../scripts/rerun-unittests.sh` (rerun with escaped commas); cases.txt is the case list, failures.txt the first-pass failures. This is a functional gate, with no prediction file.

Files: cases.txt, fail-1.log, fail-10.log, fail-11.log, fail-12.log, fail-13.log, fail-2.log, fail-3.log, fail-4.log, fail-5.log, fail-6.log, fail-7.log, fail-8.log, fail-9.log, failures.txt, last.log, rerun-last.log, rerun.txt, summary.txt.

Not copied: nothing; every regular file of the source session is copied (`NOT-COPIED.txt` says so). `SHA256SUMS` covers every file here except itself.
