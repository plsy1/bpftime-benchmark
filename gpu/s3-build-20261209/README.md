# Step S3: 1530's carry in a register (2026-12-09)

User 12-09 ("做 S3", after S1): build plan step S3 (`gpu/opt-plan-20261207/PLAN.md`, section 4).
Its check K1 (`gpu/opt-checks-20261207`) passed on 12-07. Rules: `RULES-s3.md`, written before any
code of this step. Each gate's outcome, and one runner fix, were appended there before the next
step ran.

**Built:** bpftime 6fb19426b on `proto/map-model-70f7bc1f`, on top of S1 (efbc0cad3; 8d6aa64d7
docs).
- **Before.** A kernel whose probes reach 线程本地 map(1530)'s area only by value kept the area's
  8-byte word in a `.local` slot of its own (`__bpftime_tv`). It stored the word at the kernel's
  start and after every call that writes it, and loaded it before every call that takes it.
- **Now.** The word is a register of the kernel (`%bpftime_tv0`). The loads and stores became
  register moves.
- **The text.** This is K1's `reg` rung, up to the register's name. The S3 build's patched PTX
  equals that rung applied to the S1 build's, byte for byte after the rename (G2 (b)).
  `carry-ludi.diff.txt` shows the five lines that change in `lud_internal`.
- **Unchanged:** the memory form, the probe functions, and every other map.

## Outcome

- **S3 is kept.** No probe is dearer on S3 than on S1 beyond resolution, in either cell
  (statement 4: none).
- **With a live value, the exit reading the entry's value (`mo1530l`), S3 gains beyond resolution
  in both cells (statement 2).** The gain is above the plan's bound in both:

  | cell | 1530's cost on S1 | on S3 | gain | gain per thread execution | plan bound (K1 `reg`) |
  |---|---|---|---|---|---|
  | ludi (ms per run) | 4.553 / 4.549 | 0.297 / 0.330 | 4.202 / 4.138 (92.3 / 90.9%) | 0.024 ns | 3.89-3.91 ms (66-67%) |
  | tg (µs per token) | 743.7 / 686.7 | 461.1 / 433.0 | 237.5 / 236.9 (31.9 / 34.5%) | 0.010 ns | 174-189 µs (19-20%) |

  - Values are pass 1 / pass 2. The % is the share of the probe's cost on S1.
  - Per thread execution = the gain divided by 176,865,280 thread executions per run (ludi) or
    24,510,464 per token (tg), as in K1.
  - The cost left on S3 is beyond resolution in both cells. It is the rest of the probe, and these
    runs do not split it.
- **Why the gains exceed the bound is not known.** K1 timed its rung on the build of 12-06
  (9cbfc34e1); S2 and S1 have changed every module since. So the base is not the same.
- **With a dead value, the exit not reading it (`mo1530`), 1530's cost is gone.**
  - ludi: 5.506 / 5.607 ms gained (98.5 / 99.4%).
  - tg: 364.7 / 287.6 µs per token (104.0 / 93.5%).
  - What is left, `d3 - e3`, is within resolution in both cells by the two-pass rule.
  - On tg, pass 1 alone is beyond: -59.0 µs against a resolution of 57.8, because `e3`'s pass-1
    median sits 45 µs above `e1`'s. Pass 2 is +3.1 µs.
  - This was report-only (statement 3); the 12-06 bound was "up to 90%" on lud.
- **The empty probes did not change** (statement 1). Their patched PTX is byte-identical on both
  builds (G2 (a)), and `e3 - e1` is within resolution in both cells.
- **Registers (G2).**
  - `lud_internal` goes from 36 to 34 registers.
  - `mul_mat_vec_q` stays at 56.
  - FAISS's `l2SelectMinK` with the live-value probe stays at 48 registers and 10 blocks per SM.
    That is the case the timed cells could not show (K11's mechanism); it holds.
  - Every 1530 probe's 8 B stack and its `STL`/`LDL` are gone.

## Gates (before the timed runs; details in `RULES-s3.md`)

- **G1 (tests).**
  - `[tl-byvalue]`: 9 cases, now with the register text. The negative checks look for
    `bpftime_tv`.
  - `[gpu-tl-byvalue]` (new):
    - An entry probe writes a nonzero per-thread value, and the exit reads it back. The entry
      call is guarded, so threads with `tid.x % 4 == 3` skip it.
    - 768 of 1,024 threads read their own value, and 256 read 0.
    - The control deletes the write-back move. It is caught on exactly the 768 calling threads,
      as predicted in the rules.
  - nv_attach tests: 106 of 107 pass. `[ptx-failure]` failed before this step too.
  - The runtime GPU suites pass.
- **G2 (static).** `g2-s3.txt`; the ptxas reports are in `ptxas/`.
  - (a) `empty2` is byte-identical on both builds.
  - (b) S3's `mo1530l` equals K1's `reg` variant of S1's, renamed, on ludi and on tg.
  - (c) S3's `mo1530` has no `STL`/`LDL` and a 0 B stack.
  - (d) fsel with `mo1530l` has 10 blocks per SM on both builds.

  | probed kernel | S1 | S3 |
  |---|---|---|
  | ludi `empty2` | 34 regs, 0 B | 34 regs, 0 B |
  | ludi `mo1530l` | 36 regs, 8 B, STL 2, LDL 1 | 34 regs, 0 B, none |
  | ludi `mo1530` | 36 regs, 8 B, STL 2 | 34 regs, 0 B, none |
  | tg `empty2` | 56 regs, 0 B | 56 regs, 0 B |
  | tg `mo1530l` | 56 regs, 8 B, STL 2, LDL 1 | 56 regs, 0 B, none |
  | tg `mo1530` | 56 regs, 8 B, STL 2 | 56 regs, 0 B, none |
  | fsel `mo1530l` | 48 regs, 8 B, STL 2, LDL 1; 10 blocks per SM | 48 regs, 0 B, none; 10 blocks per SM |
  | fsel `mo1530` | 48 regs, 8 B, STL 2; 10 blocks per SM | 48 regs, 0 B, none; 10 blocks per SM |

  K1's notes gave 168 registers and 0 B stack for tg in every form. In this dump that is the
  module's first `mul_mat_vec_q` entry (`…ggml_type21ELi8…`, 168 registers, 0 B). A match on part
  of the name most likely found that entry. The probed instance has 56.
- **G3 (semantics, every run).**
  - Every `mo1530l` and `mo1530` run logged one by-value kernel and none kept in memory.
  - Every `mo1530l` check sum was 0. The check counts runs where the exit read a value that
    differs from the entry's.

## The first `dump` pass and the runner fix

- **What happened.** The first untimed `dump` pass ran tg with `CUDA_MODULE_LOADING=EAGER`; the
  runner set it for every cell. Its first tg unit was killed by the kernel's OOM killer.
- **Against the rules.** "Cells, as K1" means EAGER on ludi only.
- **What was done.**
  - I stopped the pass and fixed the runner: tg now uses the driver's default loading.
  - The partial dumps were deleted, and the pass was run again (`runs/out-s3-dump-oom.log`, then
    `runs/out-s3-dump.log`).
- **Effect on results.** None: no timed run came before the fix.

## Validity

- **Runs.**
  - ludi: 140 processes (2 passes × 7 items × 10).
  - tg: 14 llama-bench processes (2 × 7, `-r 5`).
  - All were VALID: rc 0, the right build's md5s, no override, and G3's line and check sum.
- **Clocks.** All 308 clock lines read cpu5 1,728,000 kHz, GPU 1,020 MHz and EMC 3,199 MHz.
- **Builds.**
  - S1 `builds/s1-efbc0cad3`: agent 9476c935…, server d342d2b7….
  - S3 `builds/s3-6fb19426b`: agent 3abb12aa…, server 5747c3a7….

## Items

- `e1`, `ea1`: `empty2` (empty entry and exit probes) on S1, twice. This is the A/A pair.
- `e3`: `empty2` on S3.
- `l1`, `l3`: `mo1530l` on S1 and on S3. The exit uses the entry's value.
- `d1`, `d3`: `mo1530` on S1 and on S3. The exit does not use the value.

## ludi (Rodinia `lud -s 2048`, `lud_internal`, ms per run; lower is better)

Medians of 10 processes.

| item | pass 1 (`s3-p1-20261209-225207`) | pass 2 (`s3-p2-20261209-231426`) | shift |
|---|---:|---:|---:|
| `e1` | 53.230 | 53.317 | 0.087 |
| `ea1` | 53.218 | 53.337 | 0.119 |
| `e3` | 53.283 | 53.398 | 0.115 |
| `l1` | 57.782 | 57.866 | 0.084 |
| `l3` | 53.581 | 53.728 | 0.148 |
| `d1` | 58.822 | 58.956 | 0.133 |
| `d3` | 53.316 | 53.349 | 0.032 |

| difference | pass 1 / pass 2 (ms) | resolution | reading |
|---|---|---:|---|
| `l1 - e1` (cost on S1, live) | +4.553 / +4.549 | 0.087 | beyond |
| `l3 - e3` (cost on S3, live) | +0.297 / +0.330 | 0.148 | beyond |
| `d1 - e1` (cost on S1, dead) | +5.593 / +5.639 | 0.133 | beyond |
| `d3 - e3` (cost on S3, dead) | +0.033 / -0.050 | 0.115 | within |
| `e3 - e1` (empty) | +0.053 / +0.082 | 0.115 | within |
| `l3 - l1` (live value) | -4.202 / -4.138 | 0.148 | beyond, faster |
| `d3 - d1` (dead value) | -5.506 / -5.607 | 0.133 | beyond, faster |
| `ea1 - e1` (A/A) | -0.011 / +0.020 | 0.119 | within |

## tg (llama-bench tg128, `mul_mat_vec_q`, µs per token; lower is better)

The value is 1e6 / the median of samples 3-5 (tokens/s); one process per item per pass. The spread
of samples 3-5, in µs per token, is in brackets.

| item | pass 1 (`s3-p1-20261209-230705`) | pass 2 (`s3-p2-20261209-232924`) | shift |
|---|---:|---:|---:|
| `e1` | 15212.6 [0.9] | 15208.8 [10.4] | 3.8 |
| `ea1` | 15270.4 [52.8] | 15208.8 [2.0] | 61.6 |
| `e3` | 15257.8 [6.8] | 15225.6 [5.6] | 32.2 |
| `l1` | 15956.4 [3.0] | 15895.6 [1.6] | 60.8 |
| `l3` | 15718.8 [6.2] | 15658.6 [1.9] | 60.2 |
| `d1` | 15563.5 [103.4] | 15516.3 [6.3] | 47.2 |
| `d3` | 15198.8 [20.6] | 15228.7 [12.4] | 30.0 |

In tokens/s:

| | `e1` | `l1` | `l3` | `d1` | `d3` |
|---|---|---|---|---|---|
| pass 1 / pass 2 | 65.74 / 65.75 | 62.67 / 62.91 | 63.62 / 63.86 | 64.25 / 64.45 | 65.80 / 65.67 |

| difference | pass 1 / pass 2 (µs per token) | resolution, pass 1 / pass 2 | reading |
|---|---|---|---|
| `l1 - e1` | +743.7 / +686.7 | 60.8 / 60.8 | beyond |
| `l3 - e3` | +461.1 / +433.0 | 60.2 / 60.2 | beyond |
| `d1 - e1` | +350.8 / +307.5 | 103.4 / 47.2 | beyond |
| `d3 - e3` | -59.0 / +3.1 | 57.8 / 32.2 | within by the rule (pass 1 alone beyond) |
| `e3 - e1` | +45.1 / +16.8 | 57.8 / 32.2 | within |
| `l3 - l1` (live value) | -237.5 / -236.9 | 60.8 / 60.8 | beyond, faster |
| `d3 - d1` (dead value) | -364.7 / -287.6 | 103.4 / 47.2 | beyond, faster |
| `ea1 - e1` (A/A) | +57.8 / 0.0 | 61.6 / 61.6 | within |

The resolution is the largest of these:
- the A/A difference;
- `e1`'s pass shift;
- the pass shifts of the two items compared;
- their sample spreads.

Pass 1's tg resolution is wide (`ea1`'s and `d1`'s spreads). Even so, the live-value gain is
3.9 times it.

## Not concluded here

- pp and other kernels (not timed).
- Other kernels' register counts with S3. A live 64-bit register across the kernel body was
  checked on three kernels only.
- The acceptance of section 5 of the plan, after all steps.
- What the remaining cost of the live-value probe on S3 is.
- Why the gains exceed K1's.

## Files

- `RULES-s3.md`: the rules, gate outcomes, the runner fix and the pre-check outcome, all appended
  in order.
- `scripts/`:
  - `run_s3.sh`: the runner;
  - `passes_s3.sh`: the pass driver for `dump`, `pre`, `p1` and `p2`;
  - `g2_s3.py`: G2;
  - `analyze_s3.py`: the timed reading;
  - `build_s3.sh`: builds the fsel live-value probe.
- **Outputs and logs.**
  - `out/` holds every unit's output, with `driver.log` per pass and cell.
  - `runs/` holds the pass drivers' logs.
- **Analysis and gates.**
  - `analysis-s3.txt`: the analyzer's output.
  - `g2-s3.txt` and `ptxas/`: G2's report and the ptxas reports of the 16 dumped modules.
  - `carry-ludi.diff.txt`: the kernel's changed lines.
- **Not kept here.** The dumped PTX (88 MB) and the cubins with their SASS (51 MB). The frozen
  builds make them again.
