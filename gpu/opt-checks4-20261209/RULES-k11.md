# Rules: check K11, what in the dispatch part costs P14 on fsel (2026-12-09)

Written before any run of this round. The user asked for K11 on 12-09 ("做 K11") after K10
(`gpu/opt-checks3-20261208`) found that the dispatch part carries 每线程数组(1532)'s cost on
FAISS k-selection (fsel, P14). The dispatch part is `mo1532 - o1532-faithful`: +33.59 / +34.58 ms
per run, 100% / 98% of the added cost, about 0.5 ms per launch. K10 left three candidates inside
it; K11 separates them with one more PTX rung, three static-only variants and Nsight Compute.
Nothing in bpftime changes for it. Plan: `gpu/opt-plan-20261207/PLAN.md` (P14).

## The candidates (from K10, not measured)

- **(a) The 49th register.** As built, the kernel uses 49 registers; `faithful` uses 48. With
  128-thread blocks and 1 KiB of shared memory per block, registers limit an SM to 9 resident
  blocks at 49 (allocated as 56 per thread) and 10 at 48. A launch of 512 blocks on 8 SMs then
  needs 8 rounds instead of 7 [inferred].
- **(b) The kernel body compiled differently.** As built, the kernel's own code (entry to `EXIT`)
  has 9 more register moves and about 230 of 1,616 instructions in another order (no spills).
- **(c) The code of helper 1's other paths.** These are the five `vprintf` warning sites (CALL.ABS),
  the host-call default branch (comm lock, spin loops, a warp loop with `bar.warp.sync`) and the
  other map types' branches. They are compiled into the kernel but not taken on fsel.

## Setup

- **Board, clocks, lock, driver:** as K10 (`RULES-k10.md`). cpu5 at 1,728,000 kHz, GPU at
  1,020 MHz, EMC as at the pass start; checked before every unit. GPU lock with `flock -o`; every
  run under `timeout`. No CPU-heavy work during timed passes.
- **bpftime:** the measurement build `bpftime-proto-70f7/build-cuda` at c4982a786, unchanged since
  K10. Checked 12-09 before this file: agent md5 011ee02ab8b88f23613a838703102026, server md5
  52e2a7d6825095b3bd949b02d27075fe, the same as K10's.
- **Dumps and `faithful`:** because the build is unchanged, K10's dumps are reused
  (`k10-dump-20261208-221915`; `dumpv/mo1532_fsel/c4401965….ptx`, md5
  e324591c2a980f0d683ba3e7b6b5da1d). K10's `faithful` rung is also reused unchanged
  (`ovrv/mo1532_fsel/faithful/`, md5 a36aeeba930f5fd053be621d55d9d822). Every timed item is run
  again in K11's own passes; no value from K10 is subtracted from a K11 value.
- **Cell:** fsel as K10. Command `mb_faiss flat 200000 1024 16 16`, `MB_TEMP_MB=1024`, lazy
  loading, probe at the exit of `faiss::gpu::l2SelectMinK<int, float, 32, 2, 128>`
  (`_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128EEEv…`). 68 launches of 512 blocks x 128 threads;
  4,456,448 probe executions per run.
- **Scripts:** `make_k11.py` builds the rungs; `compile_k11.sh` runs ptxas sm_87 -O3 -v (as
  `compile_k10.sh`). `forms_k11.py` compares SASS over the kernel and the functions it reaches.
  `body_k11.py` compares the kernel's own code, entry to `EXIT`, and reproduces K10's
  `body-k10.txt` numbers first. `run_k11.sh` and `passes_k11.sh` (copies of the K10 drivers) run
  the timed passes; `ncu_k11.sh` and `ncu_target.sh` run the profiler; `analyze_k11.py` reads the
  results.

## The rungs

All are made from the as-built dump of `mo1532`. Every rung must keep the S2 gate: exactly one
`ld.const.u32 %bpftime_on` load.

| rung | change against as built | role |
|---|---|---|
| `o1532-r48` | `.maxnreg 48` inserted between the parameter list and `{` of the one entry `_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128E…` (not the `Ilf` instantiation); nothing else | timed |
| `nowarn` | helper 1's five `vprintf` call blocks (`{ // callseq k, 0` … `} // callseq k`) removed; the paths after them return 0 as built | static only, unless promoted |
| `nohost` | helper 1's default branch (`$L__BB2_20` up to `$L__BB2_51`: the host-call path) replaced by `mov.u64 %rd273, 0; bra.uni $L__BB2_60`; asserted that no label inside the cut is referenced from outside it | static only, unless promoted |
| `bare` | both of the above | static only, unless promoted |

`make_k11.py` asserts that each change happens exactly as many times as written: one entry
directive, five call blocks, one cut. If an assertion fails, nothing is written.

**Promotion (decided now, applied after the static checks and before `pre`).** `nowarn` and
`nohost` are each timed if the kernel compiles to 48 registers with 0 spill stores and loads.
`bare` is timed only if neither `nowarn` nor `nohost` qualifies and `bare` does. A promoted
rung is named `o1532-<rung>`. Otherwise these variants are static only; K11 then tests
candidate (c) only through their register counts and the `r48` timing, and says so.

## Static checks (before any run; the outcome is appended below before `pre`)

1. **`r48`.**
   - Required: the kernel at 48 registers; 0 spill stores and loads; a stack frame of at most
     632 B; every other entry's ptxas line (registers, frame, spills) identical to as built.
   - If the kernel spills or is above 48 registers, `r48` is not timed: spills would add a cost
     of their own and blur the reading. K11 then reports ncu and the static results only, and
     this is written here before `pre`.
2. **Body form of `r48`.**
   - `body_k11.py` compares `r48`'s own kernel code with `mo1532`'s and with `faithful`'s, as
     `body-k10.txt` did. The measure is the number of differing lines in the opcode sequence.
   - `r48` is "like `faithful`" if that count against `faithful` is at most 10. (K10: `faithful`
     against `empty` was 3.)
   - It is "like as built" if the count against `mo1532` is at most 10, and "neither" otherwise.
3. **Static-only variants:** registers, frame, spills and SASS size recorded for `nowarn`,
   `nohost` and `bare`, and the promotion rule applied.
4. Every rung keeps one S2 gate load.

## Nsight Compute (pass `n1`: after `pre`, before `f1`; never timed)

**Items.** `empty`, `mo1532`, `o1532-faithful`, `o1532-r48` and any promoted rung. One process
each.

**How it runs.** Only the victim runs as root, through `sudo -n /usr/local/cuda/bin/ncu`. The
server stays as user jetson, under `run_rec1.sh` as in the timed runs.
- **Options:** `--clock-control none` keeps our fixed clocks. `--target-processes all`.
  `--kernel-name-base mangled --kernel-name regex:^_ZN5faiss3gpu12l2SelectMinKIifLi32ELi2ELi128E`
  selects this exact instantiation. `--launch-skip 10 --launch-count 3` profiles 3 launches after
  10 warm-up launches. `--set full` collects every section.
- **Environment.** sudo resets the environment (`env_reset`), so ncu launches
  `bash ncu_target.sh`. That wrapper sets, inside the profiled process:
  - the shm name, `BPFTIME_LOG_OUTPUT`, `BPFTIME_SM_ARCH=sm_87` and `SPDLOG_LEVEL`;
  - the victim variables of the timed runs, with the override directory;
  - `HOME` and `CUDA_CACHE_PATH`, both pointed into the scratchpad.

  It then appends the agent to ncu's `LD_PRELOAD` (it does not replace it) and `exec`s the
  victim.
- **Report.** The report (`-o`) is written into the scratchpad and exported as user jetson with
  `ncu -i … --page details --csv` and `--page raw --csv` into the round's output.

**A valid ncu run:**
- the client's and the server's rc are 0;
- the "PTX override" lines are as wanted (as-built items 0, rungs 1);
- the report holds 3 results of the exact mangled kernel;
- the runtime registers per thread and the "Block Limit Registers" agree with ptxas for that
  item (48 registers → 10 blocks, 49 → 9).

If every item shows `empty`'s numbers, the agent was not loaded and the pass is invalid.
Kernel replay may run the probe more than once, so the 1532 count is reported but not required.

**Root-owned files.** Before `n1`, the root-owned files under `/dev/shm`, `/tmp`, `/var/tmp`,
`~/.nv`, `~/.cache`, the run directories and the scratchpad are listed; after `n1`'s first unit
they are listed again. If a new root-owned file sits where the timed runs read or write
(`/dev/shm`, `~/.nv`, the run or override directories), the round stops and the user is told.
Tool check before this file (12-09): `sudo -n ncu` on rodinia `lud -s 256` profiled one launch,
left no new root-owned file in those places and left the clocks unchanged. Without sudo, ncu has
no permission for the performance counters.

**What is read, per item (median of the 3 launches):**
- the registers per thread and the block limits (registers, shared memory, warps, SM);
- the theoretical and the achieved occupancy;
- the waves per SM;
- the duration (`gpu__time_duration.sum`) and the elapsed cycles;
- the instructions executed (`smsp__inst_executed.sum`);
- the SM throughput.

These are values under the profiler: caches are flushed between replay passes and each launch
runs alone. They explain; they are not the timing.

## Items and passes (timed)

**Items:** `empty`, `empty-aa`, `mo1532`, `o1532-faithful`, `o1532-r48` and any promoted rung, all
in the same passes. `o1532-r48` is left out if static check 1 fails.

**Passes:**
- `pre` (one process per item, untimed): every item must be valid.
- `f1` and `f2`: 5 processes per item per pass, in an order shuffled by the pass label.
- A pass that is invalid as a whole is run again under a new label, and the reason is written
  here first. Invalid as a whole means: the clocks changed, the board crashed, or an item has
  fewer than 4 valid runs.

## Validity (per timed run, as K10)

- rc 0 for client and server; `MB-METRIC` present.
- As-built items have no "PTX override" line; `o1532-*` items exactly one.
- Every 1532 item:
  - 1532's sum is 4,456,448, with 65,536 nonzero words and 0 failed lookups;
  - the map's exit summary is present with at least 2 deliveries.
- A run that fails these is not read.

## Reading

- Medians per item per pass (ms); ns per execution = difference / 4,456,448; per launch =
  difference / 68.
- **Resolution** per pass, as K10: the largest of the empty A/A, empty's pass shift and the pass
  shifts of the two items compared. **Beyond resolution** = the difference exceeds it in both
  passes, with the same sign.
- **dispatch** = `mo1532 - o1532-faithful`. It is measured again in K11, and its parts are
  shares of it, per pass:
  - **register part** `mo1532 - o1532-r48`: what dropping to 48 registers saves while the
    dispatch code and every path of helper 1 stay;
  - **code part** `o1532-r48 - o1532-faithful`: what the dispatch code and helper 1's other paths
    cost at 48 registers.
- Each promoted rung X splits the dispatch part the same way: `mo1532 - o1532-X` and
  `o1532-X - o1532-faithful`.
- **Carrier** (K10's rule): beyond resolution, with a share of at least 1/3 in both passes.

## Outcome (written now; the analysis applies it as written)

- **Register part is a carrier, code part within resolution:** the 49th register carries P14.
  - **The mechanism, from ncu:**
    - If `mo1532`'s register block limit is 9 and `r48`'s and `faithful`'s are 10:
      - if `r48`'s body is not "like `faithful`", it is written "through residency (9 instead
        of 10 blocks per SM)". The body compiled differently (b) is then not the cost, because
        `r48` keeps a body of its own and still costs as `faithful`.
      - if `r48`'s body is "like `faithful`", it is written "the 49th register; residency and
        the body's compilation not separated".
    - If ncu shows no change of the block limit: "the register count, not through residency".
  - Candidate (c) acts only through the register. The static-only variants tell which code
    brings it.
- **Code part is a carrier, register part within resolution:** the 49th register is ruled out;
  the dispatch code at 48 registers carries P14. Its pieces are separated only by promoted
  rungs; without them they are written "not separated".
- **Otherwise:** every part is reported with its resolution, and the carriers are named.
- **`r48` not timed** (static check 1 failed): there is no timed outcome. The ncu readings and
  the static results are reported only.
- **Promoted rung X:** if `mo1532 - o1532-X` is a carrier, then X's removed code carries P14,
  "through the register" when X compiles to 48 registers.
- **Cross-check:** ncu's per-launch duration difference `mo1532 - faithful` is reported next to
  the timed per-launch dispatch part (about 0.5 ms in K10). Nothing is concluded from their
  agreement alone.
- Nothing is built from K11 without the user's decision.

## Not concluded here

- Other kernels.
- Whether S1 (not built) keeps fsel's kernel at 48 registers; S1 is measured when it is built.
- Per-block timings inside a launch.

## Order

1. Rungs; static checks 1-4; promotion; outcome appended here.
2. `pre`; outcome appended here.
3. ncu pass `n1` with the root-owned files check; outcome appended here.
4. `f1`, `f2` (about 35-50 min each).
5. Analysis (`analyze_k11.py`); write-up in results `gpu/opt-checks4-20261209`.

## Static outcome and amendment (written 12-09 16:10, before `pre`; no timing of K11 seen)

Files: `static-k11.txt` (ptxas per entry), `body-k11.txt` (the kernel's own code, entry to the
first `EXIT`), `forms-k11.txt` (SASS differences and opcode counts).

| item | kernel registers | blocks/SM by registers [arithmetic, ncu measures it] | frame | spills | kernel SASS | own body: like | dispatch chain | `vprintf` sites | host-call path |
|---|---:|---:|---:|---:|---:|---|---|---|---|
| `empty` | 48 | 10 | 0 | 0 | 3,256 | (1,604 instr.) | - | - | - |
| `mo1532` | 49 | 9 | 632 B | 0 | 3,912 | as built (1,616) | yes | 5 | yes |
| `o1532-faithful` | 48 | 10 | 592 B | 0 | 3,344 | `faithful` (1,607) | no | 0 | no |
| `r48` | **33** | 12 (warps limit 12 too) | 632 B | 0 | 3,944 | neither (1,642; 288 opcode lines from as built, 401 from `faithful`) | yes | 5 | yes |
| `nowarn` | 47 | 10 | 632 B | 0 | 3,816 | neither (1,612; 200 / 133) | yes | 0 | yes |
| `nohost` | 50 | 9 | 632 B | 0 | 3,776 | as built (1,612; 6 opcode lines from as built) | yes | 5 | no |
| `bare` | 48 | 10 | 632 B | 0 | 3,680 | `faithful` (1,607; 0 opcode lines from `faithful`) | yes | 0 | no |

1. **`r48`.**
   - The cap of 48 compiled to **33 registers**: 0 spills, a 632 B frame, every other entry
     unchanged, one gate load. Check 1's failure conditions (spills, more than 48 registers) are
     not met, so it is timed.
   - It is not at `faithful`'s register count, as the rule assumed; at 33 an SM can hold 12
     blocks [arithmetic].
   - The name stays `r48` and means "capped at 48, compiled to 33". No other directive is tried
     for a rung at exactly 48.
2. **Body forms.**
   - `body_k11.py` counts differing lines as GNU `diff` does, as `body-k10.txt` did. It
     reproduces K10's "lines differing" and "renamed" counts exactly (2,291 / 255 for as built
     against `faithful`).
   - Its opcode-sequence counts are 2 lower than K10's (227 against 229) because the opcode is
     extracted slightly differently.
   - `r48` is "neither" (static check 2): it is not "like `faithful`".
3. **Static variants:** `nowarn` 47, `nohost` 50, `bare` 48 registers, none spilling.
   `forms-k11.txt` confirms what each removes:
   - `nowarn` and `bare` have no `CALL.ABS` (`vprintf`);
   - `nohost` and `bare` lose the host-call path (one `VOTE.ANY`, two `ATOM`, two `ATOMG`, four
     `MEMBAR`, the byte-copy loop, one `CALL.REL`);
   - `nowarn` keeps the host-call path, and `nohost` keeps the 5 `CALL.ABS`.
4. Every rung keeps one gate load.

### Amendment A1: all four variants are timed (replaces the promotion rule)

The promotion rule assumed that the register count would follow the removed code. It does not:
47, 50, 48 and 33. Timing every variant leaves no choice made after seeing the static results.
Timed items: `empty`, `empty-aa`, `mo1532`, `o1532-faithful`, `o1532-r48`, `o1532-nowarn`,
`o1532-nohost`, `o1532-bare` (8 items, 40 runs per pass, about 56 min). The same items, without
`empty-aa`, are the ncu items.

### Amendment A2: ncu validity (replaces "agree with ptxas … 48 → 10, 49 → 9")

**Validity.** A valid ncu run needs all of:
- client and server rc 0;
- the "PTX override" lines as wanted;
- 3 results of the exact mangled kernel;
- the runtime registers per thread equal to ptxas's for that item (48, 49, 48, 33, 47, 50, 48
  in the table's order).

**Block limits are readings, not validity.** The block limit from registers and the
theoretical occupancy are read from ncu. Each item's block class is ncu's measured "Block Limit
Registers" (and the other limits). The arithmetic above is not used where ncu measures a
different value.

### Amendment A3: reading and outcome (replaces "register part / code part" and its branches, which assumed `r48` at `faithful`'s register count)

**Measures.** For each rung X in (`r48`, `nowarn`, `nohost`, `bare`), per pass:
- dispatch D = `mo1532 - faithful`;
- d_X = `X - faithful`;
- the share s_X = d_X / D.

**Classes:**
- X **keeps the cost:** d_X is beyond resolution, and s_X ≥ 2/3 in both passes.
- X **loses the cost:** `mo1532 - X` is beyond resolution, and s_X ≤ 1/3 in both passes. A
  negative s_X counts as ≤ 1/3.
- Otherwise X is **partly**.

**Reported as well, each with its resolution:**
- `nohost - mo1532`: nearly the same body; only the host-call path and one register differ.
- `bare - faithful`: the same body and the same 48 registers; only the remaining dispatch code
  differs.
- `r48 - faithful` and `mo1532 - r48`.

**Patterns.** Each candidate predicts a pattern for (`nohost`, `nowarn`, `bare`, `r48`). The
block classes are read from ncu; the arithmetic expects 9, 10, 10 and 12.

| candidate | `nohost` | `nowarn` | `bare` | `r48` |
|---|---|---|---|---|
| (a) residency, or (b) the as-built body itself: the cost follows the block limit, and `nohost`'s body is nearly as built | keeps | loses | loses | loses |
| (c1) the `vprintf` sites present | keeps | loses | loses | keeps |
| (c2) the host-call path present | loses | keeps | loses | keeps |
| (c3) the dispatch chain and the other device branches present | keeps | keeps | keeps | keeps |

- A pattern is named only when all four rungs match it. Any other result is reported as
  measured, with no candidate named.
- **Under (a)/(b):**
  - If `nowarn` and `r48` both lose the cost, "a body compiled differently costs in itself" is
    ruled out, since both have bodies of their own. The as-built body specifically is not ruled
    out.
  - Residency is supported over the as-built body only if all of these hold:
    - `r48 - faithful` is beyond resolution and negative;
    - ncu's block limit for `r48` is above `faithful`'s;
    - ncu's block limit for `mo1532` is below `faithful`'s.

    Residency predicts that `r48` runs faster than `faithful`. With `r48` within resolution
    of `faithful`, residency and the as-built body are written "not separated", because a
    33-register body may be slower in itself.
  - If ncu shows `mo1532` and `faithful` at the same block limit, residency is ruled out, and
    the pattern is written "(b), the as-built body".
- **Under (c1):** this is written "the `vprintf` sites, or residency with `r48`'s own body
  slower; not separated by timing". ncu's readings for `r48` are given beside it.
- **The ceiling, written now.** Across these rungs, the `vprintf` sites, the 49/50-register
  class and the as-built body move together, except in `r48`. Timing can rule code-presence
  causes in or out. It cannot fully separate residency from the as-built body; only `r48`
  against `faithful` discriminates, as above.
- The cross-check of ncu's per-launch duration against the timed per-launch values stays as
  written. Nothing is built from K11 without the user's decision.

`pre` comes next, with the 8 items above.

## Pre-check outcome (written 12-09 16:21, before `n1`)

`k11-pre-20261209-160840`: 8 units, all rc 0, override counts right (VALID). Every 1532 item
(`mo1532`, `o1532-faithful`, `-r48`, `-nowarn`, `-nohost`, `-bare`) summed 4,456,448 with 65,536
nonzero words, 0 failed lookups and 38 deliveries. The analyzer prints each unit's value with its
validity; no value of `pre` is read. Next: `n1`.

## `n1` outcome and amendment A4: nsys and the occupancy calculator replace ncu (written 12-09 16:40, before `s1`; no timed pass run yet)

**`n1` (`k11-n1-20261209-161948`) is invalid as a whole.**
- Under ncu's injection the agent's load hook is bypassed. The agent logged "the probe on … never
  ran: no module with that kernel was loaded". `mo1532` ran with 48 registers per thread, and
  1532 summed 0. `o1532-faithful` behaved the same and had no override line.
- 12-06's round had found exactly this (`gpu/ovr-20261206/ncu/RULES-ncu.md`; README: "under its
  injection library the agent's load hook is bypassed"). K10's proposal of ncu did not check that
  record.
- The third unit (`o1532-r48`) hung before the victim started: ncu's injected wrapper bash had a
  defunct child. The driver loop was stopped, and the unit was stopped with SIGINT, then
  SIGTERM, to its sudo.
- **Left behind:**
  - Three root processes: ncu 2311724, TreeLauncherSubreaper 2311730 and the wrapper bash
    2311734. They are sleeping, and user jetson cannot signal them. The user is told; only
    they can remove them.
  - One root file, `/tmp/nsight-compute-53f5-f17e.config`, which no measurement uses.
  - Nothing in `/dev/shm`, `~/.nv`, the run or override directories.
- **Kept as a reading of the unprobed kernel, labelled so** (`n1-unprobed-mo1532.raw.csv`):
  - block limits 10 (registers), 12 (warps) and 16 (shared memory);
  - theoretical occupancy 83.3%, achieved 76.1-78.6%;
  - 6.40 waves;
  - 3 launches of 9.15, 0.45 and 9.14 ms (115 M, 8.9 M and 115 M warp instructions).

  The 23 MB reports are not kept.

**Guard for the root processes (each timed pass).** Before and after each timed pass, the
driver logs utime + stime from `/proc/<pid>/stat` for 2311724, 2311730 and 2311734, while they
exist. A pass during which any of them advanced is invalid and is run again under a new label.
At 16:35 the ticks were 160, 0 and 1.

**Replacement 1: the occupancy calculator** (`occ_k11.py` → `occ-k11.txt`). It runs the
driver's `cuOccupancyMaxActiveBlocksPerMultiprocessor` on the offline cubins, for 128-thread
blocks with no dynamic shared memory.
- Calibrated first: `empty` gives 10 blocks per SM, as n1's ncu report of the unprobed kernel
  did. Done 16:38; it holds.
- The results are the block classes from here on:

  | item | blocks per SM |
  |---|---:|
  | `mo1532` | 9 |
  | `faithful` | 10 |
  | `r48` | 12 |
  | `nowarn` | 10 |
  | `nohost` | 9 |
  | `bare` | 10 |

- These replace "ncu's block limit" everywhere in A2 and A3, valid only with replacement 2's
  runtime registers. Achieved occupancy of patched kernels is not measured: residency can be
  "consistent with", never "measured".

**Replacement 2: the nsys pass `s1`**, after this amendment and before `f1`.
- **How it runs.** `nsys profile -t cuda` (2026.3.1, as user jetson, no root) on one process per
  item: `empty`, `empty-aa`, `mo1532`, `o1532-faithful`, `-r48`, `-nowarn`, `-nohost`, `-bare`,
  in an order shuffled by the label. It is untimed: FAISS's region time under nsys is not read.
- **Tool check `t1`** (16:24, `mo1532`): the agent patched the PTX under nsys; 1532 summed
  4,456,448; 68 launches of the exact kernel at 49 registers per thread. Launch durations ranged
  0.46-10.6 ms (median 5.46).
- **Wrapper.** `nsys_target.sh` is a fork-free copy of `ncu_target.sh`.
- **Validity, as the timed runs plus the trace:**
  - rc 0 for client and server; the override lines as wanted;
  - every 1532 item sums 4,456,448, with 65,536 nonzero words and 0 failed lookups;
  - exactly 68 launches of the exact mangled kernel;
  - `registersPerThread` equal to ptxas's on all 68 (48, 48, 49, 48, 33, 47, 50, 48 in the
    order above).
- **Reading, committed before any trace of `s1` is opened:**
  - **Launch time.** T = the sum of the 68 durations (ms); also each item's ratio T / T_faithful.
  - **Launch classes.** Launches are paired by index, in start order. A launch is long if its
    duration in `empty` is at least half of `empty`'s longest launch; the others are short. For
    each item: the sum per class, and its ratio to `faithful`'s sum in that class.
  - **Resolution.** `|T_empty - T_empty-aa|`, overall and per class. There is one process per
    item, so the nsys values describe and are not tested. A difference is called "beyond the
    A/A" only if it exceeds this.
  - **Block-limit predictions**, with the time per block unchanged, as ratios to `faithful`:
    - 9 blocks per SM: 8/7 = 1.143 (whole rounds) or 1.111 (waves);
    - 12 blocks per SM: 6/7 = 0.857 or 0.833;
    - 10 blocks per SM: 1.

    They are reported beside the measured ratios of each class; "consistent with residency"
    means a measured ratio lies between the waves and the rounds prediction ±0.02.
  - **Fixed or scaling.** The added time is `mo1532 - faithful`, paired per launch, as an
    absolute time and as a fraction of `faithful`'s launch, per class. It is:
    - "scales with launch length" if the fractions of the two classes are within a factor of 1.5
      of each other;
    - "fixed per launch" if the absolute added times per launch are within a factor of 1.5 of
      each other and the fractions are not;
    - "neither" otherwise.
  - **Against the timed passes.** `T_mo1532 - T_faithful` (ms per run) is put beside the timed
    dispatch part. Within a factor of 1.5 means the dispatch part's cost sits in the probed
    kernel's own time.
- **Supersedes K10's per-launch figures.** K10's "difference / 68" and "about 0.5 ms of a launch
  of about 1.7 ms (29%)" are averages over unlike launches, built on a launch length nobody
  measured. The write-up uses the nsys sums instead.

Order from here: `s1`, then `f1` and `f2` with the guard, then the analysis.

## `s1` outcome (written 12-09 16:50, before `f1`)

`k11-s1-20261209-163216`: all 8 units are VALID. In each:
- rc is 0 and the override lines are right;
- every 1532 item sums 4,456,448 with 65,536 words and 0 failed lookups;
- there are 68 launches of the exact kernel, with `registersPerThread` equal to ptxas's on all 68.
  In particular, `r48` runs at 33 registers.

The committed readings are in `nsys-k11.txt`. One bug in `nsys_read_k11.py` was fixed before
`f1`: the waves prediction for 12 blocks per SM had been inverted (1.200 instead of 0.833). This
fixes the code that applies the committed rule; it does not change the rule. The root
processes from `n1` are still present, so the guard applies to `f1` and `f2`.

## `f1` stopped; replaced by `f1b` (written 12-09 16:51, before `f1b`)

- `f1` (`k11-f1-20261209-164656`) started at 16:46:56. The guard logged the root processes'
  ticks before it: 2311724:291, 2311730:0, 2311734:1. ncu's had grown from 160 at 16:35 during
  the untimed `s1`.
- The user removed the three processes during `f1`, by 16:49. Their ticks after the start of
  `f1` cannot be read any more, so `f1` cannot be shown to satisfy the guard.
- It was stopped after two units (`empty#1`, `empty-aa#5`), and none of its values are read.
  The timed passes are `f1b` and `f2`, with the same items and rules.
- No root process or root-owned file from `n1` remains. `/tmp/nsight-compute-*.config` is gone
  too.

## Timed outcome (written 12-09 18:43, after `f1b` and `f2`)

**Validity.** `k11-f1b-20261209-165049` and `k11-f2-20261209-174505`: 40 units each, all rc 0,
override counts right (VALID). Every 1532 item summed 4,456,448 with 65,536 nonzero words, 0
failed lookups and 38 deliveries in every run. The guard lines before and after both passes are
empty: none of the three root processes existed, so none advanced. Clocks stayed at cpu5
1,728,000 kHz, GPU 1,020 MHz and EMC 3,199 MHz.

**Analyzer change before reading.** `analyze_k11.py` took ncu's block limits as its third argument.
After the passes and before reading them, that argument was changed to `occ-k11.txt`, as A4
had required. Only the residency check reads it. The classes, the pattern and every difference
are computed without it.

**Outcome as applied (`analysis-k11.txt`):**
- The dispatch part `mo1532 - faithful` is +41.35 / +32.66 ms, beyond the resolution of 9.29 ms
  in both passes.
- The classes are: `nohost` keeps, `nowarn` loses, `bare` loses, `r48` loses. That is pattern
  (a)/(b): the cost follows the block limit.
- "A body compiled differently costs in itself" is ruled out, since `nowarn` and `r48` both
  lose the cost.
- `r48 - faithful` is -37.83 / -30.28 ms, beyond resolution and negative. The calculator's
  block limits are `r48` 12 > `faithful` 10 > `mo1532` 9.
- So residency is supported over the as-built body. In A4's words this is "consistent with
  residency"; achieved occupancy is not measured.

**Noise, seen when reading (no rule depends on it).**
- Every item's runs fall on two levels about 9-10 ms apart, and the high runs come in streaks
  of several minutes: 23 of 40 runs in `f1b`, 17 of 40 in `f2`.
- No process, load or clock change in the driver log lines up with them.
- That sets the resolution (empty's pass shift, 9.29 ms) and moves the per-pass medians. The
  differences inside one level are given in the README, labelled "after the runs, not by the
  rules".
