# X3: the record stream hosted by Neutrino, block_sched, and Gate G (2026-12-15)

Step X3 of `gpu/extract-plan-20261214`. Layer: bpftime 05091245a (X2 + the C libraries).
Neutrino: our working copy (open-neutrino 4a82cd2 + the baseline's four patches + `patches/`);
the stock reference is a frozen copy made before any change (`proto/neut-stock`). Rules:
`RULES-x3.md` (amendments A1-A3, each written before the runs it covers).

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

The pacing diagnosis that followed (`gpu/p-pacing-20261215`) did not reproduce these drops in
eleven runs; the user chose to time without a pacing change (A2).

## Gate G (`gate/`)

llama-bench tokens/s (median of 5), GGML_CUDA_DISABLE_GRAPHS=1, overhead against the pass's base.
Stock = the frozen baseline copy of Neutrino with block_sched; ours on bpftime = the block_sched
port on the frozen X2 build; ours on Neutrino = block_sched_stream on the patched Neutrino with
the layer's C libraries. Same stream sizes on both of ours.

| Pass | Cell | base | stock Neutrino | ours on bpftime | ours on Neutrino |
|---|---|---:|---:|---:|---:|
| ga | rope_norm tg | 61.56 | 45.98 (25.31%) | 60.96 (0.98%) | 60.99 (0.93%) |
| ga | rope_norm pp | 2,426.88 | 2,308.80 (4.87%) | 2,373.75 (2.19%) | 2,387.07 (1.64%) |
| ga | mul_mat_vec_q tg | 61.56 | 23.30 (62.15%) | 36.46 (40.77%) | 38.68 (37.16%), **invalid: 4,986,061 records dropped (1.0%)** |
| gb | rope_norm tg | 61.76 | 46.03 (25.47%) | 61.16 (0.96%) | 61.28 (0.78%) |
| gb | rope_norm pp | 2,423.64 | 2,313.95 (4.53%) | 2,379.86 (1.81%) | 2,406.80 (0.69%) |
| gb | mul_mat_vec_q tg | 61.76 | 23.34 (62.20%) | 36.55 (40.82%) | 39.05 (36.76%) |
| gc1-3 (rerun of ga's invalid item, trace on) | mul_mat_vec_q tg | 61.54 / 61.54 / 61.60 | - | - | 38.63 / 38.95 / 38.93 (37.24 / 36.71 / 36.81%) |

Resolutions (base vs base-aa): ga 0.287% tg, 0.042% pp; gb 0.216% tg, 0.210% pp. Every other
run delivered every record (ours: records = attempts, drops 0, EXIT_DELIVERY 1; stock: every
launch's file, no bad record).

| Check | Result |
|---|---|
| Leg 1, ours on Neutrino minus ours on bpftime (one-sided: 1.5 points for rope, 3 for mmvq) | **holds**: rope tg -0.04 / -0.19, rope pp -0.55 / -1.11, mmvq gb -4.06 (ga invalid; its reruns 36.7-37.2% against ga's bpftime 40.77%). Ours is cheaper on Neutrino than on bpftime: the hosts' probe frameworks differ (bpftime enters both probe functions in every thread: its no-write control costs 13.7-14.0%; Neutrino's no-write control 0.55-0.86%) |
| Leg 2, ours on Neutrino against stock Neutrino | **holds** in every cell, both passes: rope tg -24.4 / -24.7 points, rope pp -3.2 / -3.8, mmvq -25.0 / -25.4 |
| Stock reproduces the baseline round (rope tg about 26%, pp 4.1-4.5%, mmvq about 63%) | rope tg 25.3-25.5%, mmvq 62.2%: yes; rope pp 4.87% (ga) and 4.53% (gb), slightly above the baseline's 4.11-4.46% |
| Layer share on mmvq: (with - without record write) per delivered record, within 30% across hosts and of B1/B2's 8.95 ns | bpftime 11.13 / 11.20 ns, Neutrino 12.09 ns (gb; ga's 12.53 is from the invalid run): across hosts 8% apart, **holds**; against 8.95 ns: bpftime +24%, Neutrino +35%, **the Neutrino figure misses the 30% bound**. The 8.95 ns was the slope of the cost over delivered records between builds that dropped different shares (B1/B2 fit), while (with - without) is the whole cost of the write path per record; the prediction compared two different quantities |
| Every record delivered in our runs | Neutrino-hosted mmvq runs since the sync hooks: 4 of 20 dropped records (three consecutive early ones, 0.7-2.1%, and ga, 1.0%); 16 delivered every record, among them all nine traced runs (gc1-3: 2,384-2,413 passes, about 1.26 ms of work each, 6.9 ms apart). bpftime-hosted: none of its runs dropped |

**Gate G: go.** Both legs hold: the layer runs under a second host at the same or lower cost, and far
below that host's own storage. Open: the intermittent drops on Neutrino (4 of 20 runs; cause unknown, no traced run has
dropped), and the
layer-share prediction.
