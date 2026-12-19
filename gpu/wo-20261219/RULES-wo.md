# Wait mode: the overflow call out of the writer's frame (2026-12-19)

Question: NVBit block_sched's wait-mode exit function (`bsx_exit_gmw`, `record_output_wait_words`)
is 5.8% slower than the drop-mode one (`bsx_exit_gm`) on hotspot with no record overflowing
(gpu/ww-20261219). What in the writer costs that, and can it go?

Read before any change (sass-after.txt of gpu/ww-20261219):
- `__gpu_maps_recwait_put` is already `__noinline__`; both exit functions make calls (gm 1, gmw 2).
- gm: frame 0x28, 8 STL / 8 LDL; gmw: frame 0x40 plus a 16-byte stack alignment (LOP3 on R1),
  13 STL / 12 LDL. The prologue's saves run on every record, the fast path included.
- Cause (expected): `uint64_t rec[N]` has its address taken for the call, so the record array sits
  in the writer's own frame; that frame then needs alignment and more callee-saved registers.

Change: the overflow branch (copy of the words to local memory and the call to
`__gpu_maps_recwait_put`) moves into a separate `__noinline__` function that takes the words by
value (a struct of N 64-bit words) plus ctl and from, and returns the result. The writer keeps no
array and nothing is live across that call but its result. No change to `record_output_words`,
`emit_words`, the protocol, or any PTX the hosts emit.

Checks (before timing):
- K1 gpu-maps recwait suite as before (every case PASS incl. wwords, control CAUGHT), 4- and
  36-word records.
- K2 `bsx_exit_gm` SASS identical before and after.
- K3 `bsx_exit_gmw` SASS: no stack-alignment LOP3; frame and STL count at most gm's plus 2.
- K4 bpftime not built: it does not compile device/gpu_maps.cuh (as in gpu/ww-20261219).

Timing: NVBit block_sched, gm against gmw at the same size (BSX_MIN_ENTRIES=16777216,
BSX_MAX_MB=1024, as run_supp.sh), hotspot, lud, FAISS IVF, generation; two passes of 3, the second
reversed; counts read (all delivered, overflow 0). Clocks checked before every unit.
Prediction: gmw within 2% of gm on every cell (was hot +5.8, lud +2.1, fivf +1.1, tg -3.7%).
Kept if K1-K3 hold and gmw is within 3% of gm on hotspot, lud and generation.

## Addendum after the checks (before timing)

- K1: suite as before (overflow, slow, stall, gone, partial, drop, words, wwords, ptx, unpub PASS;
  control CAUGHT); 36-word records: overflow, slow, unpub, wwords PASS.
- K2: `bsx_exit_gm` SASS identical (184 instructions).
- K3 as written NOT met by one instruction: `bsx_exit_gmw` 208 -> 200 instructions, alignment LOP3
  gone, frame 0x40 -> 0x30 (gm 0x28), STL 13 -> 11 (gm 8; gm stores R12/R13 with one STL.64), LDL
  12 -> 11 (gm 8). Registers stored in the prologue: gmw 11 (R0, R2, R11-R13, R16-R21), gm 9 (R2,
  R12-R13, R16-R21): two more (R11 and R0, the convergence-barrier copy). Timing runs anyway; the
  keep decision goes to the user if the time rule holds.
