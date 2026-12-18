# Wait mode, records by value (2026-12-19)

User 12-19 "修等待写法", after gpu/fin-20261219: NVBit block_sched's wait mode
(`bsx_exit_gmw`) passes the record by pointer to `gpu_maps_dev::record_output_wait`; at the same
stream size with no record overflowing it cost +21% (hotspot 7,466 against 6,166 ms), +18% (lud),
-21% t/s (generation) over drop mode, which passes the words by value (`record_output_words`,
gpu/dw-20261218). Written before the change.

Change: gpu-maps gets `record_output_wait_words<N>(base, geom, ctl, const uint64_t (&w)[N])`:
the same protocol as `record_output_wait` (closed check counted; the full hint and an emit that
finds no room go to the overflow channel), the words stored from registers; only the two
overflow branches copy the words into a local array for `__gpu_maps_recwait_put`. The reserve
and store part is shared with `record_output_words` (one helper); `record_output_words`'s code
must not change. The NVBit tool's `bsx_exit_gmw` uses the new function.

Checks (all before timing):
- C1 gpu-maps recwait suite: every case as before (overflow, slow, stall, gone, partial, drop,
  words, ptx, unpub PASS; control CAUGHT), 4-word and 36-word records; a new case `wwords`
  (the new function on a wait stream, E 32,768, four launches of 262,144 records) PASS with the
  overflow case's conditions (every record once, none dropped, overflow used).
- C2 `record_output_words` unchanged: the NVBit block_sched tool's `bsx_exit_gm` SASS identical
  before and after (cuobjdump of the tool library).
- C3 bpftime: 71 reference objects' patched PTX identical (the change is CUDA C only: no emitter,
  no device text); suites as before.
- C4 SASS of `bsx_exit_gmw`: no local-memory stores of the record outside the overflow branch.

Timing: NVBit block_sched, gm against gmw at the same size (as run_supp.sh: E 8,947,848 after the
1 GB cap), hotspot, lud, FAISS IVF, generation; two passes of 3, the second reversed; counts read.
Prediction: gmw within 3% of gm on every cell (was +18-21%); counts as before, overflow 0.
Kept if C1-C4 hold and gmw is within 5% of gm on hotspot, lud and generation.

## Addendum after the checks (before timing)

- C3 not run as a build: bpftime does not compile `device/gpu_maps.cuh` (only the recwait test and
  CUDA C hosts include it; no emitter or device text changed), so its objects and suites cannot
  change.
