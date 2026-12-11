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
