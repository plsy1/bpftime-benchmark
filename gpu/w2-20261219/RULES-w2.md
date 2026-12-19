# The writer's reserve (W2) as acquire only (2026-12-19)

User 12-19 "开始做第二块". Argument: gpu/wo-20261219/ARGUMENT-reserve.md. Rules written before
any change.

Change: the record stream writer's reserve, `atom.acq_rel.gpu.global.add.u64` on the reservation
word, becomes `atom.acquire.gpu.global.add.u64`. Three sites in gpu-maps:
`layout/recstream/recstream.cu` (W2 of the PTX emit; regenerated into `recstream_ptx.h` and
`recstream_test_ptx.h`), `device/gpu_maps.cuh` `emit_inline` and `emit_words`. Nothing else:
W1, W3, W4, the reader kernels (the switch's exchanges stay acq_rel), the FAULT=1 control, the
wait mode's overflow path, the hash map (its own acq_rel add is a different protocol, untouched).
bpftime: the submodule moves to the new gpu-maps commit; its layout test's count of the W2
instruction is renamed to the new qualifier (count stays 1).

Checks (before timing):
- C1 Generated PTX: `recstream_ptx.h` and `recstream_test_ptx.h` differ from before only in
  `atom.acq_rel.gpu.global.add.u64` -> `atom.acquire.gpu.global.add.u64`, once per module that
  has W2 (not FAULT1, which has no atomic add); the reader modules unchanged.
- C2 gpu-maps recwait suite (words, wwords use `emit_words`): every case PASS as before, control
  CAUGHT; 4- and 36-word records.
- C3 bpftime: build-cuda rebuilt with the submodule moved; the 71 reference objects' patched PTX
  differs from before only in that one instruction (at most one line per object that writes a
  record stream, none elsewhere); the recstream layout, routing and device suites pass as before,
  controls still caught.
- C4 NVBit SASS (`bsx_exit_gm`): one MEMBAR.ALL.GPU + ERRBAR fewer before the reserving ATOMG;
  CCTL.IVALL after it stays (expected; recorded either way); nothing else changes but register
  numbering.
- C5 Neutrino: the port's patched module carries the new instruction (read from its dumped PTX).

Timing (clocks checked before every unit; two passes of 3, the second reversed; median of 6):
- NVBit block_sched: orig (NVBit's channel), gm-before, gm-after (drop mode,
  BSX_MIN_ENTRIES=16777216 BSX_MAX_MB=1024) on hotspot, lud, FAISS IVF, generation. Before and
  after are two copies of bsx.so (NVT directories), built from the gpu-maps commits before and
  after the change.
- Neutrino block_sched: stock, port-before, port-after on hotspot and lud (E=16777216; before and
  after are two copies of the gpu-maps build).
- Counts read in every sample: same as gpu/fin-20261219, nothing dropped.

Predictions: gm-after 1-3% faster than gm-before on hotspot and lud, about level on FAISS IVF and
generation; the gap to NVBit's channel on hotspot and lud shrinks but does not close (CCTL.IVALL
per record stays). Neutrino port-after at or below port-before.

Kept if C1-C5 hold, every count matches, and no cell is more than 1% slower after than before.

## Addendum before any timed run (keep rule, C5, what the checks cannot show)

- Keep rule replaced (the 1% limit is inside the noise: drop-mode lud medians with unchanged code
  were 1,251, 1,271 and 1,249 ms in the last three rounds, a 1.8% spread): kept if C1-C5 hold,
  every count matches, and no cell is more than 2% slower after than before (before and after
  interleaved in the same passes).
- C5 is read on both Neutrino variants from the runner's own pre-check runs: portB's patched
  module carries the acq_rel add, portA's the acquire add. The four artifacts were checked before
  the change: gm-w2before's libgpu_maps_emit_c.so has 2 acq_rel adds (record stream, hash map)
  and 1 acquire add (wait mode); gm-dev after the change 1 and 2. nv-before/bsx.so = wo's
  bsx-after.so (MEMBAR 2 in bsx_exit_gm), nv-after/bsx.so MEMBAR 1.
- Between bpftime's old submodule commit 1793a26 and 9dc510d only device/gpu_maps.cuh, the README
  and the recwait test changed; bpftime compiles none of them, so C3's diff carries only this
  change.
- No test on this board can show a weakened memory order is safe; passing suites are no evidence
  for it. Correctness rests on the argument (ARGUMENT-reserve.md) and on this listing of every
  access to the reservation word: W1 ld.relaxed.gpu (emit and the CUDA C hints), W2 the add, the
  switch's three atom.acq_rel.gpu exchanges, the CLAMP's atom.relaxed.gpu cas, the reader's
  ld.relaxed.gpu peek, the host's initial value written before any kernel (make_device, stream
  order). Only the FAULT controls differ (FAULT=1 relaxed load + store; reader FAULT=3 a relaxed
  store), as before. All strong, all .gpu scope.

## Checks C1-C4 (before the pre-check)

- C1 met: recstream_ptx.h differs in the one W2 line; recstream_test_ptx.h in five (BASE, FAULT2,
  FAULT3, NOHINT, STALL; FAULT1 has no add); reader modules unchanged.
- C2 met: recwait suite overflow, slow, stall, gone, partial, drop, words, wwords, ptx, unpub
  PASS, control CAUGHT; 36-word overflow, slow, unpub, wwords PASS.
- C3 met: build w2-wip (bpftime d87de86e5 + submodule 01402e2 + the layout test line); of the 71
  objects 61 identical to sc-wip, 10 (the record stream objects) differ only in
  `atom.acq_rel.gpu.global.add.u64` -> `atom.acquire...`; the hash map objects' own acq_rel add
  unchanged. Suites: record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 132 of 133
  (the known `[ptx-failure]` case). /dev/shm clean.
- C4 met: bsx_exit_gm: the MEMBAR.ALL.GPU + ERRBAR before the reserving ATOMG gone (MEMBAR 2 -> 1,
  ERRBAR 2 -> 1); CCTL.IVALL after it stays; the four `@!PT LDS` padding moved to W4's barrier;
  otherwise only branch targets and two trailing NOPs. The tool's experimental `emit_regs`
  (bsx_exit_gmr, not timed) also moved to the acquire add (it called the old function by name).

## Pre-check and C5 (before the timed passes)

- Pre-check (pass 0, one sample each): every count as gpu/fin-20261219 (hotspot 29,584,000; lud
  5,527,040; FAISS IVF 1,703,936; generation 98,807,808), 0 dropped, 0 overflow.
- C5 met: one untimed lud run per Neutrino variant with the trace kept: portB's patched module
  has the acq_rel add (1 line, no acquire add), portA's the acquire add (1 line, no acq_rel add).
