# Step S1: 1532's lookup inlined, threads numbered warp-adjacent (2026-12-09)

User 12-09 ("按推荐来", after K11): build the plan's next step, S1 (`gpu/opt-plan-20261207/PLAN.md`,
section 4; decision 2 (a), the index changes). K11's other candidate, a register cap on patched
kernels, is not built. Rules: `RULES-s1.md`, written before any code of this step. Each gate's
outcome was appended there before the next step ran.

**Built:** bpftime efbc0cad3 on `proto/map-model-70f7bc1f`, on top of S2 (c4982a786).
- **The inline lookup.** A lookup of 每线程数组(1532) with a constant map fd becomes inline code
  in the routing pass, when the map has a device copy (`device_array_lookup`). The code takes the
  copy and the geometry as immediates and checks both bounds. There is no helper call and no
  map-type dispatch. Other 1532 lookups keep helper 1.
- **The thread number.** Both paths number threads warp-adjacent. The number is the block's
  linear number times the block size, plus the thread's linear number in its block, with x
  fastest. One-dimensional launches keep the old number.
- **The warning.** The inline path prints nothing for a thread outside the map. Instead the agent
  warns once per map, on the CPU, after a launch of probed code with more threads than the map
  covers. Graph launches are not checked.

Example of the inline code, from the RoPE-K module: `inline-lookup-ropek.ptx.txt`.

## Outcome

- **S1 is kept.** On no cell is the 1532 probe on S1 slower than on S2 beyond resolution
  (statement 4: none).
- **S1 gains on all three cells, beyond resolution, in both passes (statement 2).** The empty
  probe did not change (statement 1).
- **fsel: 1532's cost fell from 34.1-34.5 ms to 0.43-0.58 ms per run (3.47-3.51% to 0.04-0.06% of
  the empty probe).**
  - Statement 3 ("P14 removed": the cost on S1 within resolution) is **not** met. The remainder is
    beyond the 0.146 ms resolution in both passes. What it is has not been measured.
  - The plan's bound was "about all of P14". S1's gain is 3.42% / 3.46% of the empty probe.
- **tg: 1532's drop fell from 24.4-24.5% to 16.4-16.7%.**
  - The gain is 7.55 / 7.82 points of the empty probe's tokens/s.
  - Read as the difference of the two drops, it is 7.98 / 7.79 points.
  - That is at or just under the low edge of the plan's bound (8-9 points). The resolution is
    0.26-0.67 points. A gain below its bound is reported here and is no reason to revert.
- **pp: 1532's drop fell from 9.8-9.9% to 0.66-0.84%.**
  - The gain is 9.07 / 9.15 points of the empty probe, or 9.04 / 9.16 points as the difference of
    the two drops. The bound was about 9.
  - The remaining 0.66-0.84% is within resolution by the rule, but only because of pass 2.
    - Pass 2's resolution, 0.75%, comes from one noisy run: `e1`'s samples 3-5 were 2498.04,
      2516.50 and 2516.77.
    - In pass 1 alone, 0.84% exceeds that pass's resolution of 0.19%.
  - So the remainder is not shown to be zero.
- **Registers (G2, before the runs).**
  - fsel's `l2SelectMinK` is 48 registers on S1 (S2: 49). An SM holds 10 of its blocks (S2: 9).
    The gain on fsel is consistent with that, which is K11's finding. The timed runs do not
    separate the register drop from the removed call.
  - tg's `mul_mat_vec_q` stays at 56 registers.
  - pp's `rope_norm` falls from 32 to 17 registers. The runs do not separate the warp-adjacent
    number from the inline code on pp either.

## Gates (before the timed runs; details in `RULES-s1.md`)

- **G0 (toolchain).** The unchanged trampoline source, regenerated with clang++-16, gave the
  committed `trampoline_ptx.h` byte for byte.
  - The Makefile names clang++-17, which this board does not have.
  - clang++-15 gives a different header.
- **G1 (tests).**
  - `[device-array-routing]`: 7 cases, 51 assertions.
  - `[gpu-device-array]`, the same-slot test, passes on four launches:
    - one-dimensional;
    - a 2-D grid of 1 × 256 × 1 blocks;
    - a 3-D grid of 3 × 2 × 2 blocks of 8 × 4 × 2;
    - 20 × 256 threads, past the map's 4,096.

    On every launch the inline and the called pointer are equal for every thread. No slot is
    wrong or repeated, and threads past the map get NULL from both paths. The one-dimensional
    launch gives the old number.
  - **The control.** It swaps `tid.x` and `tid.y` in the inline text. It is caught on the 1-D
    and 3-D launches and, as expected, not on the 1 × 256 × 1 blocks. The first expectation was
    wrong; the correction is in `RULES-s1.md`, "G1 first run".
  - nv_attach tests: 106 of 107 pass. `[ptx-failure]` failed before this change too.
  - The runtime GPU suites pass.
- **G2 (registers).** ptxas sm_87 -O3 -v on the dumped patched modules, plus the driver's occupancy
  calculator (`g2-s1.txt`, `ptxas/`):

  | kernel | S2 (c4982a786) | S1 (efbc0cad3) |
  |---|---|---|
  | fsel `l2SelectMinK<int, float, 32, 2, 128>` | 49 registers, 632 B frame, 9 blocks per SM | **48 registers, 592 B frame, 0 spills, 10 blocks per SM (passes)** |
  | tg `mul_mat_vec_q` (the probed instance) | 56 registers, 632 B frame | 56 registers, 592 B frame |
  | pp `rope_norm` | 32 registers, 632 B frame | 17 registers, 592 B frame |

  Each S1 dump made one lookup inline. No other entry in the three modules changed.
- **G3 (exact counts).** These hold in every run of `m1` and `m2`:

  | cell | sum | nonzero words | failed lookups | runs |
  |---|---:|---:|---:|---:|
  | fsel | 4,456,448 | 65,536 | 0 | 20 |
  | tg | 15,711,207,424 | 720,896 | 0 | 4 |
  | pp | 69,206,016 | 524,288 | 0 | 4 |

  The `pre` check (`-r 1`) counted the same on both builds.

## Validity

- **Runs.**
  - fsel: 50 processes (2 passes × 5 items × 5).
  - tg and pp: 20 llama-bench processes (2 passes × 2 cells × 5 items, `-r 5` each).
  - All had rc 0 for client and server, with no override and no dump lines.
- **Builds.** The runner logged the frozen copies' md5s before every unit:
  - S2 `builds/s2-c4982a786`: agent 011ee02a…, server 52e2a7d6…;
  - S1 `builds/s1-efbc0cad3`: agent 9476c935…, server d342d2b7….
- **Clocks.** All 140 clock lines read cpu5 1,728,000 kHz, GPU 1,020 MHz and EMC 3,199 MHz.
- **The analyzer.** `analyze_s1.py` was edited once after the runs, and only a printed string
  changed (`drop %%` to `drop %`). `analysis-s1.txt` is its output after that edit.

## Items

All items use the same cell and probe object; only the build changes.
- `e2`: the empty probe on S2.
- `ea2`: the empty probe on S2, a second time (the A/A pair).
- `m2`: the 1532 minimal probe on S2.
- `e1`: the empty probe on S1.
- `m1`: the 1532 minimal probe on S1.

## fsel (ms per run, FAISS's region timer; lower is better)

| item | pass 1 (`s1f-p1-20261209-201843`) | pass 2 (`s1f-p2-20261209-210042`) | shift |
|---|---:|---:|---:|
| `e2` | 984.207 | 984.062 | 0.145 |
| `ea2` | 984.142 | 984.184 | 0.042 |
| `m2` | 1018.319 | 1018.559 | 0.240 |
| `e1` | 984.041 | 984.046 | 0.005 |
| `m1` | 984.617 | 984.471 | 0.146 |

| difference | pass 1 / pass 2 (ms) | resolution | % of `e` | reading |
|---|---|---:|---|---|
| cost on S2 (`m2 - e2`) | +34.112 / +34.497 | 0.240 | 3.47 / 3.51 | beyond |
| cost on S1 (`m1 - e1`) | +0.576 / +0.425 | 0.146 | 0.06 / 0.04 | beyond (statement 3: no) |
| empty (`e1 - e2`) | -0.166 / -0.016 | 0.145 | | within (statement 1: yes) |
| S1 against S2 (`m1 - m2`) | -33.702 / -34.088 | 0.240 | -3.42 / -3.46 of `e2` | beyond, faster (statement 2: yes) |
| A/A (`ea2 - e2`) | -0.065 / +0.122 | 0.145 | | within |

The resolution is the largest of these: the A/A, `e2`'s pass shift, and the pass shifts of the two
items compared.

**The two levels.** K10's and K11's runs fell on two levels about 10 ms apart. This time they did
not:
- the empty items lie at 983.3-986.4 ms;
- `m2` lies at 1017.9-1021.4 ms;
- `m1` lies at 984.1-986.4 ms.

The scatter of about 2-3 ms inside an item is descriptive only.

## tg (`mul_mat_vec_q`, llama-bench `-p 0 -n 128`, tokens/s; higher is better)

Medians of 5 samples. The spread of samples 3-5 is in brackets.

| item | pass 1 (`s1l-p1-20261209-205323`) | pass 2 (`s1l-p2-20261209-213523`) |
|---|---:|---:|
| `e2` | 66.63 [0.04%] | 66.59 [0.03%] |
| `ea2` | 66.18 [0.26%] | 66.48 [0.04%] |
| `m2` | 50.39 [0.02%] | 50.26 [0.09%] |
| `e1` | 66.30 [0.01%] | 66.63 [0.04%] |
| `m1` | 55.42 [0.04%] | 55.47 [0.02%] |

| reading (drop `1 - first / second`, %) | pass 1 / pass 2 | resolution, pass 1 / pass 2 | reading |
|---|---|---|---|
| cost on S2 (`m2` against `e2`) | 24.38 / 24.53 | 0.668 / 0.257 | beyond |
| cost on S1 (`m1` against `e1`) | 16.40 / 16.74 | 0.668 / 0.499 | beyond |
| empty (`e1` against `e2`) | 0.50 / -0.06 | 0.668 / 0.499 | within (statement 1: yes) |
| S1 against S2 (`m1` against `m2`) | -10.00 / -10.38 | 0.668 / 0.257 | beyond, faster (statement 2: yes) |
| A/A (`ea2` against `e2`) | 0.67 / 0.17 | 0.668 / 0.447 | within |

The -10% row is relative to `m2`: `m1` runs about 10% more tokens/s than `m2`. In points of the
empty probe the gain is 7.55 / 7.82, and the bound of 8-9 points is in that unit.

## pp (RoPE-K, llama-bench `-p 512 -n 0`, tokens/s; higher is better)

| item | pass 1 | pass 2 |
|---|---:|---:|
| `e2` | 2502.18 [0.03%] | 2498.25 [0.09%] |
| `ea2` | 2501.25 [0.05%] | 2498.53 [0.04%] |
| `m2` | 2254.96 [0.07%] | 2253.09 [0.02%] |
| `e1` | 2502.85 [0.03%] | 2498.04 [0.75%] |
| `m1` | 2481.80 [0.15%] | 2481.65 [0.08%] |

| reading (drop, %) | pass 1 / pass 2 | resolution, pass 1 / pass 2 | reading |
|---|---|---|---|
| cost on S2 (`m2` against `e2`) | 9.88 / 9.81 | 0.157 / 0.157 | beyond |
| cost on S1 (`m1` against `e1`) | 0.84 / 0.66 | 0.192 / 0.750 | within by the rule (pass 1 alone beyond) |
| empty (`e1` against `e2`) | -0.03 / 0.01 | 0.192 / 0.750 | within (statement 1: yes) |
| S1 against S2 (`m1` against `m2`) | -10.06 / -10.14 | 0.157 / 0.157 | beyond, faster (statement 2: yes) |
| A/A (`ea2` against `e2`) | 0.04 / -0.01 | 0.157 / 0.157 | within |

In points of the empty probe the gain is 9.07 / 9.15. The bound was about 9 of 9.7-9.9.

## Behaviour that changed

- **Slot numbering.** 1532 slots are numbered warp-adjacent on multi-dimensional launches. A tool
  that reads 1532's slots by the old number sees a different order on 2-D and 3-D launches.
  One-dimensional launches are unchanged.
- **Warnings.**
  - A thread past the map is warned about on the CPU, once per map, at the launch. This happens
    on both launch hooks, on the load-substitution and the late paths. Graph launches are not
    checked.
  - On the inline path, a key past the map's entries gets NULL with no warning at all. The
    called path still prints its device warning for both.

## Not concluded here

- The acceptance of section 5 of the plan, after all steps.
- The remainder on fsel (0.43-0.58 ms per run).
- Other kernels' register counts with S1.
- 1532's footprint (P9). By design it does not change.

## Files

- `RULES-s1.md`: rules, gate outcomes and the one amendment (B1), all appended in order.
- `scripts/`:
  - `run_s1f.sh` (fsel) and `run_s1l.sh` (tg, pp) are the runners;
  - `passes_s1.sh` is the pass driver (`dump`, `pre`, `p1`, `p2`);
  - `g2_s1.py` is G2;
  - `analyze_s1.py` reads the passes.
- **Outputs and logs.**
  - `out/` holds every unit's output, with `driver.log` per pass.
  - `runs/` holds the pass drivers' logs: `dump`, `pre`, and `p` for `p1` + `p2`.
- **Analysis and gates.**
  - `analysis-s1.txt`: the analyzer's output.
  - `g2-s1.txt` and `ptxas/`: G2's report and the ptxas reports of the six dumped modules.
- `inline-lookup-ropek.ptx.txt`: one inline lookup as emitted.
- **Not kept here.** The dumped PTX (35 MB) and the cubins (20 MB) are not copied. They are made
  again from the frozen builds by the `dump` items.
