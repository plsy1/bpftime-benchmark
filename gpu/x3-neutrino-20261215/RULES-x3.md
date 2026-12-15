# X3: the record stream hosted by Neutrino, block_sched (2026-12-15)

Plan gpu/extract-plan-20261214, step X3 and Gate G. Written before any code of this step is built
and before any run. Layer: bpftime proto/map-model-70f7bc1f at d437edfb1 (X2 kept) plus this step.
Neutrino: our working copy proto/neut (open-neutrino 4a82cd2 + the four patches of the baseline).

## What is built

Layer side (bpftime tree, gpu_maps/):
- `capi/`: a C library (`libgpu_maps.so`) for hosts that are not bpftime: open a record stream
  (area in the host's memory, formatted as bpftime's map object does, then the device block and
  the delivery through `deliver/`), its device block address and packed info, the batch poll,
  status words, the record-output emitter and the device functions' PTX (`RECSTREAM_PTX`).
  New code only around the moved parts (the area's formatting repeats the bpftime constructor's
  steps); `store/` and `deliver/` unchanged.
Neutrino side (patch series, diffs kept in results):
- language: a map type "stream" (`@Map(level="warp", type="stream", size=16)`), saved like an
  array map in the probe source.
- patcher: a stream map adds no kernel parameter and no per-launch buffer; its SAVE stores the
  fields into an 8-aligned `.local` buffer and splices the layer's record output (through the C
  library, ctypes) with the descriptor the shim passed (environment); the device functions go
  once before the module's first function; for a warp-level probe only the leader runs it
  (a branch around the block, since the emitted text has labels and a call).
- shim: when the probes declare a stream map, the stream is opened once, at the first launch that
  needs a patch (a context is current), before the patcher is forked; the host interface: log to
  Neutrino's event log, own launches through the real driver's cuLaunchKernel, at-exit = atexit;
  no sync listener (deliveries follow the period only; Neutrino has no sync hooks, recorded as a
  difference from bpftime); a probed kernel without parameter maps launches directly (no events,
  allocation, sync, copy or file); a reader thread drains the stream into a raw record file and a
  final drain at exit (registered before the stream is opened, so it runs after the layer's exit
  delivery). Unprobed kernels skip the per-launch events too.

## Checks (any miss: not kept, cause found first)

- R1 records, llama-bench with GGML_CUDA_DISABLE_GRAPHS=1 (as the baseline), one run each:
  rope_norm tg128 and pp512, mul_mat_vec_q tg128. Every launch of the probed kernel probed (the
  patcher's log), records = warps x launches (rope tg 90,816 / pp 720,896 per process for 5
  repetitions as the baseline's counts; mmvq attempts = enqueued, drops 0), every record decoded
  with start > 0, 0 < elapsed < 10^7, SM < 8.
- R2 the layer still builds without bpftime includes (CMake include lines), and bpftime's 71
  objects' PTX is byte-identical to X0's (the C library touches no bpftime path).
- Gate G timed, two passes, llama-bench REPS 5, order shuffled per pass: base, base-aa, stock
  Neutrino block_sched, ours on bpftime (frozen X2 fixed build, the b2 round's port and stream
  sizes), ours on Neutrino (same stream sizes), for rope tg, rope pp, mmvq tg.
  Leg 1 (the claim: the layer carries its cost to another host): ours on Neutrino within the
  predicted margin of ours on bpftime in both passes. Leg 2: ours on Neutrino cheaper than stock
  Neutrino in every cell in both passes. Every record delivered in our runs. Go if both legs hold.

## Predictions (before any run)

- R1, R2 hold.
- Per-record cost the same as on bpftime (the same emitted text and device functions; a few more
  stores into the .local buffer per record on Neutrino). Per launch: Neutrino's fast path (hash
  lookup) against bpftime's launch hook, both about a microsecond or less. Neutrino's entry probe
  keeps the start time in a register where bpftime's port uses the thread-local map, and its
  warp buffer setup (two divisions) runs per warp leader at kernel start.
- So ours on Neutrino (overhead against base, tokens/s): rope tg 0.2-2%, rope pp 1-3.5%,
  mmvq tg 38-45%; leg 1 margin: within 1.5 points of ours on bpftime for rope, within 3 points for
  mmvq. Stock Neutrino as the baseline round: about 26%, 4-4.5%, 63%.

## Amendment A1 (after review, before any build or run)

- Two C libraries: `libgpu_maps_emit_c.so` (emitter and device PTX text; no CUDA; the forked
  Python patcher loads it with ctypes) and `libgpu_maps_stream_c.so` (open, poll, status; CUDA).
- Before writing the shim: in a real Neutrino run, find where the layer's driver calls bind
  (`LD_DEBUG=bindings` or dladdr on one symbol); every layer CUDA call must reach the real driver
  (the reader module must not go through Neutrino's module-load hook).
- The descriptor (base, packed) goes to the patcher in a file in the kernel directory's parent
  (`gpumaps.desc`), written before the first fork; no setenv.
- Each exit-probe site (one per `ret;`) gets its own sequence number for the emitted labels.
- The reader's at-exit drain checks the pid it was registered in (a fork child that fails exec
  runs atexit handlers).
- Reader in timed runs: counts records only, polls every 10 ms (as bpftime's loader,
  PT_DRAIN_US=10000); raw records only in the untimed rope check (R1). At exit it records
  attempts, enqueued, its own count and EXIT_DELIVERY.
- Stock Neutrino: a frozen copy of the baseline's working copy (`proto/neut-stock`, made before any
  change; its own build and venv); a pass counts only if the stock cells reproduce the baseline
  round within its spread (rope tg about 26%, rope pp 4.1-4.5%, mmvq tg about 63%).
- R1 counts are per repetition count: 90,816 (rope tg) and 720,896 (rope pp) are the
  one-repetition figures; with REPS 5 the timed runs carry 451,264 and 2,162,688 (as the b2 round,
  whose rope pp figure was 2,162,688 for REPS 5 + warm-up runs as llama-bench makes them).
  Each cell's E is logged on both hosts and must be equal.
- R3 before timing: registers and blocks per SM of the three patched kernels on both hosts
  (bpftime: the agent's register-cap log; Neutrino: ptxas --verbose of probed.ptx plus the driver's
  occupancy calculator). A difference in blocks per SM is reported next to leg 1.
- Leg 1 is one-sided: ours on Neutrino is not slower than ours on bpftime by more than the margin
  (rope 1.5 points, mmvq 3 points); being cheaper passes (the two hosts' probe frameworks differ:
  bpftime enters both probe functions in every thread, Neutrino predicates on the warp leader).
  The layer's own share is tested directly: each host also runs a control with the same probes
  minus the record write (bpftime: the port without bpf_perf_event_output; Neutrino: block_sched
  without SAVE); (with - without) / delivered records, on mmvq tg, within 30% of each other and of
  the 8.95 ns from the B1/B2 fit. Rope cells only show the absence of a fixed per-launch cost.
- Tie-break: a cell that misses in one pass only gets a third pass of that cell, which decides.
