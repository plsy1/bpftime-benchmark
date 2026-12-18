# The record write for nvcc-compiled hosts: inline, the record by value (2026-12-18)

User 12-18: fix problems 2 and 3 together. NVBit's inline register variant matched its channel
(`gpu/nw-20261218`); on bpftime (a PTX host) the inline write gave nothing (`gpu/iw-20261218`), so
only gpu-maps' CUDA C device form changes. gpu-maps b55afca + eb41cef (local), bpftime submodule
e3c0aad55 (bpftime compiles neither file).

## Change (`device/gpu_maps.cuh`)

1. `record_output` and `record_output_wait` write inline (`emit_inline`: W2 acq_rel reservation,
   W3 weak stores, W4 release commit, after the caller's single hint) instead of calling the
   non-inlined `__bpftime_recstream_emit`.
2. `record_output_words<N>(base, geom, const uint64_t (&w)[N])`: the record's N words by value.
   With (1) alone NVBit block_sched stayed at 6.48-6.56 t/s: a record built in a struct and passed
   by pointer is read as 64-bit words, which keeps the struct in local memory (SASS: 24 LDL / 16
   STL). The NVBit block_sched tool now packs its two words and calls (2).

## Checks

- Wait-mode tests (`recwait-out2`): overflow, slow, stall, gone, partial, drop, ptx, unpub and the
  new `words` case (record_output_words, plain stream) PASS; with 36-word records overflow, slow,
  unpub, drop PASS; the crosser control caught.
- Control 1 (`BPFTIME_RECSTREAM_FAULT=1`: the reservation as a load and a later store) now applies
  to the inline forms; built so, overflow, drop and words all FAIL (`recwait-ctl`): records
  missing and corrupted. The protocol tests cover the shipped device code.
- SASS of the exit functions (NVBit tool, 24-register cap): channel 296 instr, 7 LDL / 7 STL;
  gpu-maps by value 184, 8 / 8; by pointer 272, 24 / 16.

## NVBit block_sched, mul_mat_vec_q generation, 16 tokens, -r 3, two passes (t/s)

37,531,648 records in every storage, 0 dropped.

| Item | Pass 1 | Pass 2 |
|---|---:|---:|
| no tool | 61.38 | 61.53 |
| start/elapsed only | 9.09 | 9.17 |
| NVBit's channel | 8.30 | 8.35 |
| **gpu-maps, record by value (the tool's default now)** | **8.25** | **8.27** |
| gpu-maps, record by pointer (inline write) | 6.40 | 6.59 |
| the earlier hand-written variant (`gmr`) | 8.26 | 8.24 |

Before the change the default was 6.45-6.52 (`gpu/nw-20261218`). The PTX hosts keep the emitter's
call; on Neutrino lud the remaining patch-time +34 ms (a larger module to compile) is unchanged.
