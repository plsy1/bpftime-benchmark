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
- **The occupancy step is the mechanism (shown by A3 below; before A3 it was only likely).** One block in nine fewer on the kernel tg spends its time in could cost up to about
  12% of that kernel (FAISS k-selection's step cost 12.7% per long launch, K11), yet the run is
  only about 27 ms of 2.3 s (1.2%) slower. So either this kernel is not occupancy-bound, or S3's
  own saving offsets most of it; as on FAISS IVF, the register change also comes with a
  different compile of the kernel. The register-limited variants below settle it.
- The step depends on the probe's shape: the minimal live-value probe (`mo1530l_tgk`, the
  cumulative round's 1530 row) compiles this kernel with 56 registers on both p0 and S10
  (`mo1530l-regs.txt`), and S3 made that probe cheaper on tg (`cum-20261210`: 5.8 -> 2.8-3.0%).

## The register-limited variants (A2, A3): occupancy is the mechanism

User 12-12: "先做寄存器变体". PTX overrides of L3's mul_mat_vec_q module of `lat` (keyed by its
sha256; `out/ovr/*.diff`), only that one Q4_K kernel changed:

| variant | registers / blocks of 128 per SM | what it is |
|---|---|---|
| `ctl` | 64 / 8 | the generated text unchanged (the override path itself) |
| `r60` | 56 / 9 | `.maxnreg 60`: S3's code at the unpatched kernel's 56 registers (llama.cpp's binary: 56, `out/orig-mmvq-regs.txt`) |
| `r56` | 48 / 10 | `.maxnreg 56` (ptxas chooses 48): beyond the original's occupancy |

No spills in any; every other function's SASS equals ctl's (`out/var-static*.txt`).

**A2 (passes v1/v2; `out/analysis-a2.txt`): not read, by its rule.** ctl - lat-l3 = +0.21 / -0.58
points, beyond twice the resolution in v2, and the rule asks for "within". Recorded: r56
13.93 / 13.92%, lat-l3 19.12 / 19.75%, ctl 19.33 / 19.17%, lat-p0 18.28 / 18.25%.

**A3 (passes w1/w2, written before them, with r60 added; `out/analysis-a3.txt`):** the control
holds (ctl - lat-l3 +0.02 / -0.72, within twice the resolution 1.05 / 1.19 points).

| tg128, overhead (w1 / w2) | |
|---|---:|
| lat-p0 (56 registers, 9 blocks) | 18.32 / 18.38% |
| lat-l3 (64, 8) | 19.21 / 20.05% |
| ctl (64, 8) | 19.23 / 19.33% |
| **r60 (56, 9)** | **16.53 / 16.72%** |
| r56 (48, 10) | 13.88 / 14.04% |

- r60 is cheaper than lat-l3 by 2.68 / 3.34 points and than lat-p0 by 1.79 / 1.66, beyond
  resolution in both passes. **So the occupancy step is the mechanism:** at the original's
  occupancy S3's code is about 1.7 points cheaper than p0's, and its 8 extra registers cost
  about 3 points on this kernel.
- r56 goes about 4.4 points below p0, but part of that tunes llama.cpp's own kernel past the
  occupancy it was built for (the unpatched kernel has 56 registers); that part is not the map's.
- In these passes lat-l3 - lat-p0 is +0.89 / +1.67 points, "mixed" against this set's wider
  resolution; r1/r2 found it dearer in both passes.
- What it suggests (not built): compile a patched kernel with no more registers than the
  original kernel when more would cost an occupancy step at its block size. FAISS IVF showed the
  same sensitivity the other way (`gpu/fivf-1532-20261211`).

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
- `out/`: `analysis-a2.txt`, `analysis-a3.txt`, `out-vpre.log`, `out-v1.log`, `out-v2.log`,
  `out-w1.log`, `out-w2.log`, `var-static.txt`, `var-static-r60.txt`, `maxnreg-scan.txt`,
  `orig-mmvq-regs.txt`, `ovr/` (the variants as diffs of L3's dump), `analysis.txt` (r1, r2), `analysis-pre.txt`, `out-pre.log`, `out-r1.log`, `out-r2.log`,
  `out-dump-lat.log`, `lat-static.txt`, `lat-occ.txt`, `lat-nsys.txt`, `mo1530l-regs.txt`,
  `out-dump-mo1530l-p0.log`, `static/` (ptxas reports of the mmvq module per build).
