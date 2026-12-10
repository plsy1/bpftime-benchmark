# E9-full10-1.7ghz-20261123-try1

Raw session data of the x86 NUC paper campaign of 2026-11-23/24 (2026-11-24), experiment E9. Results and the analysis are in `../../E9/summary.md` (committed earlier); this directory adds the raw files that summary was computed from, copied unchanged (`cp -p`) from `/home/y/src/bpftime-x86-runs/paper-20261124/raw/E9-full10-1.7ghz-20261123-try1` on 2026-12-10 for the ATC 2027 data freeze.

What: Official uprobe benchmark suite (10 runs) on CPU 2 at 1.7 GHz for official and dev, with kernel bookend runs (bookend-0/2); run1-official/, run2-dev/ hold the suite outputs.

Paper use: kernel rows cost the same cycles at 1.7 and 4.4 GHz (uprobe 4,884 vs 4,896); O/K and D/K unchanged within 0.02 except per-CPU hash lookup (4.15 vs 3.86, 0.66 vs 0.59).

Builds (binaries and `source-state.txt` in /home/y/src/bpftime-x86-runs/paper-20261124/builds/<name>, not committed; every build commit is tagged locally as `atc27-submission/<build>`). K = kernel eBPF, B = no tracer; LLVM 19 / clang-19 / gcc-13, LTO, built by `../../scripts/build-arm.sh`:
- `D` = build `dev`, commit 9ccda7e8 (tag `atc27-submission/dev`)
- `O` = build `official`, commit 4708f409 (tag `atc27-submission/official`)

Runner: the official bpftime uprobe benchmark suite (`benchmark/uprobe`, 10 runs per benchmark) run from the official and dev runner trees under /home/y/src/bpftime-x86-runs/paper-20261124/runners/ (not committed), with kernel bookend runs before and after; CPU frequency pin and restore are in freq-before / freq-pinned / freq-restored / freq-after.txt, log offsets in marks.txt. This session has no prediction file; the campaign's rules are in `../../harness/PREREGISTRATION.md` (sha256 in `../../harness/SHA256SUMS`).

Files: bookend-0.json, bookend-0.log, bookend-2.json, bookend-2.log, cleanup.log, exit-status.txt, finished-at.txt, freq-after.txt, freq-before.txt, freq-log.txt, freq-pinned.txt, freq-restored.txt, marks.txt, run1-official/benchmark-logs.txt, run1-official/benchmark-output.json, run1-official/post-cleanup.log, run1-official/results.md, run1-official/runner.log, run1-official/started-at.txt, run2-dev/benchmark-logs.txt, run2-dev/benchmark-output.json, run2-dev/post-cleanup.log, run2-dev/results.md, run2-dev/runner.log, run2-dev/started-at.txt, started-at.txt, top-before.txt.

Not copied: nothing; every regular file of the source session is copied (`NOT-COPIED.txt` says so). `SHA256SUMS` covers every file here except itself.
