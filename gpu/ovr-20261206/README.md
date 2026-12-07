# Where each map's cost goes (2026-12-06)

User 12-06 ("好的开始拆开销吧"): find what fundamentally produces each map's overhead (the
advisor's question at the 12-04 meeting); the start of the unified optimization plan. The five
maps as built on bpftime `proto/map-model-70f7bc1f` (9cbfc34e1; map code as at 08ff7993f), the
minimal probes of `gpu/mbench-20261203` (one map operation per probe, every thread), on two
kernels: Rodinia `lud_internal` (lud 2048; 4.1 million short threads, the most sensitive kernel
of 12-03) and llama.cpp tg `mul_mat_vec_q` (`-p 0 -n 128`). Nothing in bpftime was changed.

- Rules: `RULES-ovr.md`, written before any timed run. Driver `run_ovr.sh` (`passes_ovr.sh`
  ran the four passes); analysis `analyze_ovr.py` -> `analysis-ludi.txt`, `analysis-tg.txt` (addendum 1: `analysis-*-addendum1.txt`, `passes_ovr_a1.sh`).
- Static data first (registers, stack, SASS per probe): `static/STATIC.md`. Nsight Compute was
  tried and dropped: under its injection library the agent's load hook is bypassed, so the
  profiled kernels ran without probes (`ncu/RULES-ncu.md`).

## Method: ladders of PTX overrides

The agent writes each probe's patched PTX (dumped with `BPFTIME_CUDA_PTX_DUMP_DIR` under the
timed configuration: `dumpv/`, lud's kept here; the shas equal 12-03's). A **rung** is that PTX
with one piece removed or swapped (`ovrgen/make_ovr.py`; 1532's bodies `ovrgen/make_1532_ovr.py`
from 12-02), loaded instead of the generated one (`BPFTIME_CUDA_PTX_OVERRIDE_DIR`). A **piece**
is the time difference between two neighbouring rungs. Every rung was compiled with ptxas
(sm_87, -O3) and checked in SASS against the rung below it (`ovrgen/forms-*.txt`): each differs
by the intended instructions only; rungs with SASS identical to their neighbour were not timed.

Units: lud, ms of lud's timed region (median of 10 processes per item per pass); tg, µs per
token (median tokens/s of llama-bench samples 3-5, one process per item per pass). **ns per
thread** = the added time / thread executions of the kernel (lud 176,865,280 per run; tg
24,510,464 per token): an average over the GPU's parallel threads, not one thread's latency.
**Share** = the piece / the map's whole added time.

The **gate** is the framework's check at the start of every probe function: a load of the global
word `__bpftime_probes_enabled` and an early return. ptxas deletes it from the empty probe (a probe
that does nothing returns either way), so every map's cost against the empty probe includes it.

## Validity and resolution

All 39 items pre-checked (rc 0, override applied as required). Timed: lud 2 passes x 23 items x
10 processes, tg 2 passes x 16 items: 492 runs, all VALID (as-built items with no override,
override items with exactly one), rc 0, clocks fixed throughout. A/A (empty / empty-aa): lud
0.05 / 0.11 ms (0.1-0.2%), tg 4.8 / 71.7 µs per token (0.01 / 0.48%); empty's pass shift 0.01 ms
/ 0.5 µs. Each map's total on lud equals 12-03's drops (11.2 / 12.6 / 34.6 / 16.5 / 19.4%); on tg
it is within 0.6 points of B7's (1530 2.7-2.8% against 2.1-2.3%, 1531 4.7-4.8 against 4.9-5.0,
1533 8.8 against 8.9-9.6, 1534 without a consumer 10.3 against 10.5). 记录流(1534) without a
consumer refused 176,832,512 of 176,865,280 attempts per lud run and 15,711,109,120 of
15,711,207,424 per tg run (the rest are the first 32,768-98,304 records, kept).

## lud_internal: the pieces (pass 1 / pass 2)

| map, piece (rungs) | ms | ns per thread | share |
|---|---:|---:|---:|
| **线程本地 map(1530)**, whole, against `empty2` (drop 11.2 / 11.3%) | 6.70 / 6.79 | 0.0379 / 0.0384 | 100% |
| the thread's value in local memory: an 8-byte variable, two 8-byte stores per thread that nothing reads later (`o1530-nogate - empty2`) | 6.00 / 6.07 | 0.0339 / 0.0343 | 90 / 90% |
| its gate (one load: ptxas merges the two probes' gate loads) (`mo1530 - o1530-nogate`) | 0.70 / 0.71 | 0.0039 / 0.0040 | 10 / 10% |
| **求和数组(1531)**, whole (drop 12.9 / 12.3%) | 7.83 / 7.47 | 0.0443 / 0.0422 | 100% |
| gate (`o1531-nop - empty`) | 0.53 / 0.49 | 0.0030 / 0.0028 | 7 / 7% |
| shard address and a plain load, add, store (`o1531-ldst - o1531-nop`) | 3.21 / 3.24 | 0.0181 / 0.0183 | 41 / 43% |
| the atomic instead of the plain access (`mo1531 - o1531-ldst`) | 4.09 / 3.73 | 0.0231 / 0.0211 | 52 / 50% |
| *alternative:* one counter for all threads (`o1531-one - mo1531`) | -5.83 / -5.54 | -0.0330 / -0.0313 | -74 / -74% |
| *alternative:* a slot per thread index, no two warps on a line (`o1531-wide - mo1531`) | -3.44 / -3.09 | -0.0194 / -0.0175 | -44 / -41% |
| **设备哈希表(1533)**, whole (drop 16.5 / 16.5%) | 10.50 / 10.46 | 0.0594 / 0.0591 | 100% |
| gate (as 1531's) | 0.53 / 0.49 | 0.0030 / 0.0028 | 5 / 5% |
| hash and the directory word's load (`o1533-dir - o1531-nop`) | 4.19 / 4.14 | 0.0237 / 0.0234 | 40 / 40% |
| row, shard address and the atomic (`mo1533 - o1533-dir`) | 5.78 / 5.83 | 0.0327 / 0.0329 | 55 / 56% |
| **记录流(1534)**, no consumer, nearly every attempt refused as full (drop 19.4 / 19.4%) | 12.79 / 12.75 | 0.0723 / 0.0721 | 100% |
| gate | 0.53 / 0.49 | 0.0030 / 0.0028 | 4 / 4% |
| a 592-byte frame and the record's store on it (`o1534-nocall - o1531-nop`) | 1.14 / 1.30 | 0.0064 / 0.0074 | 9 / 10% |
| the call to the emit function (`o1534-retnp - o1534-nocall`) | 0.46 / 0.32 | 0.0026 / 0.0018 | 4 / 3% |
| emit body: the state word's load and the tests (`o1534-nored - o1534-retnp`) | 3.83 / 3.86 | 0.0217 / 0.0218 | 30 / 30% |
| the drop counter: one atomic on an (SM, lane) counter (`mo1534-absent - o1534-nored`) | 6.84 / 6.77 | 0.0387 / 0.0383 | 53 / 53% |
| **每线程数组(1532)**, whole (drop 34.6 / 34.6%) | 28.06 / 28.03 | 0.1586 / 0.1585 | 100% |
| the call, the key on the stack, the gate (`o1532-null - empty`) | 1.32 / 1.30 | 0.0075 / 0.0074 | 5 / 5% |
| a load and store without the index (`o1532-lane - o1532-null`) | 6.51 / 6.58 | 0.0368 / 0.0372 | 23 / 23% |
| index arithmetic and bounds checks (`o1532-tidmask - o1532-lane`) | 3.52 / 3.54 | 0.0199 / 0.0200 | 13 / 13% |
| footprint: one slot per thread, 32 MiB instead of 256 KiB (`o1532-faithful - o1532-tidmask`) | 14.73 / 14.80 | 0.0833 / 0.0837 | 52 / 53% |
| the generic helper's type dispatch (`mo1532 - o1532-faithful`) | 1.98 / 1.81 | 0.0112 / 0.0102 | 7 / 7% |
| *alternative:* warp-adjacent slots (`o1532-faithful - o1532-warpmajor`) | 0.51 / 0.50 | 0.0029 / 0.0028 | 2 / 2% |

Gate cross-check (`mo1531 - o1531-nogate`): 0.78 / 0.51 ms.

## llama.cpp tg mul_mat_vec_q: the pieces (pass 1 / pass 2)

On tg ptxas also deletes the gate from the no-operation rungs (`o1531-nop`, `o1533-nop` are
identical to `empty`), so the gate is in the first piece of each map; alone it is `mo1531 -
o1531-nogate`: 248 / 201 µs per token, 0.0101 / 0.0082 ns per thread. 每线程数组(1532) on tg:
12-02, `gpu/rec-cost-20261201/analysis-1532.txt` (type dispatch 5.4-5.6 points, footprint
9.4-9.5, index and bounds 5.5-5.8, load and store 3.9-4.4, call 2.4-3.3, of 24.8).

| map, piece | µs per token | ns per thread | share |
|---|---:|---:|---:|
| **线程本地 map(1530)**, whole, against `empty2` (drop 2.7 / 2.8%) | 425 / 444 | 0.0173 / 0.0181 | 100% |
| the thread's value in local memory (two stores nothing reads later) | 123 / 123 | 0.0050 / 0.0050 | 29 / 28% |
| its gate (one load, as on lud) | 302 / 321 | 0.0123 / 0.0131 | 71 / 72% |
| **求和数组(1531)**, whole (drop 4.8 / 4.7%) | 760 / 736 | 0.0310 / 0.0300 | 100% |
| gate, shard address, plain load, add, store | 696 / 733 | 0.0284 / 0.0299 | 92 / 100% |
| the atomic instead of the plain access | 64 / 3 (within A/A) | 0.0026 / 0.0001 | 8 / 0% |
| *alternative:* one counter for all threads | -150 / -154 | -0.0061 / -0.0063 | -20 / -21% |
| *alternative:* a slot per thread index | +74 (at pass 2's A/A) / +117 | +0.0030 / +0.0048 | +10 / +16% |
| **设备哈希表(1533)**, whole (drop 8.8 / 8.8%) | 1455 / 1445 | 0.0593 / 0.0590 | 100% |
| gate, hash, the directory word's load | 1013 / 996 | 0.0413 / 0.0406 | 70 / 69% |
| row, shard address and the atomic | 441 / 449 | 0.0180 / 0.0183 | 30 / 31% |
| **记录流(1534)**, no consumer (drop 10.3 / 10.3%) | 1716 / 1733 | 0.0700 / 0.0707 | 100% |
| gate, frame, record store, the call (split between the call and the rest unsettled: 406 + 139 / 313 + 244) | 545 / 557 | 0.0223 / 0.0227 | 32 / 32% |
| emit body: the state word's load and the tests | 836 / 912 | 0.0341 / 0.0372 | 49 / 53% |
| the drop counter | 335 / 264 | 0.0137 / 0.0108 | 20 / 15% |

## Addendum 1 (12-07): 1533's hash apart from its directory load

In SASS the hash for the probe's constant key is six uniform-datapath instructions per warp before
one strong 8-byte load of the directory word (`LDG.E.64.STRONG.GPU`); the miss path that made the
static count large is a separate function, not run for a prefilled key. New rung `o1533-dirfix`:
the hash replaced by its value for key 0 (the same slot word from a constant address; SASS against
`o1533-dir`: only the uniform hash instructions gone). Rules: `RULES-ovr.md`, addendum 1. Passes
a1, a2 (lud, 6 items x 10 processes) and b1, b2 (tg, 7 items), neighbours re-run in the same
passes; all 106 runs VALID. A/A: lud 0.075 / 0.043 ms; tg 62 / 85 µs per token (empty's pass
shift 90 µs: tg was noisier than on 12-06; 1533's total 1476 / 1567 µs, 8.9 / 9.5%).

| cell, piece | time | ns per thread | share of 1533 |
|---|---:|---:|---:|
| lud: the directory word's load and its tests (`o1533-dirfix - o1531-nop`) | 3.94 / 3.87 ms | 0.0223 / 0.0219 | 37 / 37% |
| lud: the hash (`o1533-dir - o1533-dirfix`) | 0.08 (at A/A) / 0.16 ms | 0.0005 / 0.0009 | 1 / 1.5% |
| tg: the directory word's load and its tests (`o1533-dirfix - empty` minus the same pass's gate, 237 / 211) | 694 / 706 µs | 0.0283 / 0.0288 | 47 / 45% |
| tg: the hash | 55 (within A/A) / 201 µs | 0.0022 / 0.0082 | 4 / 13% |

The hash is a small part of 1533 (1-1.5% on lud; on tg within resolution in one pass, 13% in the
other); the directory word's strong load with its tests is 37% of 1533 on lud and 45-47% on tg.

## What this shows

1. A map's cost is set by the memory operations each thread issues per probe call, not by its
   instruction count. On lud replacing 1531's plain load, add and store by an atomic adds no
   instruction but 0.021-0.023 ns per thread, half of 1531; 1530's two 8-byte local stores are
   90% of 1530.
2. Four kinds of memory operation account for most of each map:
   - **Atomics on per-lane addresses** (1531's add, 1533's add, 1534's drop counter): about half
     of each on lud (50-56%). The shards give each lane of a warp its own counter, so one atomic
     instruction carries 32 addresses. With a single shared address ptxas combines the warp's
     adds into one atomic (UFLO/UPOPC in `o1531-one`'s SASS): 1531 then costs 74% less on lud and
     20% less on tg, although every thread of the GPU hits the same 8 bytes.
   - **Footprint**: 1532's one slot per thread is 52-53% of 1532 on lud (9.4 of 24.8 points on
     tg, 12-02).
   - **Local memory**: 1530's minimal probe writes the thread's value at entry and its exit
     probe does not read it, yet the patched kernel keeps the value in an 8-byte local variable
     and stores it twice per thread (at kernel start and after the entry probe). Those two
     stores, which nothing reads later, are 90% of 1530 on lud and 28-29% on tg; with the value
     dropped (`o1530-notv`) the kernel is identical to the empty pair's. A tool that reads the
     value at exit keeps it live across the kernel's body: that cost is not measured here.
   - **Work on every call's path that includes a global load**: the gate (a load alone: 0.003
     ns per thread on lud, 0.008-0.010 on tg, where it is 71-72% of 1530 and 27-33% of 1531);
     1534's emit body, the state word's strong load with the tests around it (30% on lud,
     49-53% on tg; load and tests not separated); 1533's directory word's strong load with its
     tests (37% on lud, 45-47% on tg; its hash 1-13%, addendum 1).
3. The same piece weighs differently per kernel: on lud stores and atomics dominate (the atomic
   adds 0.021-0.023 ns over a plain store); on tg the atomic costs no more than the plain store
   (within resolution in pass 2) and the pieces that contain a load (gate, 1533's directory
   word, 1534's emit body) dominate. Why is not settled.
4. The call is small: 1534's call to its emit function is 3-4% on lud (32% together with gate,
   frame and record store on tg), 1532's call with its key 5% on lud.
5. Two things about the framework: the empty probe is not "a probe with its gate": the gate is
   deleted from it, and is 4-10% of each map on lud and up to 72% of 1530 on tg. And Nsight
   Compute cannot profile bpftime's patched kernels (the hook is bypassed).

## For the optimization plan (not built here)

- 1530: do not store a value no later probe reads (the stores are 90% of 1530 on lud, 28-29% on
  tg); the cost of a value read at exit is still to be measured.
- The gate: one load per kernel launch or thread instead of per probe call.
- 1531, 1533, 1534's drop counter: combine a warp's adds before the atomic, keeping the shards
  across warps (the single-counter variant shows the size: -74% of 1531 on lud, -20% on tg).
- 1534: a cheaper refusal than the state word's load and tests (30% lud, 49-53% tg).
- 1533: the hash is cheap; the directory word's strong load is the piece to look at (37% lud,
  45-47% tg).
- 1532: the footprint follows from one slot per thread; warp-adjacent slots gain 2% on lud
  (9 points on pp, 12-02).

## Not concluded

Other kernels; kept records (on both kernels nearly every attempt is refused; kept records:
12-01, `gpu/rec-cost-20261201`); why a piece costs what it costs beyond the instructions shown;
whether the pieces add the same way once one of them is removed in the real implementation.
