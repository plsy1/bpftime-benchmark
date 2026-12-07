# Rules: the optimization checks K1-K7 (2026-12-07)

Written before any timed run of this round. Plan: results `gpu/opt-plan-20261207/PLAN.md`
(section 3), accepted by the user 12-07 ("按推荐来"). Every check is a PTX override of a probe's
patched PTX, as on 12-06 (`gpu/ovr-20261206`); nothing in bpftime changes.

## Setup

- Board: Jetson Orin Nano, sm_87, CUDA 13.2; cpu5 at 1,728,000 kHz (min = cur), GPU 1,020 MHz,
  EMC as at the pass start, checked before every unit (the driver stops on a change).
- bpftime: `bpftime-proto-70f7/build-cuda` at 9cbfc34e1 (the build of 12-06; only CLAUDE.md
  changed since).
- Cells, as 12-06: **ludi** = Rodinia `lud -s 2048`, `CUDA_MODULE_LOADING=EAGER`, probe on
  `lud_internal`, 10 processes per item per pass, lud's own timer (ms); **tg** = llama-bench
  `-m tinyllama Q4_K_M -r 5 -o json -p 0 -n 128`, probe on `mul_mat_vec_q`, one process per item
  per pass, tokens/s = median of samples 3-5 (the first timed samples run slow).
- Probes (`bpf/`, `build_ok.sh`): the floors and minimal probes of 12-03 copied byte for byte
  (`empty`, `empty2`, `mo1530`, `mo1531`, `mo1533`, `mo1534`); new: `mo1530l` (1530, the exit
  uses the value: a check sum array is added to only if the value differs), `mo1531k` (1531 of
  16 entries, key `threadIdx.x & 15`).
- Rungs: `make_ok.py` (`gen_ok.sh`) on the agent's dumps (`dumpv/`; the copied probes' dumps are
  12-06's, the same shas), compiled by `compile_ok.sh` (ptxas sm_87 -O3), SASS compared by
  `forms_ok.py` -> `forms-ludi.txt`, `forms-tgk.txt`. A rung is timed only if its SASS differs
  from its neighbour by the intended instructions; this is checked and written below before the
  pre-check pass.
- Driver: `run_ok.sh PASS ITEM...` (from 12-06's `run_ovr.sh`), all units of a pass shuffled by
  the pass label; every run bounded by `timeout`, the GPU lock taken with `flock -o`.

## Items

| item | what | check |
|---|---|---|
| `base` | no agent | framework (K7) |
| `empty`, `empty-aa` | empty exit probe, twice | zero point, A/A |
| `empty2` | empty entry and exit probes | 1530's zero point |
| `mo1530` | 1530, exit does not use the value (12-06's) | reference |
| `mo1530l` / `o1530l-reg` | 1530, exit uses the value / carried in a `.reg` | K1 |
| `mo1531` / `o1531-nogate` / `o1531-cgate` | 1531 / without gate / gate word in `.const` | K2 |
| `o1531-sm` / `o1531-one` | 1531 one word per SM / one word for all threads | K3 |
| `mo1531k` / `o1531k-sm` | 1531 lane key / the same with one word per SM | K3 |
| `mo1533` / `o1533-crow` / `o1533-weak` | 1533 / directory word from `.const` / weak load | K4, K5 |
| `mo1534-absent` / `o1534-weak` / `o1534-inl` / `o1534-inlsm` | 1534 without consumer / weak hint / refusal inlined / inlined with one counter word per SM | K5, K6 |
| `oe-jit` (tg only) | the empty probe's module with the kernel's probe call removed | K7 |

ludi: 21 items (no `oe-jit`), tg: 22 items.

## Passes

Pre-check `pre` (PRE=1: one process per ludi item, `-r 1` on tg, untimed): every item runs,
rc 0, the override count right. Then timed passes `l1`, `t1`, `l2`, `t2` in this order, each
with all its cell's items. If a pass is invalid as a whole (clocks, a crash of the board), it is
run again under a new label and the reason written here first.

## Validity (per run)

- rc 0 for client and server; as-built items with no "PTX override" line, override items with
  exactly one.
- Semantics, for the rungs that keep them (all but `o1531-one`, which sends every count of key 0
  to one word, still summed): 1531, 1531k and 1533 sums equal the executions (ludi 176,865,280
  per run; tg the same pass's `mo1531` sum); 1530l's check sum array 0; 1534: ATTEMPTS equal
  the executions, ATTEMPTS = RESERVED + OPEN + every DROP word, RESERVED = ENQUEUED + PENDING +
  the exit words, FAULTS and UNACCOUNTED_MAX 0. A run that fails these is not read, and the rung
  is reported as wrong.

## Reading

- Each figure per pass: ludi medians of 10 runs (ms), tg tokens/s (median of samples 3-5) turned
  into µs per token. ns per thread = difference / thread executions (ludi 176,865,280 per run,
  tg 24,510,464 per token).
- Resolution per cell and pass: the A/A pair (`empty` - `empty-aa`) and the pass shift of
  `empty`. **Beyond resolution** = the difference exceeds both in both passes, same sign.
- Decision rules (PLAN section 3):
  - K1: S3 is built if `mo1530l - o1530l-reg` is beyond resolution in ludi or tg and the `.reg`
    form is not dearer beyond resolution in the other.
  - K2: S2 is built if `mo1531 - o1531-cgate` is beyond resolution and `o1531-cgate -
    o1531-nogate` within resolution in at least one cell.
  - K3: S4 is built if `mo1531 - o1531-sm` is beyond resolution in both cells and `o1531k-sm -
    mo1531k` is not dearer beyond resolution in either.
  - K4: S5 is built if `mo1533 - o1533-crow` is beyond resolution in both cells.
  - K5: memory-model work on a load is opened only if its weak form (`mo1533 - o1533-weak`,
    `mo1534-absent - o1534-weak`) is beyond resolution in both cells.
  - K6: S6 is built if `mo1534-absent - o1534-inl` is beyond resolution in either cell and not
    dearer beyond resolution in the other; its counter is one word per SM if `o1534-inl -
    o1534-inlsm` is beyond resolution in both cells.
  - K7: report only: `oe-jit - base` (the agent's build of the module) and `empty - oe-jit` (the
    call of an empty probe), on tg.
- Not concluded here: other kernels; keys other than the two used; any kept-record cost (both
  cells refuse nearly every 1534 attempt); whether the built forms cost what the rungs cost (the
  final round measures that).

## SASS of the rungs (filled in before the pre-check)

ludi (`forms-ludi.txt`, written 12-07 18:30): every rung differs from its neighbour by the
intended instructions only.
- K1 `reg`: STL.64 -2, LDL.64 -1, kernel stack 8 -> 0 B, 36 -> 34 registers.
- K2 `cgate`: the gate's LDG.E gone (the word read as a constant-bank operand); `cgate -> nogate`
  then removes the compare and the early return only.
- K3 `sm`: the lane gone and the warp's adds combined (VOTEU.ANY, UFLO, UPOPC: one RED per warp);
  `one` combined likewise; `mo1531k -> sm`: the lane gone, no combining (lanes hold 16 keys).
- K4 `crow`: LDG.E.64.STRONG.GPU and the uniform hash instructions gone.
- K5 `weak`: LDG.E.64.STRONG.GPU -> LDG.E.64, nothing else (1533 and 1534).
- K6 `inl`: in the probe one LDG.E.64.STRONG.GPU, the tests, one RED.E.ADD.64.STRONG.GPU on the
  (SM, lane) row, a branch around the call; `inl -> inlsm`: the RED's lanes combined (VOTEU.ANY,
  UFLO, UPOPC).
- K7 `jit`: the kernel's CALL.REL.NOINC gone.

tg (`forms-tgk.txt`, 12-07 18:35): the same changes as ludi for K1-K6 (168 registers and no stack
in every form; K1 `reg` STL.64 -2, LDL.64 -1). K7 `jit`: in mul_mat_vec_q ptxas had placed the one
PTX call of the exit probe at 11 exit paths (CALL.REL.NOINC -11); without it the kernel's exit
paths are laid out again (64 instructions fewer). So `empty - oe-jit` on tg is the call with its
effect on the kernel's layout, not the call instruction alone.

Items timed: all listed above (every rung passed).

## Pre-check outcome (written before l1)

`ok-pre-20261207-182827`: 43 units (ludi 21, tg 22), all rc 0 and VALID (override counts right), every
run's semantics as required (`analyze_ok.py`: all read): 1531, 1531k and 1533 sums = the
executions (ludi 176,865,280; tg with `-r 1` 3,161,849,856), `o1533-crow` included (key 0's
row is 0); 1530l's check 0 with and without `reg`; 1534 ATTEMPTS = the executions and both
identities in `mo1534-absent`, `weak`, `inl`, `inlsm`. The agent's switch-off at exit wrote
the `.const` gate word too ("probes switched off in 1 of 1" in `o1531-cgate` on both cells):
`cuLibraryGetGlobal` reaches a constant symbol (whether a later launch reads the new value is
for S2's tests). Next: l1, t1, l2, t2.
