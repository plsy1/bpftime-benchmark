# Check K10: the parts of 1532's kernel cost on fsel (2026-12-08)

User 12-08 ("做 K10"). Rules: `RULES-k10.md`, written before every run of this round, dumps
included. The static and pre-check outcomes were appended there before the timed passes.

K9 (`gpu/opt-checks2-20261208`) found that 每线程数组(1532)'s cost on FAISS k-selection (fsel,
P14) is in the probe's code as compiled into the kernel. K10 splits that cost into parts with
three PTX overrides on the S2 build (bpftime c4982a786). Nothing in bpftime changed for K10.

## Outcome

- **One part carries the cost: the dispatch part**, that is everything `o1532-faithful` removes
  from helper 1. That is the map-type switch, the null-base check, the out-of-range warning path
  (five `vprintf` call sites, a 40 B frame), and with them the 49th register.
  - `mo1532 - o1532-faithful` is +33.59 / +34.58 ms per run in the two passes.
  - That is 100% / 98% of the added cost, beyond resolution (2.20 ms) in both passes.
  - The switch's executed instructions are not the cost by themselves (below); the name is the
    part's, not a claim that the switch is slow.
- **The other parts are within resolution:**
  - the frame part: +0.33 / +0.63 ms;
  - the lookup part: +2.15 / -0.36 ms;
  - the host part: -2.49 / +0.28 ms (K9's result again).
- **An inline lookup costs nothing measurable here.** `o1532-inl` (a constant key, no stack
  frame, no call: S1's shape) is within resolution of the empty probe (-0.34 / -0.08 ms).
  S1 itself is not built.
- **The register candidate stays open** (the rule's case "dispatch part is a carrier"). The
  dispatch part contains the 49th register (as built 49, `faithful` 48), the kernel's own code
  compiled differently, the dispatch code and the warning path. K10 does not separate them.

## Rungs (static checks, before the runs)

Dumps from the S2 build (`k10-dump-20261208-221915`). SASS differences in full: `forms-k10.txt`.
ptxas reports: `ptxas/`. Registers, frame and shared memory are per kernel; shared memory is
1 KiB per block in every item (cuobjdump).

| item | what is left of the probe after the gate | registers | stack frame | SASS instructions | calls beyond `empty`'s |
|---|---|---:|---:|---:|---|
| `empty` | (no probe body) | 48 | 0 | 3,256 | |
| `mo1532` (as built) | the key's store in the 592 B eBPF stack, the call of helper 1 (map-type dispatch, null-base check, 1532 branch, out-of-range warning through `vprintf` with a 40 B frame), the value's load, add and store | 49 | 632 B | 3,912 | helper 1 once; 5 `vprintf` sites (CALL.ABS); 1 more call of a kernel-internal routine |
| `o1532-faithful` | the same, with helper 1's body reduced to the 1532 branch (no dispatch, no null-base check, no warning path) | 48 | 592 B | 3,344 | helper 1 once |
| `o1532-inl` | the slot computed inline: key 0 as a constant, the same thread index as `faithful`, both bounds checks, the value's load, add and store; no frame, no call | 48 | 0 | 3,304 | none |
| `o1532-nolk` | nothing (as K9); the map stays in the object and is delivered | 48 | 0 | 3,256, SASS identical to `empty` | none |

Every rung keeps S2's gate: a `.const` load, read from bank 3 in the SASS.

**Correction to K9.** K9 wrote that ptxas "inlines the lookup into the kernel". The SASS shows
otherwise, for the as-built form and for `faithful` alike:
- in every item, `empty` included, the probe function is a subroutine of the kernel's code;
- helper 1 is a further subroutine, called once from the probe function.

So "inlined" in K9 should read "compiled into the same kernel".

## Validity

- 60 timed runs (2 passes x 6 items x 5), all rc 0 and all read.
- Override counts were right.
- In every run, `mo1532`, `o1532-faithful` and `o1532-inl` counted 4,456,448 with 65,536 nonzero
  words and 0 failed lookups. `o1532-nolk` counted 0.
- Deliveries were 38 per run (one `o1532-inl` run: 37).
- The clocks stayed fixed: cpu5 1,728,000 kHz, GPU 1,020 MHz, EMC 3,199 MHz.

## Medians (ms per run, FAISS's region timer)

| item | pass 1 (`k10-f1-20261208-223520`) | pass 2 (`k10-f2-20261208-231605`) | shift |
|---|---:|---:|---:|
| `empty` | 986.147 | 983.944 | 2.203 |
| `empty-aa` | 985.485 | 985.109 | 0.376 |
| `mo1532` | 1019.728 | 1019.072 | 0.656 |
| `o1532-faithful` | 986.135 | 984.496 | 1.639 |
| `o1532-inl` | 985.810 | 983.862 | 1.948 |
| `o1532-nolk` | 983.656 | 984.224 | 0.568 |

Resolution is 2.203 ms in both passes. It is set by empty's pass shift (the empty A/A was
0.662 / 1.165 ms). That is coarser than K9's 0.29-0.75 ms; the carrier is 15 times it.

## Parts

| part | pass 1 / pass 2 | per probe execution | per launch | share of added | verdict |
|---|---|---|---|---|---|
| added (`mo1532 - empty`) | +33.58 / +35.13 ms | 7.54 / 7.88 ns | 494 / 517 µs | | beyond |
| dispatch (`mo1532 - o1532-faithful`) | +33.59 / +34.58 ms | 7.54 / 7.76 ns | 494 / 509 µs | 100% / 98% | beyond: **carrier** |
| frame (`o1532-faithful - o1532-inl`) | +0.33 / +0.63 ms | 0.07 / 0.14 ns | 5 / 9 µs | 1% / 2% | within |
| lookup (`o1532-inl - o1532-nolk`) | +2.15 / -0.36 ms | 0.48 / -0.08 ns | 32 / -5 µs | 6% / -1% | within |
| host (`o1532-nolk - empty`) | -2.49 / +0.28 ms | | | -7% / 1% | within |

The first three parts add up to `mo1532 - o1532-nolk`: +36.07 / +34.85 ms, 107% / 99% of
added. Per execution = difference / 4,456,448; per launch = difference / 68.

Pass 1's lookup (+2.15 ms) and host (-2.49 ms) parts mirror each other through one low
`o1532-nolk` median (983.66 ms), and the host part exceeds resolution in pass 1 only. Neither
is a signal; the lookup's 6% should not be read as one.

## What it means (inferred, not measured)

**The cost is not the dispatch's executed instructions.** The probe runs once per thread, at the
kernel's exit, and on the 1532 path the dispatch executes a few compares and branches. A few
instructions per thread cannot take 0.5 ms per launch (about 29% of a launch of about 1.7 ms,
K9's estimate). So the dispatch part acts through how the whole kernel runs.
(12-09 correction, K11 in `gpu/opt-checks4-20261209`: the 68 launches are 34 long ones of about
9.2 ms and 34 short ones of about 0.45 ms, so "per launch" here and in the tables is an average
over unlike launches. In nsys the cost is +1.18 ms per long launch, +12.7%; K11 replaces the
"half of the +29%" arithmetic below.)

**The kernel's own code (entry to `EXIT`), compared statically after K10's runs:**
- `faithful`'s is `empty`'s plus 3 instructions around the probe call and `inl`'s is `empty`'s
  plus 2, in the same order (`body-k10.txt`).
- As built, it holds the same instructions as `faithful`'s plus 9 register moves, but
  with registers assigned differently and about 230 of its 1,616 instructions in another order
  (no spills).
- So the dispatch part changes how the whole kernel is compiled, not only its exit.

**Three things in the dispatch part can act through the whole kernel, statically:**
- **The 49th register.** With 128-thread blocks and 1 KiB of shared memory, registers limit how
  many blocks an SM holds:
  - 48 registers allow 10 blocks;
  - 49 registers (allocated as 56) allow 9.
  - A launch of 512 blocks on the 8 SMs then takes 8 rounds of 72 blocks instead of 7 rounds of
    80: one round more in 7, about +14%.
  - If every round took the same time, that would cover about half of the +29%.
- **The kernel's own code compiled differently.** It has 9 more register moves and reordered
  instructions at 49 registers.
- **The five `vprintf` calls.** The kernel contains them, but this run does not take them.

None of these is measured.

**For the plan.**
- On fsel the whole saving comes from leaving out the dispatch part.
- Dropping the frame and the call (`inl` against `faithful`) adds nothing measurable here.
- On tg (rec-cost 5b) the call, the index and the access were measurable too, so S1's scope is
  unchanged. fsel only says where P14 is.

## Next check (proposed, not run; needs the user's go-ahead)

K11 would separate the 49th register's residency from the rest of the dispatch part:
1. **ncu** (`sudo -n /usr/local/cuda/bin/ncu`) on one launch of `l2SelectMinK` for `mo1532` and
   for `faithful`: theoretical and achieved occupancy, the block limit from registers, and the
   duration.
2. **A timed rung `mo1532` with `.maxnreg 48`** on the kernel. It keeps the dispatch code and the
   `vprintf` sites at 48 registers, if ptxas fits it without spills. It is timed against
   `mo1532` and `faithful` as here, under rules written first.

## Noise

- **A git process.** One was started by the desktop app, not by this round. It ran at 27-40% of
  one core for 15-22 s at 23:26 and 23:37, during f2.
  - f2's `empty#2` (994.7 ms) started at that time.
  - f2's empty median is 983.94 ms with that run and 983.66 ms without it.
- **Runs 7-9 ms high.** Three other runs are that high with no such process: f1 `empty#3`,
  f1 `o1532-nolk#4` and f2 `empty-aa#5`. That is why medians are used.

## Not concluded

- Which piece of the dispatch part carries P14: the 49th register's residency, the kernel's
  own code compiled differently, or the `vprintf` calls.
- Other kernels.
- S1's own cost: its built form is measured when it is built.

## Files

- `RULES-k10.md`: the rules, the static outcome and the pre-check outcome.
- `analysis-k10.txt`: `scripts/analyze_k10.py` on the two passes.
- `forms-k10.txt`: SASS differences, registers and frames.
- `body-k10.txt`: the kernel's own code (entry to `EXIT`) compared across items (after the runs).
- `scripts/`: the scripts.
  - `run_k10.sh`, `passes_k10.sh`: the driver.
  - `make_k10.py`: `nolk`, `inl`.
  - `make_1532_ovr.py`: `faithful`, rec-cost's, unchanged.
  - `compile_k10.sh`, `forms_k10.py`, `analyze_k10.py`.
- `out/`: the driver logs per pass (`dump`, `pre`, `f1`, `f2`), with links to `runs/` (client,
  server and meta logs per run).
- `dumpv/`: the S2 dumps of `empty` and `mo1532` (gzip).
- `ovrv/`: the three rungs as the agent read them (gzip; the file name is the module's sha).
- `ptxas/`: ptxas reports.
- Working copies: `bpftime-gpu-work/proto/optck3`.
