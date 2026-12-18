# Why delivery passes wait behind the application's kernels (rules, 2026-12-18)

Plan `gpu/rs-plan-20261218` step 1. Written before any run.

Facts: a pass launches the switch and scan kernels (module from cuModuleLoadData) on its own
non-blocking stream of the highest priority, then polls cuStreamQuery. On hotspot (500 launches
queued without a sync) pass 2 started at +0.2 s and pass 3 only at +2.08 s.

## Microbenchmark (`dq.cu`, no instrumentation)

An application thread queues N kernels of about 3-4 ms each (a grid like calculate_temp: many
short blocks) without synchronizing; 200 ms later a second thread launches a tiny kernel on a
non-blocking stream and measures (a) how long the launch call takes, (b) launch to completion
(cuStreamSynchronize on its own stream, or polling). Variants, one change each:
- V1 baseline: application on the legacy default stream; tiny kernel's stream highest priority;
  its module loaded by cuModuleLoadData before the application starts.
- V2 application on its own (blocking) stream instead of the legacy default stream.
- V3 tiny kernel's stream at the lowest priority (does priority change anything).
- V4 tiny kernel's module loaded only at the first pass (lazy, as a module the first pass loads).
- V5 CUDA_DEVICE_MAX_CONNECTIONS=32.
- V6 application kernels long-block (few blocks, each 3 ms) instead of many short blocks.

## Read

- If (a) is long: the launch call blocks (the driver's queue); if (b) is about the remaining
  application work: the kernel waits behind it; if (b) is a few ms: the platform interleaves and
  the cause is elsewhere in the layer.
- Expectation (not a rule): with many short blocks a highest-priority stream gets in within a
  few ms (V1); then the hotspot trace points at the layer (module load, a host-side sync), checked
  next with nsys on hotspot.
