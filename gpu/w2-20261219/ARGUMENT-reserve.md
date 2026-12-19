# The writer's reserve (W2) as acquire only, not acquire-release (2026-12-19; built and measured in gpu/w2-20261219)

Question: the record stream's writer reserves a slot with `atom.acq_rel.gpu.global.add.u64` on the
reservation word (W2). On sm_87 this is MEMBAR.ALL.GPU + ERRBAR + ATOMG + CCTL.IVALL (SASS of
NVBit block_sched's `bsx_exit_gm`). The commit (W4, `st.release`) adds a second MEMBAR.ALL.GPU +
ERRBAR. NVBit's own channel pushes with a relaxed add and one release add: one MEMBAR, no CCTL.
NVBit block_sched is 2.6-3.6% slower with gpu-maps than with NVBit's channel on hotspot and lud
(gpu/ng-20261219), and the write itself is the larger part of that. Can W2 drop its release half?

## What W2's two halves are for

- Acquire half: needed. The reuse chain (rec-design-20261129 DESIGN.md "The reuse chain", SPEC
  5.3): writer X's stores, X's release (W4), the scan's acquire of the commit word and its take,
  the end of the scan kernel and stream order, the switch kernel's `atom.acq_rel` exchange that
  offers the buffer again, **writer Y's acquiring add**, Y's stores. Without the acquire, Y's weak
  stores into a reused slot are not ordered after the previous lap's scan loads of that slot (a
  data race under the PTX memory model). The chain names only the acquire half of Y's add.
- Release half: nothing reads through it.
  - The only readers of the reservation word are the switch kernel's exchange (seal, close), the
    CLAMP compare-and-swap and other writers' W1/W2. They use COUNT, LAP, CLOSED, BUF: values of
    the word itself, which the RMW's atomicity gives without any release.
  - A writer's record is published by its own W4 (`st.release` of the commit word), acquired by the
    scan. Nothing a writer stores before W2 is read by anyone relying on W2.
  - The counters F1/F2 are `red.relaxed` and are read only after kernels end.
  - A release sequence headed by the switch's exchange continues through every later atomic RMW on
    the word whatever its qualifier: observation order (PTX ISA 9.2 text shipped with CUDA 13.2.2, 8.9.2:
    "For some atomic operation Z, W precedes Z and Z precedes R in observation order") puts no
    condition on Z. Each writer's acquire add still synchronizes with the exchange (8.9.4: a release
    pattern synchronizes with an acquire pattern if a write in X precedes a read in Y in
    observation order and both ends are morally strong: the exchange and an `atom.acquire.gpu` on
    the same 64-bit word are).

## Proposed change

W2 becomes `atom.acquire.gpu.global.add.u64`. Nothing else changes: W1 (relaxed hint), W3 (weak
stores), W4 (`st.release`), the reader kernels, the wait mode's overflow path (its HEAD add is
already `atom.acquire.gpu`).

Where the text is: `layout/recstream/recstream.cu` (the device text all three hosts use:
bpftime's and Neutrino's PTX, regenerated into `recstream_ptx.h`) and `device/gpu_maps.cuh`
(`emit_words`, NVBit and other CUDA C hosts). The FAULT=1 control (relaxed load + store) stays.

## Expected gain and how it would be checked

- SASS: one MEMBAR.ALL.GPU + ERRBAR fewer per record; CCTL.IVALL stays.
- Checks: gpu-maps suites (record stream and wait mode, the controls still caught), bpftime's 71
  reference objects (their patched PTX changes only in this one instruction), the stress tests
  that cover the reuse chain (stall between W2 and W4, a lane that never commits), counts on the
  timed cells.
- Timing: NVBit block_sched channel vs gm (hotspot, lud, FAISS IVF, generation), Neutrino
  block_sched own storage vs gpu-maps (hotspot, lud), two passes of 3.
- What it cannot close: CCTL.IVALL (L1 invalidation) per record stays; the channel has none. If
  that is most of the gap, gm stays slower than the channel on hotspot and lud.

- Acquire patterns (8.8) also allow `atom.relaxed [M]; fence.acquire`: no cheaper here, since the
  acquire has to run on every reservation (in steady state every slot is a reused one).
