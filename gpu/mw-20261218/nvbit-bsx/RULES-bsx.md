# block_sched on NVBit: entry and exit instrumentation only (rules, 2026-12-18)

Written after the smoke runs (single 16-token runs) and before the timed passes. Those
runs already showed the gpu-maps record stream behind NVBit's channel on mul_mat_vec_q
(about 6.1-6.5 against 8.0-8.2 t/s); that is not a fresh prediction.

## Tool

`tools/bsx` (bsx.cu, inject_funcs.cu): Neutrino's block_sched on NVBit. One call before
the kernel's first instruction (the warp's start clock and its lane count, kept in two
words per hardware warp slot: SM x 64 + %warpid) and one before each EXIT. The lanes of a
warp can leave through different EXITs (mul_mat_vec_q has 3); the group whose lanes
complete the warp's count writes the warp's one record (start u64, elapsed u32, SM u32;
16 bytes). Records per run: 13,021,184 on mul_mat_vec_q tg 16 (+1 warm-up token), the
same as bpftime's and Neutrino's block_sched cells (765,952 per token x 17).

Items (BSX_MODE; the same instrumentation points in every item):
- `base`: no tool.
- `empty`: both calls return at once (NVBit's own cost).
- `ns`: the start/count/elapsed work, no storage.
- `orig`: NVBit's channel (mem_trace's: 1 MiB, the GPU waits for the host's receive
  thread when full; lossless).
- `gm`: gpu-maps record stream, large enough for every record (BSX_MIN_ENTRIES=16777216
  BSX_MAX_MB=1024: E 8,947,848, 429 MB); lossless by size.
- `gmw`: gpu-maps record stream at its default size (E 32,768) in wait-when-full mode
  (overflow rounds of 4 MiB, wait bound 1 s); lossless by waiting.
The receiving side does the same work in orig, gm and gmw (count, elapsed sum, SM histogram).

## Cells

- `mmvq`: llama.cpp tinyllama Q4_K_M tg, graphs off, llama-bench -r 5 -p 0 -n 16,
  `_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEvPKvS2_PKi31ggml_cuda_mm_fusion_args_devicePfj5uint3jjjS7_jjjS7_jjjj`.
- `rope`: the same, -n 128, `_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib`
  (the reference kernel of the other NVBit, bpftime and Neutrino cells).

## Procedure and read

- cpu5 at 1728000 and the GPU at 1020000000 checked at each pass's start; GPU lock; leftover
  processes checked before. Two passes, pass 2 in the reverse order.
- Per item: t/s (llama-bench mean of 5) and the added ms per token against base. Storage
  cost = item minus `ns`. Resolution: one llama-bench stddev in ms per token, and the
  shift between passes.
- Valid only if every storing item delivers the full record count with 0 drops and
  the records' SM count is 8.

## Expectations (from the smoke runs)

1. `orig`, `gm`, `gmw` deliver the same record count, 0 drops.
2. mmvq: `gm` slower than `orig` beyond resolution; `gmw` slower than `gm`.
3. rope: differences within resolution or small (few warps per token).
