# R1, first form: probed kernels keep the original's register groups (2026-12-12) - not kept

User 12-12: "做寄存器上限". Follow-up of `gpu/real-tools-20261212` (A3: S3 gave the latency
histogram's Q4_K mul_mat_vec_q 64 registers against the unpatched kernel's 56, one block per SM
fewer). Rules written before the build and every run: `RULES-r1.md` (the G2 result and G3's item
list added before G3's runs).

## Outcome

- **This first form is not kept.** The step the user approved caps a kernel when it has more
  registers than the original *and* that costs a block per SM; this form (bpftime e13d3a775,
  frozen `builds/r1-e13d3a775`) left out the second condition and caps whenever the patched
  kernel needs more register groups (8 per thread). It made `latmix` on pp512 dearer in all
  three looks (pre-check +0.87, then +1.20 / +2.11 points), and every earlier step was kept only
  if nothing got slower. The form with the occupancy condition is R1b (`gpu/r1b-regcap-20261213`).
- What this form does is correct: it caps exactly where a kernel needs more groups than the
  original, and the capped kernels come back within the original's groups without spills.
- **It helps where occupancy was lost and hurts elsewhere:**

| tool, workload (G3, passes t1 / t2) | L3 | R1 | R1 - L3 |
|---|---:|---:|---|
| latency histogram (`lat`), tg128 | 19.27 / 19.83% | 17.21 / 16.55% | **-2.06 / -3.28 points, cheaper in both passes** |
| `latmix`, pp512 | 38.90 / 38.99% | 40.10 / 41.10% | **+1.20 / +2.11, dearer in both passes** |
| `lat`, `latold` pp512; `latmix`, `histold` tg128 | | | within |
| `histold`, pp512 | 27.18 / 27.10% | 26.82 / 26.78% | -0.35 / -0.32, mixed |
| cells: pp and srad1 with 1533 (cost against the build's empty probe) | | | within |

- On tg128, `lat` on R1 (17.2 / 16.6%) against the plan's start p0 (18.3 / 18.3%): -1.11 / -1.72,
  mixed against this set's wider tg resolution (0.63 / 0.40%).
- **`latmix` on pp got dearer; the cause is not separated.** Its capped kernels are rms_norm
  (38 -> 32 registers) and rope_norm (34 -> 24). At 40 registers or fewer, registers never limit
  blocks per SM at any block size on this GPU (48 warps x 32 threads x 40 = 61,440 of 65,536
  registers, so the 48-warp limit binds first), so neither cap can have restored occupancy.
  Whether the slowdown is the capped code itself was not measured separately, and `histold` on
  pp, whose rope_norm was capped the same way (32 -> 24), did not get dearer (mixed, slightly
  cheaper).

## Checks

| check | result |
|---|---|
| G1: `[reg-cap]` tests (info-log parser incl. device functions after an entry; groups of 8; `.maxnreg` insertion, lowering, no longer-name match) | 3 of 3 (24 assertions) |
| G1: record stream 25/25; other GPU suites 81/81 + `[cuda-no-device]` 1/1; `bpftime_nv_attach_tests` | as L3; 124 of 125 (only `[ptx-failure]`; 3 new cases) |
| G2: 71 probe objects (dumps, empty cache) and the five tools on pp/tg | dumps 71/71 byte-identical to L3; caps in 9 runs (`out/g2-r1.txt`): of the 71 objects only `pp:mo1533` (rope_norm 25 -> 24, original 17) and `srad1:mo1533` (25 -> 24, original 23); tools: `lat` (mmvq 64 -> 56; rms_norm 33 -> 32 on tg), `latmix` and `latold` (rms_norm 38 -> 32, rope_norm 34 -> 24), `histold` (rope_norm 32 -> 24); all within the original's groups, none kept uncapped |
| G3: tools (38 of 38 valid) and cells (72 of 72 valid), two passes each | table above; counts exact (the cells' "DIFFERENT" label only means no 1534 item ran to compare attempts with; the 1533 sums equal 12-03's and are equal on both builds) |
| G4: `BPFTIME_CUDA_REG_CAP=0` on `lat` tg128 | no cap line, the kernel at 64 registers (read from the cache entry), 54.93 t/s (L3: 54.9) |

The cap costs cold-start compile time: a capped module compiles up to three times (`lat`'s mul_mat_vec_q module 26 s -> 53 s, two compiles);
warm starts read the cached result. All runs used cache directories under `proto/r1` and
`proto/rt`; the user's `~/.cache` was not written.

## Predictions against results

| prediction (`RULES-r1.md`) | result |
|---|---|
| `lat`'s Q4_K kernel capped to 56, first try | held (`.maxnreg 60` -> 56) |
| few other caps | 2 of 71 objects, but every tool except `hist` had one |
| `lat` tg about 16.5-17%, cheaper than L3 and p0 beyond resolution | 17.2 / 16.6%; cheaper than L3 in both passes, against p0 mixed |

## Next: R1b

Cap a kernel only when its patched registers give fewer blocks per SM than the original's at its
declared block size (`.maxntid`/`.reqntid`), under the per-SM limits (65,536 registers, 48
warps, 16 blocks, shared memory); kernels with no declared block size are not capped. In this
round that rule caps only `lat`'s mul_mat_vec_q (`gpu/r1b-regcap-20261213`).

## Files

- `RULES-r1.md`; `scripts/`: `run_r1.sh`, `run_cum_r1.sh`, `dumps.sh`, `g2_r1.py`,
  `analyze_cells.py`, `run_rt.sh`, `analyze_rt.py`.
- `out/`: `g2-r1.txt`, `out-dumps-r1.log`, `out-tools-g2.log`, `analysis-g3-tools.txt`,
  `analysis-g3-cells.txt`, `out-g3-*.log`, `out-g4.log`, `g4-regs.txt`, `out-r1smoke.log`, `g1/`.
