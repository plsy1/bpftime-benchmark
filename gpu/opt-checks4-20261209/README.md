# Check K11: what in the dispatch part costs P14 on fsel (2026-12-09)

User 12-09 ("做 K11"). Rules: `RULES-k11.md`, written before every run of this round. Its
amendments (A1-A4) and the outcome of each step were appended there before the next step ran.

K10 (`gpu/opt-checks3-20261208`) found that 每线程数组(1532)'s cost on FAISS k-selection (fsel, P14)
is carried by the dispatch part, `mo1532 - o1532-faithful`. That part is everything the
hand-written `faithful` helper removes from helper 1. K10 left three candidates inside it:
- (a) the 49th register's residency: fewer blocks per SM;
- (b) the kernel's own code compiled differently;
- (c) the code of helper 1's other paths: the `vprintf` warning sites, the host-call path and the
  dispatch chain.

K11 separates them with four more PTX overrides on the same S2 build (bpftime c4982a786, unchanged
since K10). Nothing in bpftime changed for K11.

## Outcome

- **The cost follows the number of blocks an SM can hold.**
  By the rule written before the runs, the pattern is (a)/(b), and residency is supported over
  the as-built body. In the words of amendment A4 this is "consistent with residency": the
  achieved occupancy of patched kernels cannot be measured here.

  | rung | what it removes from the as-built probe | blocks per SM | against `faithful` (pass 1 / pass 2) | class |
  |---|---|---:|---|---|
  | `o1532-nohost` | the host-call path | 9 | +41.95 / +41.83 ms, beyond resolution | keeps the cost |
  | `o1532-nowarn` | the five `vprintf` sites | 10 | +7.65 / +0.56 ms, within | loses it |
  | `o1532-bare` | both | 10 | -1.21 / -1.32 ms, within | loses it |
  | `o1532-r48` | nothing; compiled with `.maxnreg 48`, which gave 33 registers | 12 | -37.83 / -30.28 ms, beyond, below | loses it and runs faster |

- **Not the main carrier: the `vprintf` sites.** `r48` keeps all five and runs faster than
  `faithful`. (`nowarn` losing the cost fits this candidate too, so only `r48` speaks against it.)
  No rung has the sites at 10 blocks per SM, so a part of the cost from them, up to `r48`'s
  shortfall against its prediction (about 9 ms of the 40 ms added in the long launches, nsys),
  is not excluded.
- **Ruled out as the carrier:**
  - **The host-call path.** `nowarn` and `r48` keep it and lose the cost, while `nohost` has no
    host-call path and keeps the cost.
  - **The dispatch chain and the other map types' branches.** All four rungs keep them, and three
    lose the cost.
  - **"A body compiled differently costs in itself."** `nowarn` and `r48` each have a body of
    their own, unlike both the as-built body and `faithful`'s, and both lose the cost.
- **What tracks the cost is the block count.**
  - Items at 9 blocks per SM (`mo1532` with 49 registers, `nohost` with 50) carry it.
  - Items at 10 (`faithful`, `nowarn` and `bare`, with 47-48 registers) are within resolution of
    each other.
  - The item at 12 (`r48`, 33 registers) is below them, beyond resolution.
- **The probed kernel's own time carries the cost (nsys, one trace per item).**
  - `mo1532 - faithful` in the kernel's launch time is +38.64 ms per run. That is 0.93 / 1.18
    times the timed dispatch part.
  - The added time is in the long launches: +1,175.6 µs each, +12.67%. Losing one block per SM
    (10 to 9) predicts +11.1% to +14.3%.
- **K10's per-launch figures are replaced.** Its "about 0.5 ms per launch" and "about 29% of a
  launch of about 1.7 ms" averaged unlike launches (below).

## Rungs (static checks, before the runs)

All rungs are made from K10's as-built dump of `mo1532` (`make_k11.py`; `faithful` is K10's rung,
reused unchanged). Each keeps exactly one S2 gate load. SASS differences: `forms-k11.txt`.
ptxas per entry: `static-k11.txt`. The kernel's own code (entry to the first `EXIT`):
`body-k11.txt`. ptxas reports: `ptxas/` (and K10's for `faithful`).

| item | dispatch chain | `vprintf` sites | host-call path | registers (ptxas = runtime) | blocks per SM | frame | kernel SASS | own code is like |
|---|---|---:|---|---:|---:|---:|---:|---|
| `empty` | - | - | - | 48 | 10 | 0 | 3,256 | (1,604 instructions) |
| `mo1532` (as built) | yes | 5 | yes | 49 | 9 | 632 B | 3,912 | as built (1,616) |
| `o1532-faithful` | no | 0 | no | 48 | 10 | 592 B | 3,344 | `faithful` (1,607) |
| `o1532-r48` | yes | 5 | yes | 33 | 12 | 632 B | 3,944 | neither (1,642) |
| `o1532-nowarn` | yes | 0 | yes | 47 | 10 | 632 B | 3,816 | neither (1,612) |
| `o1532-nohost` | yes | 5 | no | 50 | 9 | 632 B | 3,776 | as built (1,612; 6 opcode lines differ) |
| `o1532-bare` | yes | 0 | no | 48 | 10 | 632 B | 3,680 | `faithful` (1,607; 0 opcode lines differ) |

- **`r48`.** `.maxnreg 48` on the one probed entry gave 33 registers with 0 spills, so it is not
  at `faithful`'s count as the first rule assumed. Amendment A1 timed it as it is; the name means
  "capped at 48, compiled to 33".
- **`nowarn`, `nohost`, `bare`.** These were planned as static-only variants. Amendment A1 timed
  all of them, because their register counts did not follow the removed code.
- **The bodies.** Two rungs keep a known body, and two have bodies of their own:
  - `nohost` keeps a body like the as-built one, at 9 blocks;
  - `bare` keeps a body like `faithful`'s, at 10 blocks;
  - `nowarn` and `r48` are compiled differently from both.
- **Blocks per SM** come from the driver's occupancy calculator
  (`cuOccupancyMaxActiveBlocksPerMultiprocessor` on the offline cubins, 128-thread blocks;
  `occ-k11.txt`). It was calibrated by `empty` = 10, which is ncu's reading of the unprobed
  kernel (below). The runtime registers are nsys's `registersPerThread` on all 68 launches of
  every item.

## Validity

- **Timed passes.** 80 runs (2 passes × 8 items × 5), all rc 0 and all read, with the right
  override counts.
- **Counts.** Every 1532 item counted 4,456,448 in every run, with 65,536 nonzero words, 0 failed
  lookups and 38 deliveries.
- **Clocks.** They stayed at cpu5 1,728,000 kHz, GPU 1,020 MHz and EMC 3,199 MHz.
- **The root processes from `n1`.** The guard logged their CPU ticks before and after each pass.
  The lines are empty for `f1b` and `f2`: the processes no longer existed.
- **The stopped first pass.** `f1` was stopped after two units, because those processes were
  removed during it and the guard could no longer be read. None of its values are read, and
  `f1b` replaced it under the same rules.
- **The nsys pass `s1`.** All 8 items valid, with the same counts and override lines, 68
  launches each, and runtime registers equal to ptxas's.

## Medians (ms per run, FAISS's region timer)

| item | pass 1 (`k11-f1b-20261209-165049`) | pass 2 (`k11-f2-20261209-174505`) | shift |
|---|---:|---:|---:|
| `empty` | 993.200 | 983.910 | 9.290 |
| `empty-aa` | 992.834 | 993.063 | 0.229 |
| `mo1532` | 1027.641 | 1018.608 | 9.033 |
| `o1532-faithful` | 986.295 | 985.944 | 0.351 |
| `o1532-r48` | 948.463 | 955.667 | 7.204 |
| `o1532-nowarn` | 993.942 | 986.504 | 7.438 |
| `o1532-nohost` | 1028.244 | 1027.777 | 0.467 |
| `o1532-bare` | 985.090 | 984.620 | 0.470 |

Resolution is 9.290 ms in both passes, set by `empty`'s pass shift. The empty A/A was 0.366 /
9.153 ms. That is coarser than K10's 2.20 ms because every item's runs fall on two levels
about 10 ms apart (see Noise). The dispatch part is 4.5 / 3.5 times the resolution.

## Differences (`analysis-k11.txt`)

| difference | pass 1 / pass 2 | per probe execution | share of the dispatch part | verdict |
|---|---|---|---|---|
| added (`mo1532 - empty`) | +34.44 / +34.70 ms | 7.73 / 7.79 ns | | beyond |
| dispatch (`mo1532 - faithful`) | +41.35 / +32.66 ms | 9.28 / 7.33 ns | 100% / 100% | beyond |
| `nohost - faithful` | +41.95 / +41.83 ms | 9.41 / 9.39 ns | 101% / 128% | beyond: **keeps** |
| `mo1532 - nohost` | -0.60 / -9.17 ms | | | within |
| `nowarn - faithful` | +7.65 / +0.56 ms | 1.72 / 0.13 ns | 18% / 2% | within |
| `mo1532 - nowarn` | +33.70 / +32.10 ms | | | beyond: **loses** |
| `bare - faithful` | -1.21 / -1.32 ms | -0.27 / -0.30 ns | -3% / -4% | within |
| `mo1532 - bare` | +42.55 / +33.99 ms | | | beyond: **loses** |
| `r48 - faithful` | -37.83 / -30.28 ms | -8.49 / -6.79 ns | -92% / -93% | beyond, negative |
| `mo1532 - r48` | +79.18 / +62.94 ms | | | beyond: **loses** |

Per probe execution = difference / 4,456,448. The analyzer also prints a "per launch" column
(difference / 68). Amendment A4 superseded that column; it is not used here.

Pass 1's dispatch part (+41.35 ms) is moved by the two levels: in pass 1 `mo1532`'s median sits
on the high level and `faithful`'s on the low one. `nohost`'s 128% in pass 2 is the same effect:
its median is on the high level and `faithful`'s on the low one. Inside one level the dispatch part is +33.3 to
+33.8 ms, as in K10 (Noise). The classes need only the signs and the resolution, and they hold in
both passes.

## nsys: the probed kernel's own launch time (pass `s1`, `nsys-k11.txt`)

`nsys profile -t cuda` (2026.3.1, as user) with the agent preloaded, one process per item,
untimed. T is the sum of the 68 launches of `l2SelectMinK`. The 68 launches share one shape (512
blocks of 128 threads) but not one length. A launch counts as long if its duration in `empty` is
at least half of `empty`'s longest launch: 34 are long (about 9.2 ms in `empty`) and 34 are
short (about 0.45 ms). Per-launch rows: `nsys-launches-k11.csv`.

| item | blocks per SM | T (ms) | long (ms) | short (ms) | T / `faithful` | long / `faithful` | short / `faithful` | predicted / `faithful` (waves, rounds) |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| `empty` | 10 | 332.371 | 315.190 | 17.181 | 0.996 | 0.999 | 0.944 | 1 |
| `empty-aa` | 10 | 333.183 | 315.595 | 17.588 | 0.998 | 1.000 | 0.966 | 1 |
| `mo1532` | 9 | 372.394 | 355.515 | 16.879 | 1.116 | **1.127** | 0.927 | 1.111, 1.143 |
| `o1532-faithful` | 10 | 333.750 | 315.543 | 18.207 | 1 | 1 | 1 | 1 |
| `o1532-r48` | 12 | 298.440 | 279.170 | 19.270 | 0.894 | **0.885** | 1.058 | 0.833, 0.857 |
| `o1532-nowarn` | 10 | 333.628 | 315.622 | 18.007 | 1.000 | 1.000 | 0.989 | 1 |
| `o1532-nohost` | 9 | 374.445 | 357.432 | 17.013 | 1.122 | **1.133** | 0.934 | 1.111, 1.143 |
| `o1532-bare` | 10 | 335.803 | 317.581 | 18.222 | 1.006 | 1.007 | 1.001 | 1 |

The A/A (`|empty - empty-aa|`) is 0.81 ms in T, and 0.41 ms in each class.

Readings, as committed in A4 before the trace was opened:
- **The 9-block items are consistent with residency.** Their long-launch ratios lie in the
  predicted range ±0.02: `mo1532` 1.127 and `nohost` 1.133.
- **`r48` is not within it.** Its long-launch ratio of 0.885 lies outside 0.833-0.857 ±0.02. It
  runs faster than `faithful`, but by less than 12 blocks per SM predict at a constant time per
  block.
- **Short launches move the other way:** `mo1532` 0.927, `nohost` 0.934 and `r48` 1.058.
  - The added time `mo1532 - faithful` is +1,175.6 µs per long launch (+12.67%) and -39.1 µs per
    short one (-7.29%).
  - By the committed rule that is "neither" fixed per launch nor scaling with launch length.
- **Against the timed passes.** `T_mo1532 - T_faithful` = +38.64 ms per run, which is 11.58% of
  `faithful`'s kernel time. The timed dispatch part is 41.35 / 32.66 ms, ratios 0.93 / 1.18,
  within the committed factor of 1.5. So the dispatch part's cost sits in the probed kernel's own
  time.

**Correction to K10 (and K9's estimate).** "About 0.5 ms per launch" was the difference / 68, and
"about 29% of a launch of about 1.7 ms" set it against an average launch. Neither describes a
real launch:
- The short launches do not carry the cost.
- In the long launches the cost is about 1.18 ms of 9.3 ms, +12.7%.

So K10's arithmetic, in which one round in seven (+14%) "would cover about half of the +29%", is
replaced: the 9-block prediction of +11.1% to +14.3% covers the long launches' increase.

## Nsight Compute could not be used (pass `n1`, invalid)

- **The probe never ran under ncu.** Under ncu's injection the agent's load hook is bypassed, so
  the probe was not installed: `mo1532` ran at 48 registers, and 1532 counted 0.
- **This was known.** 12-06's round recorded the same (`gpu/ovr-20261206/ncu/RULES-ncu.md`), and
  K10's proposal did not check that record.
- **The pass left root processes behind.** The third unit hung in ncu's wrapper and was stopped.
  - The user removed the three root processes it left behind.
  - The 23 MB reports are not kept.
- **What is kept.** The reading of the unprobed kernel, labelled so, is in
  `n1-unprobed-mo1532.raw.csv` (= `out/k11-n1-*/mo1532.raw.csv`):
  - block limits 10 (registers), 12 (warps) and 16 (shared memory);
  - theoretical occupancy 83.3% and achieved 76.1-78.6%;
  - 6.40 waves.

  It calibrates the occupancy calculator.
- **What replaced it.** Amendment A4 replaced ncu with nsys (runtime registers and launch times)
  and the calculator (block limits).

## What it means (inferred, not measured)

- **On fsel, P14 is a register-count effect at one boundary.** As built, the probe raises
  `l2SelectMinK` from FAISS's own 48 registers to 49. That lowers the blocks an SM holds from 10
  to 9, and the long launches take about one ninth more. What the 49th register comes from inside
  helper 1 does not matter here:
  - `nohost` (50 registers) pays it;
  - `nowarn` (47) and `bare` (48) do not, though both still contain the dispatch chain.
- **`r48` runs faster than the unprobed kernel. This is an observation, not a bpftime result.**
  - The timed medians: 948.5 / 955.7 ms against `empty`'s 993.2 / 983.9. Inside one level the gap
    is about 38 ms.
  - Kernel time: 298.4 against 332.4 ms.
  - The probed kernel capped at 48 compiled to 33 registers and holds 12 blocks per SM. FAISS's
    own build holds 10. This is a property of how FAISS's kernel is compiled; nothing about it
    is changed here.
- **For the plan.** Anything that keeps the patched kernel at the unpatched kernel's register
  count removes P14 on fsel:
  - K10 measured S1's shape (`inl`, 48 registers) within resolution of the empty probe.
  - A register cap on patched kernels (`.maxnreg` = the unpatched kernel's count, when ptxas fits
    it without spills) is a further candidate. It is not in the plan.

  Nothing is built from K11 without the user's decision.

## Noise

- **Two levels.** Every item's runs fall on two levels 8.9-10.1 ms apart, and the high runs
  come in streaks of several minutes:
  - 23 of 40 runs are high in `f1b`, and 17 of 40 in `f2`;
  - a run after a high run is high 32 times in 39, and a run after a low run is low 32 times in
    39.
- **No cause found.** No process (the driver's "busiest" lines show only udev and tailscaled at
  0.1%), no load change and no clock change lines up with the streaks.
- **This round, not K10.** K10 had 3-4 such runs in 60.
- **Inside one level**, after the runs and not by the rules, the differences against `faithful`
  are:

  | item | low level (n) | high level (n) |
  |---|---|---|
  | `mo1532` | +33.28 ms (4) | +33.84 ms (6) |
  | `o1532-nohost` | +34.33 ms (3) | +34.31 ms (7) |
  | `o1532-nowarn` | -0.31 ms (5) | +0.18 ms (5) |
  | `o1532-bare` | +0.19 ms (8) | +0.44 ms (2) |
  | `o1532-r48` | -38.88 ms (5) | -38.17 ms (5) |
  | `empty` | -0.22 ms (6) | -0.66 ms (4) |

  `faithful` itself has 6 low and 4 high runs. These agree with the classes and with K10's
  dispatch part (+33.59 / +34.58 ms).
- **A local-memory column reads 0.** CUPTI reports 0 local memory per thread for every item. The
  driver attribute and ptxas give the frames in the rungs table. The column is kept as reported
  in `nsys-launches-k11.csv`.

## Not concluded

- **Why `r48` gains less than 12 blocks predict** (long launches 279.2 ms against 262.8-270.4 ms
  predicted, 0.885 of `faithful` against 0.833-0.857). Its own 33-register body may be slower per
  block, or the five `vprintf` sites it keeps may cost a part; neither is measured. If 12 blocks
  act as predicted, that shortfall (about 9 ms) is the most the `vprintf` sites can carry here.
- **Why the short launches move the other way.**
- **Achieved occupancy of the patched kernels.** ncu cannot profile them, so residency is
  "consistent with", not measured.
- **Variation between nsys traces.** nsys ran one trace per item; its readings describe and are
  not tested.
- **The as-built body against residency.** These can be told apart only through `r48`, and the
  rule's condition for that holds. A rung at exactly 48 registers with the as-built body was not
  found (`.maxnreg 48` gave 33).
- **Other kernels and other maps.** Whether a register cap is safe elsewhere (spills) is not
  checked.

## Files

- `RULES-k11.md`: the rules, amendments A1-A4, and each step's outcome (static, `pre`, `n1`,
  `s1`, the stopped `f1`, timed).
- `analysis-k11.txt`: `scripts/analyze_k11.py` on `f1b` and `f2` with `occ-k11.txt`. The third
  argument was changed from ncu's file to the calculator's after the passes and before reading,
  as A4 required; only the residency check reads it.
- `static-k11.txt`, `body-k11.txt`, `forms-k11.txt`: static checks.
- `occ-k11.txt`: the occupancy calculator.
- `nsys-k11.txt`: pass `s1`'s committed reading, written before `f1`.
- `nsys-k11-timed.txt`: the same, with the timed dispatch parts.
- `nsys-launches-k11.csv`: the 68 launches per item from each trace. The traces themselves (1.4 GB
  as SQLite, 37 MB as nsys-rep) stay in the working copy.
- `n1-unprobed-mo1532.raw.csv`: ncu's reading of the unprobed kernel.
- `scripts/`: the scripts.
  - `make_k11.py`: the rungs. `faithful` is K10's `make_1532_ovr.py`.
  - `compile_k11.sh`, `static_k11.py`, `body_k11.py`, `forms_k11.py`, `occ_k11.py`: static checks.
  - `run_k11.sh`, `passes_k11.sh`: the timed driver, with the guard.
  - `ncu_k11.sh`, `ncu_target.sh`, `ncu_read_k11.py`: the failed `n1`.
  - `nsys_target.sh`, `nsys_k11.sh`, `nsys_read_k11.py`, `nsys_extract_k11.py`: `s1`.
  - `analyze_k11.py`: the analyzer.
- `out/`: driver logs per pass (`pre`, `n1` without its reports, `s1` without its traces, the
  stopped `f1` (unread), `f1b`, `f2`) and the top-level logs.
- `runs/`: client, server and meta logs per run (`t1` is the nsys tool check of A4).
- `ovrv/`: the four new rungs as the agent read them (gzip; the file name is the module's sha).
  `faithful` is in K10's `ovrv/`.
- `ptxas/`: ptxas reports of the four new rungs.
- Working copies: `bpftime-gpu-work/proto/optck3`.
