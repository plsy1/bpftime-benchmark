# The two real tools on llama.cpp: plan-start build against the current build (2026-12-12)

User 12-12: "重跑真实工具". The tools of `map-model-proto-20261116` / `map-model-byvalue-20261126`
on llama.cpp's four probed kernels, every thread, on the optimization plan's start (p0,
`builds/p0-9cbfc34e1`) and on the current build (L3, `builds/l3-284a6c96b`) in the same passes.
Rules written before the runs: `RULES-rt.md` (amendment A1 before its runs).

## Result (overhead against llama-bench without the agent; passes r1 / r2)

| tool | maps | workload | p0 (plan start) | L3 (now) | verdict |
|---|---|---|---:|---:|---|
| threadhist (`hist`) | per-thread array (1532) | tg128 | 24.7 / 24.8% | 12.7 / 12.6% | cheaper in both passes |
| | | pp512 | 4.0 / 5.2% | 1.4 / 2.4% | cheaper in both passes |
| latency histogram (`lat`) | thread-local (1530) + sum array (1531) | tg128 | 18.2 / 18.4% | 19.2 / 19.3% | **dearer in both passes** (+1.0 / +0.9 points; step S3) |
| | | pp512 | 1.4 / 2.6% | 1.1 / 1.3% | mixed (one pass) |
| `latmix` | official per-thread map + sum array | tg128 | 68.5 / 68.6% | 67.8 / 67.8% | cheaper in both passes |
| | | pp512 | 37.9 / 39.0% | 40.1 / 39.7% | **dearer in both passes** (+2.1 / +0.7 points) |
| `latold` | official maps only | pp512 | 98.7 / 98.7% | 98.8 / 98.8% | within |
| `histold` | official per-thread map | tg128 | 52.0 / 52.1% | 51.5 / 51.7% | cheaper in both passes |
| | | pp512 | 26.7 / 27.5% | 26.1 / 27.8% | mixed |

- 44 of 44 timed items valid: rc 0, five samples, the build's own pass libraries, every count of
  `proto/meas/analyze.py` exact (exits timed per kernel, calls, sums) on both builds. Clocks
  fixed throughout. Base: pp512 2492.3 / 2521.1 t/s, tg128 67.91 / 68.08 t/s; resolution
  |base - base-aa| / base: pp 0.95 / 0.05%, tg 0.13 / 0.18%; a difference counts beyond twice it.
- The 12-04 meeting's numbers come from earlier builds (11-17 and 11-26), not from p0. On p0
  here: lat tg 18.2-18.4% (meeting 18%), latmix 37.9-39.0% / 68.5% (38-39% / 70%), latold 98.7%
  (98.7%), histold 26.7-27.5% / 52.0% (27-28% / 52.6-52.7%), and **hist tg 24.7-24.8% (the
  meeting's 28.4% was the 11-17 build)**. The plan's gain on threadhist is 24.7 -> 12.6%, not
  28.4 -> 12.6%.

## What changed for `lat` on tg128 (A1: `lat-static.txt`, `lat-occ.txt`, `lat-nsys.txt`)

- `lat`'s patched modules on L1, L2 and L3 are byte-identical, and S10 -> L1 changes no SASS
  (the version line only). So the change is in S1-S10.
- Between p0 and S10, one kernel of the 317 in the mul_mat_vec_q module changes its register
  count: `mul_mat_vec_q<Q4_K, 1 column, ...>` (the probed kernel tg128 spends its mmvq time in)
  goes from 56 to 64 registers.
- Step by step (dumps on the frozen step builds, S10's pass libraries, the only pass change since
  p0 being S2's): p0, S2 and S1 compile it with 56 registers; S3 and every later build with 64.
  **S3** (the thread-local value carried in registers) is the step.
- With 128-thread blocks (32x4, as run: nsys on L3, used for the block size and registers only;
  llama.cpp runs tg through CUDA graphs, whose kernels nsys did not list one by one), the driver's
  occupancy calculator gives 9 blocks per SM at 56 registers and 8 at 64.
- **The likely mechanism is that occupancy step, but it is not shown to account for the +1
  point.** One block in nine fewer on the kernel tg spends its time in could cost up to about
  12% of that kernel (FAISS k-selection's step cost 12.7% per long launch, K11), yet the run is
  only about 27 ms of 2.3 s (1.2%) slower. So either this kernel is not occupancy-bound, or S3's
  own saving offsets most of it; as on FAISS IVF, the register change also comes with a
  different compile of the kernel. A timed variant with the registers held at 56 would settle it
  (not run).
- The step depends on the probe's shape: the minimal live-value probe (`mo1530l_tgk`, the
  cumulative round's 1530 row) compiles this kernel with 56 registers on both p0 and S10
  (`mo1530l-regs.txt`), and S3 made that probe cheaper on tg (`cum-20261210`: 5.8 -> 2.8-3.0%).

## Not explained

- `latmix` on pp512, +2.1 / +0.7 points, dearer by the rule in both passes but not robust: the
  r2 margin is 0.69 points while p0's own overhead moved 37.9 -> 39.0% between passes, and the pp
  base moved 1.2% between passes, which the rule's resolution (r2: 0.05%) does not include.
  `latmix` has no thread-local map, so S3 is not it; not looked into.

## Predictions against results

| prediction (`RULES-rt.md`) | result |
|---|---|
| `hist` tg 28.4% falls to about 20-22% | 24.7% on p0 falls to 12.6%: more than predicted (and the 28.4% was not p0's) |
| `lat` tg 18% falls to about 14-16%; pp within | tg 18.2-18.4% rose to 19.2-19.3%: wrong direction; pp mixed |
| `latmix`, `latold`, `histold` within or slightly lower | latold within; histold tg slightly lower, pp mixed; latmix tg slightly lower, pp dearer by the rule |
| counts equal on both builds | held |

## Files

- `RULES-rt.md`; `scripts/run_rt.sh`, `analyze_rt.py`, `lat_static.py`.
- `out/`: `analysis.txt` (r1, r2), `analysis-pre.txt`, `out-pre.log`, `out-r1.log`, `out-r2.log`,
  `out-dump-lat.log`, `lat-static.txt`, `lat-occ.txt`, `lat-nsys.txt`, `mo1530l-regs.txt`,
  `out-dump-mo1530l-p0.log`, `static/` (ptxas reports of the mmvq module per build).
