# LY-20261209: layout-perturbed rebuild (x86 NUC, 2026-12-09)

Results and readings: `SUMMARY.md`. This file only lists what the directory holds.

- Question: how far does a rebuild that changes only code layout move checked Tern's throughput? Legs B, Kb
  (K+SSLSNIFF_PB_WAKEUP=32), Dallpc, DallpcL64, Dall; policy M, 16 B payload, 10 s; round 0 with 11 reps (1 warm-up),
  round 1 with 10 reps (n = 20 pairs). Session 22:41:30-23:07:04 JST, run by `scripts/chain-LY.sh` (maintenance timers
  paused and restored, CPUs pinned and restored).
- Builds (all from commit ffd8e69b on ladder/dall-a8888d42, clean; tagged locally atc27-submission/<build>):
  dall (Dall), dallpc (Dallpc), dallpcL64 (DallpcL64 = dallpc built with PAPER_LAYOUT_FLAGS=-falign-functions=64 via
  `scripts/build-arm.sh`, committed in ../scripts). `builds/<name>/` holds source-state, cmake options, toolchain and
  the binaries' sha256 (each row's `build_sha256` matches); `logs/build-dallpcL64/` is the dallpcL64 build log.
- Predictions: `plans/LY-PREDICTIONS.md` and `plans/LY.txt`, hashed before the build and the run in `plans/LY.sha256`
  (`sha256sum -c plans/LY.sha256` from this directory). `plan.txt` = `plans/LY.txt`.
- Session files: `rows.jsonl` (105 rows, 5 warm-up), `console.log` (= `logs/LY-20261209.out`), `log/` (pin-state,
  pin-pinned, pin-restored, timers, freq log, checks, kernel), `logs/chain-LY.out`, `logs/LY-timers-restore.txt`,
  `timers-paused-20261209ly/` (pause/restore record).
- Harness: `harness/config-x86.json` is the build map in use for LY (adds DallpcL64; `config-x86.json.pre-ly` is the
  copy from before). session.sh, pin-cpus.sh, freq-log.py, busy-check.py and build-arm.sh are byte-identical to the
  committed copies in ../harness and ../scripts. run_paper.py on the NUC was edited again for EB on 2026-12-10 03:00
  (after LY) without a backup of the LY-time file; ../harness/run_paper.py as committed at db147bc3e is the pre-EB version (run_paper.py.pre-eb), and the
  EB edits only touch legs with ENDBR_EMU set, which LY has none of.
- Contrasts in SUMMARY.md are geometric means of paired throughput ratios (rps) with log-t 95% CIs; recomputed from
  rows.jsonl during the freeze and matching.
- Not copied (see `NOT-COPIED.txt`, with sha256 and size): `cap/` (105 capture files), the network snapshot
  `logs/LY-net-before.txt`, the build binaries, and the current run_paper.py.

Harness note (12-10 freeze): "as committed" above means the harness committed before 12-10. In this commit
../harness/run_paper.py became the EB version; the version this session ran is ../harness/run_paper.py.pre-eb
(sha256 7962a972ec5ad94aca7f01f746e76fa5467d8cbfe2a7ec58353f1da77984b3af).
