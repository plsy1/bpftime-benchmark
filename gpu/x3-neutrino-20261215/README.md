# X3: the record stream hosted by Neutrino, block_sched (2026-12-15, in progress)

Step X3 of `gpu/extract-plan-20261214`. Layer: bpftime 05091245a (X2 + the C libraries).
Neutrino: our working copy (open-neutrino 4a82cd2 + the baseline's four patches + `patches/`);
the stock reference is a frozen copy made before any change (`proto/neut-stock`). Rules:
`RULES-x3.md` (with amendment A1), written before the build and the runs. Untimed so far; Gate G
not run.

## What was built

- Layer: `gpu_maps/capi/` (`libgpu_maps_emit_c.so`: emitter and device PTX, no CUDA;
  `libgpu_maps_stream_c.so`: a record stream in the host's process, its block, delivery, poll,
  status, host setter).
- Neutrino (`patches/x3-patcher.diff`, `patches/x3-shim.diff`, `patches/block_sched_stream.py`):
  a map type "stream"; the patcher lowers SAVE on it to an 8-aligned `.local` record and the
  layer's record output (ctypes), adds no kernel parameter, puts the layer's device functions
  before the module's first function; the shim opens the stream once (before the first patcher
  fork, descriptor file `gpumaps.desc`), runs a reader thread and a pid-guarded exit drain,
  launches kernels that need no per-launch buffer directly (no events, allocation, sync, copy or
  file; unprobed kernels too), and counts the application's synchronizations for the layer
  (cuStreamSynchronize in both forms, cuCtxSynchronize in its void or v2 form, cuEventSynchronize,
  through the shim's cuGetProcAddress hook, since CUDA 13 cudart resolves every entry point there).

## Findings so far

| Item | Result |
|---|---|
| Driver binding of the stream library in a Neutrino process (`bind.c`, `LD_DEBUG=bindings`) | loaded plainly, its CUDA calls bind to Neutrino's shim (its soname is libcuda.so.1); loaded with `RTLD_DEEPBIND` (as the shim now does) all 24 bind to the real driver |
| First patch attempt | ptxas refused the module: the patcher appended a parameter comma even with no parameter added; fixed (comma only when a parameter is added) |
| R1 rope_norm tg128, 1 repetition | 90,816 records (as on bpftime), attempts = enqueued = consumed = 90,816, drops 0, EXIT_DELIVERY 1; all decoded in range (SM 0-7, elapsed up to 4,787 cycles) |
| R1 rope_norm pp512, 1 repetition | 720,896 records, all equal, drops 0, EXIT_DELIVERY 1; decoded in range |
| R1 mul_mat_vec_q tg128, 1 repetition, E = 8,947,848 | attempts 98,807,808 as on bpftime. Without the sync hooks: 43 passes, 3.4% dropped. With them, reader polling every 10 ms, three runs: 83 / 83 / 82 passes, 0.83% / 2.1% / 0.70% dropped. Reader polling every 1 ms: 154 passes, 0 dropped; every 100 ms: 496 passes, 0 dropped. On bpftime (same layer, frozen X2 build): 572-583 passes and 0 dropped in every run so far |

Per-thread CPU (`out/s2-*.txt`, `thr2.py`): the delivery thread spends about the same CPU per
record on both hosts (about 0.55 s for the run's 98.8 M records), but on bpftime in about 570
passes of about 1 ms and on Neutrino in about 80 passes of about 14 ms. The pass guard (no pass
sooner than 4 x the last pass's work, measured in wall-clock time) feeds back: a large pass waits
longer, so the next one is larger, until a buffer fills and records are dropped. Which regime a
run falls into varies from run to run on Neutrino and has not been explained; the guard is plan
step P (D4: its own step).

R1 therefore does not hold for mul_mat_vec_q yet.
