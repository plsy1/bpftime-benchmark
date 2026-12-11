# fivf, 1532: where S10's extra 7 ms per run comes from (diagnosis, 2026-12-11)

Written before any run of this round. User 12-11: "先查 FAISS IVF". `gpu/acc-20261211` found
fivf's `mo1532` about 7 ms per run slower on s10 than on p0 (1047.7 -> 1054.4-1054.9 ms; empty
probe unchanged), in every look. Static facts from that round's addendum 1: the probed kernel
`ivfInterleavedScan<CodecFloat, L2Distance, 64, 32, 2>` compiles to 57 registers on p0 and 64 on
s10 (offline ptxas, sm_87, -O3 = the agent's options), same slot, same memory operations.

This round fixes nothing and decides nothing about S1. It only locates the time.

## Builds and items

- p0 = `builds/p0-9cbfc34e1`, s10 = `builds/s10-92d68ce8c`, each with its own pass libraries,
  fivf exactly as in `acc-20261211` (`mb_faiss ivf 200000 1024 16 25 1024 32`, 2,097,152 threads,
  512 MiB shared memory, lazy loading).
- Items: `empty` and `mo1532` on both builds.

## Steps

1. **Dumps (untimed):** the patched PTX of `empty` on both builds (`mo1532` was dumped in
   `acc-20261211`). Offline cubins of all four (ptxas sm_87 -O3).
2. **Driver occupancy calculator** on the four cubins: registers, local bytes, blocks per SM at
   the block size nsys reports.
3. **nsys (`-t cuda`, one victim per item, two passes n1/n2, order shuffled by pass):** per item,
   the probed kernel's launches with registers per thread, grid, block and shared memory as the
   driver ran it, and its durations; all other kernels' summed duration.
   - nsys slows the run, so its durations are compared only between items of the same pass,
     never with the timed runs.
   - Valid unit: rc 0, the 1532 sum equal to 12-03's 54,525,952 attempts (mo1532), the build's
     own pass path in the client log, no patch failure, a trace with the probed kernel.

## Predictions (for honesty, not a rule)

- **P1:** the probed kernel's summed duration is 5-9 ms per run longer on `mo1532-s10` than on
  `mo1532-p0` in both passes; every other kernel's sum differs by under 1 ms; the two empties
  agree within 1 ms.
- **P2:** the driver runs the kernel with 57 (p0) and 64 (s10) registers, and the calculator gives
  the same blocks per SM for both.
- If P1 and P2 hold, the kernel itself runs slower per launch at the same occupancy: the next
  look is its SASS outside the probe (instruction mix of the main loop), still without timing.
- If P2 fails (registers or blocks per SM differ), occupancy is the cause, as on fsel (K11).

## Results of steps 1-3 (read before amendment A1)

- P1 held in place, not quite in size: the probed kernel's summed time per run is +4.0/+7.9 ms
  (p0) and +14.4/+14.6 ms (s10) over the build's empty probe (n1/n2); other kernels differ
  between the builds' `mo1532` by 0.2/1.5 ms (P1 said under 1 ms).
- P2 held: as run, 64 registers for both empties and for s10's `mo1532`, 57 for p0's; grid
  32x1024, block 64; the calculator gives 16 blocks per SM for all four.
- SASS (`cubin/`): both empties are identical; s10's `mo1532` equals the empty in the whole main
  body and adds the probe at the exit (48 instructions). p0's `mo1532` differs from the empty in
  316 places inside the main body: the helper call changed the whole kernel's register allocation
  (64 -> 57) and schedule. (Counting note, 12-11 after the runs: 316 = `diff` hunks of register-normalised SASS;
  `sass_fivf.py` counts the same comparison with `difflib` as 146 changed blocks, 145 before the exit.)

## Amendment A1 (written before its runs): gate-off variants, timed

Question: is s10 dearer because S1 made the probe itself dearer (A), or because p0's call-based
form compiled the main body differently and that body runs faster, hiding part of the probe's
cost (B)?

- **Variants** (PTX overrides keyed by the generated PTX's sha256, from `acc-20261211`'s dumps):
  `gateoff-p0` and `gateoff-s10` = the build's `mo1532` PTX with only the gate's load changed to
  read a new zero-initialised `.global .u32` (p0: `ld.global` of `__bpftime_probes_enabled`;
  s10: `ld.const` of it, both become `ld.global` of the zero word). The probe stays compiled in
  and returns at its first instruction at run time.
- **Validity of a variant (static, before timing):** its main body's SASS must equal its source
  `mo1532`'s main body (registers 57 for p0, 64 for s10). If ptxas changes either, the variant
  is not used and that is reported.
- **Runs:** fivf as `acc-20261211`, items `empty`, `empty-aa`, `mo1532`, `gateoff` on both builds,
  5 processes per item per pass, two passes g1/g2, order shuffled by pass. A valid unit: as
  `acc-20261211` plus exactly one PTX override on `gateoff` items and none on the others.
- **Reading:** medians per item and pass; resolution per build and pass = the largest of
  |empty - empty-aa| and empty's max-min. A difference counts if it exceeds the sum of the two
  resolutions in both passes.
- **Predictions:** under (B), `gateoff-p0` is faster than `empty-p0` by about 6-7 ms and
  `gateoff-s10` equals `empty-s10`; then the probe's own cost (`mo1532` - `gateoff`) is about
  the same on both builds (about 14 ms). Under (A), `gateoff-p0` equals `empty-p0` and the probe's
  own cost is about 7 ms on p0 and 14 ms on s10. A result between the two is reported as such.
- **Void first attempt (12-11 20:15):** the item list was passed from zsh as one argument (zsh does
  not split words), so the units were neither shuffled nor named per repeat (the same run and
  shared-memory name for all five repeats of an item). Stopped after 2 units; its log is
  `out-g-void-unsplit.log` and is not read. The untimed pre-check had the same defect (one unit
  per item, so only the fixed order); it is used only to check validity.
