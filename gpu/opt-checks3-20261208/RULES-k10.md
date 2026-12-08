# Rules: check K10, the parts of 1532's kernel cost on fsel (2026-12-08)

Written before any run of this round, dumps included. The user asked for K10 on 12-08 ("做 K10")
after K9 (`gpu/opt-checks2-20261208`) found 每线程数组(1532)'s cost on FAISS k-selection (fsel,
P14) on the kernel side: `mo1532 - o1532-nolk` was 98% / 101% of the added 34.3-34.4 ms per run
(7.7 ns per probe execution, about 0.5 ms per launch). K10 splits that kernel part into three
pieces with PTX overrides of the probe's patched PTX; nothing in bpftime changes for it. Plan:
`gpu/opt-plan-20261207/PLAN.md` (P14).

## Setup

- **Board:** Jetson Orin Nano, sm_87, CUDA 13.2. cpu5 at 1,728,000 kHz (min = cur), GPU at
  1,020 MHz, EMC as at the pass start; checked before every unit, the driver stops on a change.
  GPU lock with `flock -o`; every run under `timeout`. No CPU-heavy work during timed passes.
- **bpftime:** the measurement build `bpftime-proto-70f7/build-cuda` at c4982a786 (S2: the probe
  switch word in `.const`). Checked 12-08: agent md5 011ee02ab8b88f23613a838703102026, server md5
  52e2a7d6825095b3bd949b02d27075fe. S2 changed every patched PTX, so K9's dumps and rungs do not
  apply: this round dumps again and times every item again, including `empty`, `mo1532` and
  `o1532-nolk`. No difference is taken against K9's numbers.
- **Cell and driver:** fsel as K9 (`run_k10.sh`, a copy of `../optck2/run_k9.sh` with its own
  output, dump and override directories): `mb_faiss flat 200000 1024 16 16`, `MB_TEMP_MB=1024`,
  lazy loading, probe on `faiss::gpu::l2SelectMinK<int, float, 32, 2, 128>` at its exit; 5
  processes per item per pass; the value is FAISS's region time in ms (`MB-METRIC`).
- **Rungs:** made from this round's dump of `mo1532` (`dumpv/mo1532_fsel/`, pass `dump`) by
  `make_k10.py` (`nolk`, `inl`) and `make_1532_ovr.py` (`faithful`; rec-cost's generator, copied
  unchanged); compiled by `compile_k10.sh` (ptxas sm_87 -O3 -v), SASS compared by `forms_k10.py`.
  Every rung must keep the S2 gate (one `ld.const.u32 %bpftime_on` load).

## The rungs

As built (`mo1532`), the probe function stores key 0 in its 592 B stack frame (the eBPF stack)
and calls helper 1 (`_bpf_helper_ext_0001`) with the key's address; the helper runs the map-type
dispatch, reaches the 1532 branch, checks the map's base for null, computes the thread index,
checks thread < the map's thread count and key < max_entries, and returns base + (key x threads
+ thread) x value size; out of range it warns once through `vprintf` (its own 40 B frame). The
probe then loads, adds 1 to and stores the 8 B value. In K9's (pre-S2) build, ptxas inlined all
of it into the kernel: 49 registers instead of 48, a 632 B frame, 664 instructions more.

| rung | what is left of the probe after the gate |
|---|---|
| `mo1532` (as built) | everything above |
| `o1532-faithful` | helper 1's body replaced by the 1532 branch alone: no map-type dispatch, no null-base check, no warning path (so no `vprintf`, no 40 B frame); the frame, the key's store and the call stay |
| `o1532-inl` | no frame, no key in memory, no call: the slot computed inline with key 0 as a constant, the same thread index text as `faithful`, both bounds checks, then the value's load, add and store as built |
| `o1532-nolk` | nothing (as K9): the gate, then return; the map stays in the object and is delivered |

`faithful` against the dump's 1532 branch: besides the removed parts, its thread index adds
`y x width` with one 32-bit `mad` before sign-extending (as built: a 32-bit multiply, then two
sign extensions and a 64-bit add), and it loads max_entries unsigned (as built: signed). For
fsel's 512 blocks of 128 threads the values are the same.

`null` (rec-cost: helper 1 returns 0 at once) is not used: once inlined, nothing reads the key's
stack slot, so it is expected to compile to `nolk`'s kernel and would split nothing; `inl`
separates the frame from the lookup's work instead.

RULES-ok2.md said rec-cost's S1-form rungs were not timed on fsel and did not model S1 there.
Here `faithful` is timed as a split of the kernel part, not as a model of S1. `inl` has S1's
shape on fsel (an inline lookup with a constant key, no frame, no call) [inferred: S1 is not
built, and its code may differ].

## Static checks (before any timed run; the outcome is appended below before `pre`)

1. The dumps of `empty` and `mo1532` each hold one `ld.const.u32 %bpftime_on` gate and no
   `ld.global` of `__bpftime_probes_enabled`.
2. `mo1532` as built: registers, stack frame and CALLs of the kernel recorded (K9: 49, 632 B).
3. `faithful`: no CALL left in the kernel; registers and frame recorded (expected 48, 592 B).
4. `inl`: no CALL, no stack frame (0 B); registers recorded.
5. `nolk`: the kernel's SASS identical to `empty`'s.
6. A rung failing 3-5 is not timed; its generator is fixed first and this file updated.
7. If `faithful` and `mo1532` have the same register count, the dispatch part below contains no
   register change, and the register candidate is not tested by K10 (written as such).

## Items and passes

Items: `empty`, `empty-aa`, `mo1532`, `o1532-faithful`, `o1532-inl`, `o1532-nolk`, all in the
same passes. Pre-check `pre` (PRE=1: one process per item, untimed): every item valid as below.
Then the timed passes `f1` and `f2`. A pass invalid as a whole (clocks, a crash of the board, an
item with fewer than 4 valid runs) is run again under a new label, and the reason is written
here first.

## Validity (per run)

- rc 0 for client and server; `MB-METRIC` present.
- As-built items have no "PTX override" line; `o1532-*` exactly one.
- `mo1532`, `o1532-faithful`, `o1532-inl`: 1532's sum 4,456,448 (the probe's executions), 65,536
  nonzero words, 0 failed lookups. `o1532-nolk`: sum 0, 0 nonzero words. Every 1532 item: the
  map's exit summary present with at least 2 deliveries (counts reported).
- A run that fails these is not read.

## Reading

- Medians per item per pass (ms). ns per execution = difference / 4,456,448; per launch =
  difference / 68 (68 launches of 65,536 threads).
- **Resolution** per pass: the largest of the empty A/A (`empty - empty-aa`), empty's pass shift,
  and the pass shifts of the two items compared. **Beyond resolution** = the difference exceeds
  it in both passes, with the same sign.
- added = `mo1532 - empty`. Parts (they add up to `mo1532 - o1532-nolk`, K9's kernel part):
  - **dispatch part** `mo1532 - o1532-faithful`: the map-type dispatch, the null-base check, the
    warning path with `vprintf` and its 40 B frame (not taken here), and whatever register or
    occupancy change they bring;
  - **frame part** `o1532-faithful - o1532-inl`: the 592 B frame, the key's store and load
    through it, the key-dependent multiplies, and the call if one is left;
  - **lookup part** `o1532-inl - o1532-nolk`: the thread index, both bounds checks, the slot's
    address and the value's load, add and store (each thread its own 8 B slot of a 512 KiB
    array);
  - **host part** `o1532-nolk - empty`: K9's host part, measured again.
- Share = part / added, per pass.

## Outcome

- **Carrier:** a part beyond resolution with a share of at least 1/3 in both passes. All
  carriers are named; with none, the kernel part is "spread" and every part is reported with its
  resolution.
- **The register candidate** (49 registers, 9 instead of 10 resident blocks per SM): if static
  check 7 does not apply, it is **ruled out as the main cause** when the dispatch part is within
  resolution, or beyond it with a share below 1/3 in both passes. If the dispatch part is a
  carrier, the register stays a candidate together with the dispatch code and the warning path;
  K10 does not separate them.
- `inl - empty` and `mo1532 - inl` are reported as what an inline 1532 lookup costs on fsel and
  what it would save there [inferred for S1, which is not built].
- Nothing is built from K10 without the user's decision.

## Not concluded here

Other kernels and keys; why a carrier costs what it costs (for example by occupancy or memory
counters); S1's own cost (its built form is measured when it is built).

## Order

1. `dump` (`empty`, `mo1532` on fsel, untimed); rungs; static checks 1-7; outcome appended here.
2. `pre`; outcome appended here.
3. `f1`, `f2` (about 42 min each).
4. Analysis (`analyze_k10.py`), write-up in results `gpu/opt-checks3-20261208`.

## Static outcome (written 12-08 22:40, before `pre`)

Dumps `k10-dump-20261208-221915` (S2 build; `mo1532`'s run counted 4,456,448, 65,536 words).
`forms-k10.txt` has the SASS differences in full; registers and frames from ptxas:

| item | kernel registers | stack frame | spills | SASS instructions | calls beyond `empty`'s |
|---|---:|---:|---:|---:|---|
| `empty` | 48 | 0 | 0 | 3,256 | |
| `mo1532` | 49 | 632 B | 0 | 3,912 | helper 1 once (CALL.REL), 5 `vprintf` sites (CALL.ABS), 1 more call of a kernel-internal routine |
| `o1532-faithful` | 48 | 592 B | 0 | 3,344 | helper 1 once (CALL.REL) |
| `o1532-inl` | 48 | 0 | 0 | 3,304 | none |
| `o1532-nolk` | 48 | 0 | 0 | 3,256, SASS identical to `empty` | none |

1. Both dumps hold one `ld.const.u32 %bpftime_on` gate and no `ld.global` of the word; every rung
   keeps it (the SASS reads it from bank 3: `ISETP.NE.AND P0, PT, RZ, c[0x3][...]`). Holds.
2. `mo1532`: 49 registers, 632 B, as K9. Holds.
3. **Amended.** Check 3 expected `faithful` without a CALL, from K9's wording that ptxas
   "inlines the lookup into the kernel". The SASS shows otherwise, for the as-built form too: the
   probe function is a subroutine of the kernel's code (in every item, `empty` included), and
   helper 1 is a further subroutine, called once from it, in `mo1532` and in `faithful` alike.
   K9's "inlined" meant compiled into the same kernel, not inlined at the call. So `faithful`
   keeps the call exactly as built, and it is timed as it is: the dispatch part holds no change
   of the call, and the frame part holds the call to helper 1 (its parameters, call and return)
   with the frame and the key's store and load. `faithful`: 48 registers, 592 B.
4. `inl`: no call beyond `empty`'s, no frame, 48 registers. Holds.
5. `nolk`: SASS identical to `empty`'s. Holds.
7. `faithful` (48) and `mo1532` (49) differ in registers, so the dispatch part contains the 49th
   register; the register candidate is tested as written under Outcome.

All three rungs are timed. Next: `pre`.

## Pre-check outcome (written 12-08 22:36, before `f1`)

`k10-pre-20261208-222633`: 6 units, all rc 0, override counts right (VALID). 1532: `mo1532`,
`o1532-faithful` and `o1532-inl` sum 4,456,448 with 65,536 nonzero words and 0 failed lookups;
`o1532-nolk` sum 0, 0 nonzero words; every 1532 item delivered 38 times. (`analyze_k10.py`'s
"fewer than 4 valid runs" line applies to the timed passes only; `pre` has one run per item.)
No value of `pre` is read. Next: `f1`, `f2`.
