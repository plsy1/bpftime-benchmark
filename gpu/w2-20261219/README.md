# The record stream writer's reserve as acquire only (2026-12-19)

User 12-19 "开始做第二块" (after gpu/wo-20261219). Argument: gpu/wo-20261219/ARGUMENT-reserve.md.
Rules: `RULES-w2.md`, written before the change, with addenda written before the timed passes
(keep rule relaxed from 1% to 2% before any run, the four artifacts verified, the checks' scope).

## Change

gpu-maps 01402e2: the writer's reserve (W2) `atom.acq_rel.gpu.global.add.u64` ->
`atom.acquire.gpu.global.add.u64`, in `layout/recstream/recstream.cu` (the PTX all PTX hosts
use; `recstream_ptx.h` and `recstream_test_ptx.h` regenerated) and `device/gpu_maps.cuh`
(`emit_inline`, `emit_words`; CUDA C hosts). Nothing else (`gpu-maps.diff`). bpftime: submodule
1793a26 -> 01402e2 and the layout test's W2 line names the new qualifier (count still 1).

Correctness rests on the argument and on the listing of every access to the reservation word
(RULES-w2.md addendum: all strong, all .gpu scope, the switch's exchanges stay acq_rel). No test
on this board can show that a weaker order is safe; the suites below show nothing broke.

## Checks

| check | result |
|---|---|
| C1 generated PTX | only the W2 line changes: 1 line in recstream_ptx.h, 5 in recstream_test_ptx.h (FAULT1 has no add); reader modules unchanged |
| C2 gpu-maps recwait suite | all 10 cases PASS, control CAUGHT; 36-word records: overflow, slow, unpub, wwords PASS |
| C3 bpftime | 71 objects: 61 identical, the 10 record stream objects differ only in the W2 line (hash map's own acq_rel add unchanged); suites: record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 132 of 133 (the known `[ptx-failure]` case) |
| C4 NVBit machine code (`bsx_exit_gm`) | MEMBAR.ALL.GPU + ERRBAR before the reserving ATOMG gone (MEMBAR 2 -> 1); CCTL.IVALL after it stays (`sass/`) |
| C5 Neutrino | the before build's patched module carries the acq_rel add, the after build's the acquire add |

## Timing

Two passes of 3, the second reversed, before and after interleaved in each pass; clocks checked
before every unit (never changed); median of 6. Every sample delivered every record (hotspot
29,584,000; lud 5,527,040; FAISS IVF 1,703,936; generation 98,807,808), 0 dropped, 0 overflow.

NVBit block_sched (region ms; generation t/s; channel = NVBit's own):

| cell | channel | gpu-maps before | gpu-maps after | after vs before | after vs channel |
|---|---:|---:|---:|---:|---:|
| hotspot | 5,976 | 6,195 | 6,228 | +0.5% (passes -0.6, +1.3) | +4.2% |
| lud | 1,211 | 1,250 | 1,249 | -0.1% | +3.1% |
| FAISS IVF | 1,365 | 1,374 | 1,373 | -0.1% | +0.5% |
| generation (t/s) | 8.26 | 8.25 | 8.31 | +0.7% t/s (all 6 after above all 6 before) | +0.6% t/s |

Neutrino block_sched (region ms; stock = Neutrino's own storage):

| cell | stock | gpu-maps before | gpu-maps after | after vs before |
|---|---:|---:|---:|---:|
| hotspot | 2,667 | 2,094 | 2,090 | -0.2% |
| lud | 606 | 577 | 569 | -1.5% (passes -0.7, -2.3) |

## Against the rules

| | result |
|---|---|
| prediction: after 1-3% faster than before on hotspot and lud | not met: hotspot +0.5%, lud -0.1% (NVBit), within the passes' spread |
| prediction: level on FAISS IVF and generation | met (generation +0.7% t/s) |
| prediction: gap to the channel shrinks, does not close | not met: unchanged (hotspot 3.7 -> 4.2%, lud 3.2 -> 3.1%, both inside noise) |
| prediction: Neutrino after at or below before | met (-0.2%, -1.5%) |
| keep rule: C1-C5, counts, no cell more than 2% slower | met (worst: NVBit hotspot +0.5%) |

Kept by the rule as written. Decision: kept (user 12-19: "保留").

## Reading

- The barrier is gone in machine code, but removing it bought nothing measurable on the target:
  the gap to NVBit's channel on hotspot and lud did not move. The only gain consistent across
  both passes is generation (+0.7% t/s, all six samples after above all six before). Neutrino
  lud's -1.5% is inside the 1.8% spread of unchanged code and is not counted as a gain.
- The cause of the remaining gap is not named here: the same drop-mode code gave 2.6% on hotspot
  in gpu/fin-20261219 and 3.7% here. The discriminating test, if wanted: a diagnostic-only form
  of the NVBit tool's inline writer with a relaxed add (an upper bound for what the reserve's
  ordering costs), not run.
- bpftime was not timed: its 10 record stream objects carry the same one-line change.
- Keeping it means a weaker order in the public library, safe by the argument
  (`ARGUMENT-reserve.md`, copied here) and not testable on this board; and every record-tool
  number in the paper's Jetson note (gpu/fin-20261219 and earlier) was measured with the acq_rel
  reserve. The paper's design section (design.tex line 149, "an atomic add with acquire-release
  semantics") describes the old order.
