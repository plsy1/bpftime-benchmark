# Warp-combined adds into the sum array (2026-12-16)

Written before any timed unit. User 12-16 ("先测合并"): measure how much combining map
operations inside a warp would save, as PTX overrides on the current build, before building it.

## What is already known, so not re-timed

- **Constant key** (every lane adds to the same key): 12-07/08 `o1531-one` (one word per key)
  lets ptxas merge a warp's adds into one RED (VOTEU/UFLO/UPOPC in SASS): 73-74% of 1531's cost
  on lud, 17-27% on tg (`gpu/opt-checks2-20261208`, K8a). It was not built because under lane
  keys it got dearer (K8b). A grouped form for constant keys would be that same merge.
- **Record stream minimal probe** (`mo1534`, no consumer): 3.16 G attempts, 98 K reserved on
  tg; the cell is almost all refusals, which are already one warp-combined RED per SM group.
- **block_sched on mul_mat_vec_q (41% / Neutrino 63%)**: 770 K records per token against 24.7 M
  thread executions per token: already one record per warp. Combining reservations cannot change
  it; its cost is the every-thread probe entry plus delivery.
- **Per-thread array**: one slot per thread; nothing to combine.

Open: **lane-varying keys**, the latency histogram's shape (each thread's bucket is its own).

## Forms (`make_wa.py` on the agent's dumps of `builds/x5f-5442de08b`)

- `same`: the dump unchanged (the override path's own A/A).
- `grp`: `activemask`, `match.any.sync.b32` on the lookup's key over the active lanes; the lowest
  lane of each group adds `popc(group)`. Exact for the tools here (each adds 1).
- `grpv`: `grp` for a general 64-bit value: the group's sum by three `redux.sync.add.u32` over the
  group mask (bits 0-15, 16-31, 32-63), the value the probe's constant 1.
- Static check done before these rules (ptxas sm_87 -O3, lat's mul_mat_vec_q module): 64
  registers, 592 B frame, no spills in all three; SASS 568 / 592 / 632 lines, one RED each,
  MATCH and POPC in `grp`, REDUX in `grpv`. The agent's register cap applies to overrides too
  (logged per unit).

## Cells and items

A. **Latency histogram** (`tools/bpf/lat_llama4.bpf.o`: start in the thread-local map, a log2
   bucket per kernel in the sum array; four llama.cpp kernels), `run_wl.sh`, llama-bench
   `-r 5`, one process per item, tokens/s = median of samples (as `rt`/`r1`):
   pp (512) and tg (128): `base`, `base-aa` (no agent), `lat`, `lat~same`, `lat~grp`,
   `lat~grpv`, `carryonly` (`-DPT_NOMERGE`: the bucket computed, no add: the ceiling).
B. **Lane-key minimal probe** (`optck/bpf/mo1531k_*`: key `threadIdx.x & 15`, 16 keys per warp,
   two lanes each), `run_wa.sh`: ludi (`lud -s 2048`, 10 processes per item, ms) and tg (one
   process, `-r 5`): `empty`, `empty-aa`, `mo1531k`, `o1531k-same`, `o1531k-grp`, `o1531k-grpv`.

Module cache off (`BPFTIME_CUDA_MODULE_CACHE=0`) for every agent unit. Order: a pre-check pass
(tg/pp `-r 1`, ludi one process; untimed, read alone), then timed passes w1 and w2, each item
order shuffled by the pass label, under the GPU lock, clocks checked before every unit (cpu5
1728000, GPU 1020000000).

Validity: rc 0; an override applied exactly when the item names one; the pass libraries loaded.
Only valid units are read.

## Counts (correctness of the forms)

- A: per workload, the histogram's sum (`map hist type 1531: sum`) equal in `lat`, `lat~same`,
  `lat~grp`, `lat~grpv` runs of the same `-r` (the four kernels' thread executions); buckets may
  move (timing).
- B: `mo1531k` sums equal to the thread executions (ludi 176,865,280 per process; tg as the
  as-built form at the same `-r`), every key's sum equal between forms.
- Any form with a different total is wrong and its timings are not read.

## Reported

- Overhead against `base` (A) or added time against `empty` (B), per pass; resolution per pass
  = |base - base-aa| (|empty - empty-aa|).
- **Ceiling** = `lat` - `carryonly` (what a free add would save), per pass.
- **Gain** of a form = `lat~same` - `lat~FORM` (and `lat` - `lat~FORM`), per pass.
- **Worth building** (the rule): `grp` or `grpv` gains beyond resolution in both passes on
  tg A, and the gain is at least a third of the ceiling; and it is not dearer than `lat~same`
  beyond resolution on pp in either pass. Otherwise: not worth building for this tool, recorded
  with the numbers. B is reported, not ruled (it prices the 16-key worst case).

## Predictions (for honesty, not a rule)

- Ceiling on tg about 1.5 points (pre-run single samples: lat 55.46, carryonly 56.53 t/s).
- `grp` recovers most of it (a warp's threads mostly fall in one or two buckets): 0.7-1.5
  points on tg; `grpv` a little less; pp within resolution.
- B: `grp` halves the atomics (16 groups of 2): a gain beyond resolution but under half of
  `mo1531k`'s cost over `empty`; on lud perhaps no gain if `match` costs as much as it saves.

## Addendum 1 (after the pre-check, before any timed unit)

- **The register cap is not applied to overridden PTX** (`lat~*` on tg: 3 overrides, no cap
  line; `lat~same` 53.6 t/s against `lat` 55.5, mul_mat_vec_q at 64 registers). `make_wa.py`
  now inserts the agent's cap (`.maxnreg 60` after the entry's parameters, as
  `reg_cap::with_maxnreg`) on that kernel in every `lat` form, `same` included; `lat` and
  `carryonly` as built are capped by the agent (logged).
- **Prefill loads other module texts** than generation (different hashes, also the
  mul_mat_vec_q module); the pp dumps (`dump/pp-lat`) are added to the same override dirs.
- **`grpv` dropped from the timed passes.** Pre-check, one sample each: lane-key probe on lud
  326.0 ms against 153.4 (`same`); on tg 18.1 against 44.7 t/s; the latency histogram on tg
  (uncapped) 49.2 against 53.6 t/s. A `redux.sync` per group mask serializes the groups; a
  general-value form needs another design. `grpv`'s pre-check numbers are reported as such.
- The rule's gain is read against `lat~same` (both through the override path, both capped).
- Pre-check counts so far: every form's sums equal the as-built sums (lat tg 3,167,728,128 and
  pp 51,365,888 at `-r 1`; lane-key 176,865,280 lud, 3,161,849,856 tg).
