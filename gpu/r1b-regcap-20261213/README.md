# R1b: cap a probed kernel only where it loses blocks per SM (2026-12-13) - kept

User 12-12: "做寄存器上限", on the offer: cap a patched kernel at the original's register count
when it has more registers *and* that costs a block per SM. The first form
(`gpu/r1-regcap-20261212`, bpftime e13d3a775) left out the second condition and was not kept.
Rules: `RULES-r1.md`, amendment R1b and its G2 note, written before R1b's build and timed runs.

## Outcome

| latency histogram (`lat`), passes b1 / b2 | p0 (plan start) | L3 | **R1b** | R1b - L3 | R1b - p0 |
|---|---:|---:|---:|---|---|
| tg128 | 18.23 / 18.27% | 19.28 / 19.26% | **16.59 / 16.59%** | -2.70 / -2.67 points, cheaper in both passes | -1.65 / -1.68, cheaper in both passes |
| pp512 | | 0.19 / 1.06% | 0.34 / 1.19% | +0.15 / +0.13, within | |

- **Kept by the keep rule:** the only program R1b compiles differently from L3 is that module, and
  it is cheaper on tg and within on pp; every other compiled program equals L3's byte for byte.
- bpftime c508f10d0 (+ d54b233ca, README link) on `proto/map-model-70f7bc1f`; frozen build
  `builds/r1b-c508f10d0` (agent a87af976; pass libraries the same files as L1-L3's).
- 18 of 18 timed items valid, counts exact; clocks fixed. Base: pp 2491.1 / 2517.4 t/s, tg 68.00 /
  68.00 t/s; resolution pp 0.96 / 0.14%, tg 0.10 / 0.003%.

## The change (c508f10d0)

A probed kernel with a recorded original register count is capped only if, at the block size it
declares (`.maxntid`/`.reqntid`), its patched registers give fewer blocks per SM than the
original's: the least of registers (groups of 8 per thread), warps, blocks and shared memory, with
the per-SM limits read from the device at the load-time check. A kernel that declares no block
size is not capped. A try fits when the capped kernel gets the original's blocks per SM back. The
limits are in the module cache key. Everything else as the first form (`.maxnreg` original + 4,
then original; spill guard; off with `BPFTIME_CUDA_REG_CAP=0`).

## Checks

| check | result |
|---|---|
| `[reg-cap]` tests: the formula against the driver's answers recorded on Orin (mul_mat_vec_q at 128 threads 9 / 8 / 10 blocks for 56 / 64 / 48 registers; IVF at 64 threads 16 for 57 and 64; k-selection at 128 threads 10 / 9 for 48 / 49); the decision (mmvq capped; IVF, rms_norm 33/38 vs 32, rope_norm, no declared size: not); the declared block size; shared memory from the log | 6 of 6 (136 assertions) |
| suites: record stream; other GPU suites + `[cuda-no-device]`; `bpftime_nv_attach_tests` | 25/25; 81/81 + 1/1; 127 of 128 (only `[ptx-failure]`; 3 new cases) |
| G2: 71 probe objects (dumps) and the five tools on pp/tg, empty caches (`out/g2-r1b.txt`) | one cap in the whole matrix: `lat`'s Q4_K mul_mat_vec_q, 64 -> 56 registers, 8 -> 9 blocks of 128 per SM (pp and tg, one module); 84 of the 85 compiled programs equal L3's byte for byte, the other is that module |
| G3: `lat` on pp and tg, two passes | table above |

A file the argument rests on: at 40 registers or fewer registers never limit blocks per SM on this
GPU (48 warps x 32 threads x 40 = 61,440 of 65,536), so rms_norm (32-38) and rope_norm (17-34) can
never gain from a cap; the tests check them at every block size from 32 to 1024.

The capped module compiles twice at a cold start (26 -> 53 s); warm starts read the cache. All runs
used cache directories under `proto/r1` and `proto/rt`; the user's `~/.cache` was not written.

## Predictions against results

| prediction (amendment R1b) | result |
|---|---|
| one cap in the whole matrix, `lat`'s Q4_K mul_mat_vec_q | held |
| every other compiled program equal to L3's | held (84 of 85; the 85th is the capped module) |
| `lat` tg about 16.5-17% | 16.59 / 16.59% |

## Files

- `RULES-r1.md`; `scripts/`: `g2_r1b.py`, `run_r1.sh`, `run_cum_r1.sh`, `dumps.sh`, `run_rt.sh`,
  `analyze_rt.py`.
- `out/`: `g2-r1b.txt`, `out-dumps-r1b.log`, `out-tools-g2-r1b.log`, `out-r1b-pre.log`,
  `out-r1b-b1.log`, `out-r1b-b2.log`, `analysis-r1b.txt`, `g1/`.
