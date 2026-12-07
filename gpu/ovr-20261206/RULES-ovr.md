# Where each map's cost goes: PTX override ladders (rules, 2026-12-06)

User 12-06 ("开始拆开销吧"; the advisor asked at the 12-04 meeting what fundamentally produces
the overhead), then "PTX override breakdown" after Nsight Compute could not see the patched
probes (`ncu/RULES-ncu.md`: under ncu's injection the agent's load hook is bypassed). Static
data: `static/STATIC.md`. Written before any timed run; nothing in bpftime is built or changed.

## Method

Each map's minimal probe (the objects of the five-map rounds) is cut into rungs. A rung is
the agent's own patched PTX for that probe (dumped under the timed configuration,
`dumpv/<obj>/<sha>.ptx`, the same shas as the 12-03 dumps) with one piece removed or swapped
(`ovrgen/make_ovr.py`; 1532's bodies from `../rcost/make_1532_ovr.py`), loaded in its place
by `BPFTIME_CUDA_PTX_OVERRIDE_DIR` (`ovrv/<obj>/<variant>/`). The difference between two
neighbouring rungs is the cost of that piece, read as ms of the timed region (lud) or ns per
token (tg) and as ns per thread execution, which add along a ladder; the throughput drop
against the empty probe is given beside it.

Every rung was assembled with ptxas (sm_87, -O3, as bpftime's nvPTXCompiler) and its SASS
compared with the rung below it (`ovrgen/forms.py`, `ovrgen/forms-<cell>.txt`). A rung whose
SASS is identical to its neighbour is not timed (listed below). Finding from that check: in
the empty probe ptxas deletes the enable gate (the load of `__bpftime_probes_enabled` and the
early return), so every map's drop against the empty probe includes that per-thread load.

## Ladders (piece = upper rung minus lower rung)

Framework piece common to all maps:
- **gate**: lud `o1531-nop - empty` (the probe with no map operation keeps the gate; its SASS
  differs from `empty` by the gate's load, test and return only; `o1533-nop` is identical to
  it), cross-checked by `mo1531 - o1531-nogate` (lud and tg; on tg `o1531-nop` is identical to
  `empty`, so tg has only the cross-check).

线程本地 map(1530), against `empty2` (an entry and an exit probe):
- **value in local memory**: `o1530-nogate - empty2` (the kernel keeps the thread's value in an
  8-byte local variable: stored at kernel start, loaded and stored around the entry probe's
  call; SASS +2 STL.64)
- **gates**: `mo1530 - o1530-nogate`
- (`o1530-notv`, the value kept in a register, is SASS-identical to `empty2`: not timed)

求和数组(1531), against `empty`:
- lud: **gate** `o1531-nop - empty`; **address and a plain load/add/store** `o1531-ldst -
  o1531-nop`; **atomic instead of the plain access** `mo1531 - o1531-ldst` (RED.E.ADD.64)
- tg: **gate, address and plain access** `o1531-ldst - empty`; the atomic as on lud
- **shards**: `o1531-one` (every thread on one counter) and `o1531-wide` (an 8-byte slot per
  thread index & 32767 in a 256-KiB array of the module: lanes adjacent, warps apart), each
  against `mo1531` (the (SM & 7, lane) shards: 32 slots per SM, two 128-byte lines)

设备哈希表(1533), against `empty`:
- **gate**: as above (lud `o1533-nop` = `o1531-nop`; tg identical to `empty`)
- **hash and directory load**: `o1533-dir - o1531-nop` on lud, `o1533-dir - empty` on tg (the
  hash, the slot word's relaxed load, the compare; the atomic removed)
- **row and shard address and the atomic**: `mo1533 - o1533-dir`
- cross-check: `mo1533 - mo1531`

记录流(1534), no consumer (`mo1534-absent`; with no consumer nearly every attempt is refused
as full, 32,768 of 177 million kept on lud), against `empty`:
- **gate, a 592-byte frame, the record's store**: `o1534-nocall - empty` (the record is built
  on the stack; the call removed); its part beyond the gate: `o1534-nocall - o1531-nop` (lud)
- **the call**: `o1534-retnp - o1534-nocall` (the emit function called, body returns at once;
  `o1534-ret`, with the record pointer, is SASS-identical: not timed)
- **the emit body without its drop counters**: `o1534-nored - o1534-retnp` (the state word's
  load, the tests; the kept path present, run 32,768 times)
- **the drop counter**: `mo1534-absent - o1534-nored` (one RED on an (SM, lane) counter)

每线程数组(1532), lud only (tg and pp: 12-02, `../rcost/analysis-1532.txt`), against `empty`:
- **call (and the key on the stack, the gate)**: `o1532-null - empty`
- **load and store, no index**: `o1532-lane - o1532-null`
- **index arithmetic, bounds**: `o1532-tidmask - o1532-lane` (footprint 256 KiB)
- **footprint**: `o1532-faithful - o1532-tidmask` (one slot per thread, 32 MiB)
- **type dispatch**: `mo1532 - o1532-faithful` (the generic helper as built)
- **index order**: `o1532-faithful - o1532-warpmajor` (warp-adjacent slots)

## Items

- lud (`ludi`, Rodinia lud 2048, `lud_internal`, as `run_mb.sh`): empty, empty-aa, empty2,
  mo1530, o1530-nogate, o1531-nop, o1531-nogate, o1531-ldst, mo1531, o1531-one, o1531-wide,
  o1533-dir, mo1533, mo1534-absent, o1534-nocall, o1534-retnp, o1534-nored, mo1532,
  o1532-null, o1532-lane, o1532-tidmask, o1532-faithful, o1532-warpmajor (23).
- tg (llama.cpp `mul_mat_vec_q`, `-p 0 -n 128 -r 5`, as `../srec/run_mo5.sh`): empty,
  empty-aa, empty2, mo1530, o1530-nogate, o1531-nogate, o1531-ldst, mo1531, o1531-one,
  o1531-wide, o1533-dir, mo1533, mo1534-absent, o1534-nocall, o1534-retnp, o1534-nored (16).

Driver `run_ovr.sh` (configuration of the 12-03 rounds: segment 1024 MiB, thread count 4,194,304
lud / 720,896 tg; 1533 prefilled; 1534 with `pt_loader_srec` and no consumer).

## Runs

- Two passes per cell (lud `l1`, `l2`; tg `t1`, `t2`), all units of a pass shuffled by its
  label. lud: 10 processes per item, the median of the timed region (lud's own stopwatch). tg:
  one process per item, the median tokens/s of llama-bench samples 3-5 (as 12-02).
- Before every unit: cpu5 at 1,728,000 kHz, GPU at 1,020 MHz, EMC unchanged from the pass
  start; apt idle; MemAvailable minus the segment at least 1,024 MiB. A change stops the pass.
- The GPU lock is held for each pass; every run is bounded (`timeout`); nothing CPU-heavy runs
  during a pass.
- Pre-check first (`PRE=1`, one unit per item, untimed): rc 0, the override applied, the
  metric printed. A body that crashes or hangs stops the round.

## Validity

- An as-built item is valid only if its client log shows no "PTX override"; an override item
  only if it shows exactly one (one module per cell). The driver marks each unit VALID or
  INVALID; invalid units are not read.
- Sums and identities (1531-1533 sums equal the executions; 1534's accounting) are not
  checked for override items: no-op, racy (`ldst`) and redirected (`one`, `wide`) bodies break
  them by design. For as-built items they were checked on 12-03.
- Resolution: the A/A pair (empty / empty-aa) and the pass shift per cell. A piece within
  resolution in both passes is reported as such, not as a number.

## Reading

- Thread executions: lud 176,865,280 per run (1534's ATTEMPTS on 12-03); tg 24,510,464 per
  token (12-02). ns per thread execution = the piece's time / those.
- Not concluded: anything about other kernels; the cost of a kept record (lud and tg refuse
  nearly all; kept records were measured on 12-01, `../rcost/summary.txt`, K1 / K8); why a
  piece costs what it costs beyond the instructions the forms show.

## Addendum 1 (2026-12-07, before its runs): 1533's hash apart from its directory load

User 12-07 ("Add the rung"). Review of the results: on tg the piece `o1533-dir - empty` (69-70%
of 1533) and on lud `o1533-dir - o1531-nop` (40%) hold the hash and the directory word's load
together. In SASS the hash for the probe's constant key is six uniform-datapath instructions per
warp (UIMAD, shifts, adds) before one `LDG.E.64.STRONG.GPU`; the miss path that made the static
count +136 is a separate function not run for a prefilled key.

- New rung `o1533-dirfix`: as `o1533-dir`, the four hash instructions replaced by the hash's
  value for key 0 (1000: the same slot word, from a constant address). SASS against `o1533-dir`:
  the uniform hash instructions gone, the same strong load at the same address (+0x3e8 folded
  into the offset), nothing else (`ovrgen/forms-*.txt`, ladder 1533f).
- Pieces: **hash** = `o1533-dir - o1533-dirfix`; **directory load and tests** = `o1533-dirfix -
  o1531-nop` (lud), `o1533-dirfix - empty` minus the gate (tg; the gate from `mo1531 -
  o1531-nogate` of the same pass).
- Items, two passes each (`a1`, `a2` lud; `b1`, `b2` tg), the neighbours re-run in the same
  passes: lud empty, empty-aa, o1531-nop, o1533-dirfix, o1533-dir, mo1533 (10 processes each);
  tg empty, empty-aa, o1531-nogate, mo1531, o1533-dirfix, o1533-dir, mo1533. Pre-check, runs,
  validity and resolution as above.
