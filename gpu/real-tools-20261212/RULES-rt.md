# The two real tools on llama.cpp, plan-start build (p0) against the current build (L3) (2026-12-12)

Written before any run of this round. User 12-12: "重跑真实工具". The tools of
`map-model-proto-20261116` / `map-model-byvalue-20261126`, on llama.cpp's four probed kernels
(rms_norm, mul_mat_q, mul_mat_vec_q, rope), every thread:
- `lat` (a per-thread latency histogram: thread-local start 1530 + sum array 1531);
- `latmix` (the official per-thread map for the start + our sum array);
- `latold` (official maps only; pp512 only: tg128 ran over 30 min per run);
- `hist` (threadhist: exits per thread index in our per-thread array 1532);
- `histold` (threadhist on the official per-thread map).
The 12-04 meeting quoted, from those rounds: `lat` pp 3.6-4.0% / tg 18%; `latmix` 38-39% / 70%;
`latold` 98.7%; `hist` 4.7-5.0% / 28.4%; `histold` 27-28% / 52.6-52.7%.

## Builds and runs

- **p0** = `builds/p0-9cbfc34e1` (code 08ff7993f, 12-03; the optimization plan's start) and
  **l3** = `builds/l3-284a6c96b` (all plan steps), each with its own pass libraries
  (`BPFTIME_PTXPASS_LIBRARIES`). L3's module cache in its own directory (`cache-l3`), off the
  user's `~/.cache`.
- llama-bench TinyLlama Q4_K_M `-r 5` (with its warmup), pp512 (`-p 512 -n 0`) and tg128
  (`-p 0 -n 128`), the loader with `BPFTIME_MAP_GPU_THREAD_COUNT=1048576`, as `run_meas3.sh`.
- **Items per pass:** pp: `base`, `base-aa` (no agent), and `lat`, `latmix`, `latold`, `hist`,
  `histold` on both builds; tg: `base`, `base-aa`, and `lat`, `latmix`, `hist`, `histold` on
  both builds. One process per item; order shuffled per pass. Pre-check (one pass, read alone),
  then passes r1 and r2.
- **Valid item:** rc 0, five samples, and every count check of `proto/meas/analyze.py`
  (`check()`: exits timed, calls, sums per kernel against step0's counts) passes; the build's own
  pass path in the client log.

## Reading

- Throughput = median of the five samples (tokens/s). Overhead = (base - tool) / base, base =
  the pass's `base` (no agent).
- Resolution per workload and pass: |base - base-aa| / base. A difference between p0 and l3 counts
  only if it exceeds twice the resolution in both passes; otherwise "within".

## Predictions (for honesty, not a rule)

- `hist` (1532): S1 made the lookup inline and warp-adjacent; tg 28.4% falls to about 20-22%.
- `lat` (1530 + 1531): S2's gate and S3's value in registers; tg 18% falls to about 14-16%; pp
  within resolution of p0 (both about 1-4%).
- `latmix`, `latold`, `histold`: the official per-thread map dominates; within resolution, or
  slightly lower from S2's gate.
- Counts equal on both builds.

## Amendment A1 (12-12, after r1/r2; written before its runs)

r1/r2 found `lat` on tg128 dearer on l3 by 0.98 / 0.90 points in both passes (beyond twice the
resolution), and `latmix` on pp512 dearer by 2.11 / 0.69; neither was predicted. L1's static
check covered the 71 minimal probe objects, not these tools' modules. To locate it, untimed:
- dumps of the patched PTX of `lat` (tg128) on p0, s10, l1, l2 and l3 (`EXTRAVX` with
  `BPFTIME_CUDA_PTX_DUMP_DIR`, one process each);
- for each neighbouring pair, the PTX diff and the SASS of every function compiled offline
  (ptxas sm_87 -O3), registers included.
Then, only if the static step names more than one candidate step: a timed bisect of `tg:lat` on
the frozen builds between p0 and l3, two passes, each with its own base. The r1/r2 verdicts stand
as they are; this only explains them.

## Amendment A2 (12-12; written before its runs): the register-limited variant

User 12-12: "先做寄存器变体". Question: does the occupancy step (56 -> 64 registers in lat's Q4_K
mul_mat_vec_q under S3, 9 -> 8 blocks per SM) account for `lat` being dearer on tg128?

- **Variants** (PTX overrides of L3's generated mul_mat_vec_q module of `lat`, keyed by its
  sha256, file in `ovr/<variant>/`):
  - `ctl`: the generated text unchanged (the override path itself);
  - `r56`: the same text with `.maxnreg 56` on that one kernel (the Q4_K, one-column kernel whose
    registers S3 raised), nothing else.
- **Static, before timing:** ptxas -v on both; r56 must report at most 56 registers for that
  kernel and the occupancy calculator 9 blocks of 128 threads; its spill bytes are recorded and
  reported (a spill is part of what is measured, not a reason to drop the variant); every other
  function's SASS must equal ctl's.
- **Runs:** tg128, items `base`, `base-aa`, `lat-p0`, `lat-l3`, `lat~ctl-l3`, `lat~r56-l3`; one
  process each, order shuffled; pre-check, then passes v1 and v2. Valid as before, plus exactly
  one "PTX override" line on the two variant items and none on the others.
- **Reading:** overhead as before; differences count beyond twice the resolution in both passes.
  - ctl must equal lat-l3 (within); otherwise the override path itself moves the number and the
    variant is not read.
  - If r56 is cheaper than lat-l3 by about the 1 point S3 added (back to p0's level or below), the
    occupancy step is the mechanism. If r56 equals lat-l3, it is not. Anything between is
    reported as such.
- **Prediction (for honesty):** r56 near or below p0 (18.2%), since S3's own saving stays; if
  ptxas spills to stay at 56, possibly no gain.
- **Static result (12-12, before any run of A2):** with `.maxnreg 56` ptxas compiles the kernel
  with 48 registers, not 56, and no spills (`.minnctapersm 9` instead gives the same 48; not
  used). So r56 tests 10 blocks per SM against L3's 8 (p0: 9). The reading is unchanged: if r56
  is cheaper than lat-l3 by about the point S3 added or more, occupancy is the mechanism.

## A2 result and amendment A3 (12-12; A3 written before its runs)

- **A2 (v1/v2):** ctl - lat-l3 = +0.21 / -0.58 points, beyond twice the resolution in v2 only.
  The rule asks for "within", so by the rule the variant is not read from v1/v2. Recorded as is:
  r56 (48 registers, 10 blocks) 13.93 / 13.92%, lat-l3 19.12 / 19.75%, ctl 19.33 / 19.17%,
  lat-p0 18.28 / 18.25%; lat-l3 itself moved 0.63 points between the passes.
- **Found after A2:** the unpatched kernel in llama.cpp's binary uses 56 registers (cuobjdump
  -res-usage), as p0's patched one. r56's 48 registers go beyond the original's occupancy (10
  against 9 blocks), so r56 mixes S3's loss with a gain in the application's own kernel.
  `.maxnreg 59-61` compiles the kernel with exactly 56 registers, no spills (`maxnreg-scan.txt`).
- **A3:** variant `r60` = the L3 module with `.maxnreg 60` on that kernel (56 registers, 9 blocks:
  S3's code at the original's occupancy). Passes w1 and w2 with `base`, `base-aa`, `lat-p0`,
  `lat-l3`, `lat~ctl-l3`, `lat~r56-l3`, `lat~r60-l3`; same validity and reading as A2.
  - If ctl is within lat-l3 in both passes: r60 against lat-l3 and lat-p0 answers the question:
    occupancy is the mechanism if r60 is cheaper than lat-l3 and at or below lat-p0.
  - If ctl again is not within, A3 is reported the same way and not read.
  - A2's verdicts stand whatever A3 shows.
