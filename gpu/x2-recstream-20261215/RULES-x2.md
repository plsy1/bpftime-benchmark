# X2: the record stream's CPU side and delivery behind the host interface (2026-12-15)

Plan gpu/extract-plan-20261214, step X2. Written before the code is built and before any run.
Code: bpftime proto/map-model-70f7bc1f, X1 (88edf5788) plus this step. Reference: B2
(builds/b2-ab730e285) and X0 (gpu/x0-golden-20261214).

## What moves (1534 only)

- `gpu_maps/host/gpu_maps_host.h`: a C-callable host interface (a struct of function pointers and
  a context), derived from what the 1534 code calls: log (preformatted line with file and line),
  consumer wake-up, the layer's own launches (host passes them straight through: S10), a bracket
  around the layer's own synchronous CUDA calls, the application's sync count and a listener,
  at-exit registration. Defaults when no host is set: no log, no wake-up, cuLaunchKernel, no
  bracket, sync count 0, no listener, atexit.
- `gpu_maps/store/`: the area's word layout and every operation on it (status words, claims,
  queue positions, write_entry, batch poll), as a view over the area's words (the area lives in
  the shared segment, which may map at different addresses per process: no stored pointer). Its
  own batch struct (layout asserted equal to `bpftime_gpu_stream_batch` in the adapter).
- `gpu_maps/deliver/`: the agent (blocks, switch, scan, consume B2, schedule, exit), keyed by
  the area's address in this process and its generation.
- Stays in bpftime: `nv_gpu_record_stream_map_impl` (the segment buffer, the alignment pad, the
  env-read geometry, `elem_lookup` with `percpu_userspace_buffer`, the bpf_map_type assert, the
  per-record shim `poll_records` and its warnings) and `recstream_agent::` as forwarders; the host
  installation (spdlog sink with the layer's file and line, `notify_perf_event_consumers`,
  `probed_launch_activity::agent_launch`, `agent_sync_scope`, `app_sync_count`,
  `set_record_sync_listener`, `atexit`). Public methods keep their names, so map_handler, the
  poll entry points and the tests do not change.

The moved bodies stay textually unchanged except their call targets (map object -> view; the
five bpftime calls -> host calls; SPDLOG_* -> the layer's log macro with the same format string).
The 4x guard, `due_ns`, the chunk size and the room rule are untouched (plan D4).

## Checks (each must hold; any miss: not kept)

- C1 moved-lines diff: the old and new bodies differ only in the call targets listed above
  (a script compares them after normalizing those names).
- C2 flags: the new targets compile with the runtime target's optimization (-O2 -g -fPIC,
  gnu++20; no LTO either way); the layer's state (`state()`) exists once per process; a frozen
  build is still the five files.
- C3 PTX: the 71 objects byte-identical to X0's B2 dump.
- C4 suites: record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 127/128 with only
  `[ptx-failure]`; the B2-style reference test of enqueue_slots passes.
- C5 status words and records: the three X0 cells (tg:port-ropek, pp:port-ropek, tg:port-mmvq,
  one run each) give the same deterministic status words as X0 (ATTEMPTS, RESERVED, ENQUEUED,
  CONSUMED, every DROP_*, EXIT_DELIVERY, STATE) and the same record counts; rope records decode
  with X0's field ranges. Log lines grep'd by the runners ("passes, ... records enqueued") keep
  their text.
- C6 timed: block_sched port, tg:port-ropek, pp:port-ropek, tg:port-mmvq (stream sizes as the b2
  round: the baseline's for rope, the cap for mmvq), X2 against the frozen B2 in the same pass,
  two passes, order shuffled per pass. A cell fails if X2 is slower than B2 beyond resolution in
  both passes; slower in one pass only triggers a third pass of that cell, which decides; faster
  never fails. Resolution as the b2 round (base against base-aa in the pass).

## Predictions

C1-C5 hold. C6: no cell differs beyond resolution (the hot paths, consume and enqueue_slots, are
the same code with the same flags; the host calls add an indirect call per pass, not per record).
