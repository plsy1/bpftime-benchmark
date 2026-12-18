# Pre-waiting before blocking calls (rules, 2026-12-18)

Follows `gpu/dq-20261218`: a blocking `cudaMemcpy` holds other threads' `cuLaunchKernel` until it
returns. Fix candidate: the host intercepts the blocking call (at the driver level) and first
waits with a call that does not hold launches, then lets the original call run. Written before
any run.

## Microbenchmark (`pw.cu`, no instrumentation; same set-up as `dq.cu`)

The application thread queues 500 kernels of about 3.5 ms (many short blocks) without
synchronizing, then makes one call (the mode). A second thread launches a tiny kernel on its own
non-blocking highest-priority stream every 200 ms and times the launch call. Recorded per run:
the largest launch call, the time of the mode's last call alone, the application's end.

Group A, which calls hold launches (no pre-wait), application on the legacy stream:
`d2h` (cudaMemcpy to pageable), `d2h_pin` (to pinned), `h2d` (from pageable), `h2d_pin`,
`d2d`, `memset` (cudaMemset), `async_d2h` (cudaMemcpyAsync to pageable, legacy stream),
`free` (cudaFree), `malloc` (cudaMalloc), `freehost` (cudaFreeHost), `drv_d2h` (cuMemcpyDtoH
to pageable), `stream` (cudaStreamSynchronize, control).

Group B, pre-wait then the call (driver calls, as an interceptor at the driver level would make):
`pre_legacy+X` = cuStreamSynchronize(CU_STREAM_LEGACY) then X; `pre_ctx+X` = cuCtxSynchronize
then X; `pre_event+X` = cuEventRecord on CU_STREAM_LEGACY + cuEventSynchronize then X. X is
`d2h`, and any other group A call that holds launches.

Group C, application kernels on its own blocking stream (cudaStreamCreate), then a legacy
`cudaMemcpy` (which waits for blocking streams): `own_d2h`, `own_pre_legacy+d2h`,
`own_pre_ctx+d2h`, `own_pre_event+d2h`.

Two runs of every mode.

## Read

- A call holds launches if its largest probe launch call is above 100 ms in both runs.
- A pre-wait form works if in both runs: the largest probe launch call is at most 5 ms, the
  original call after it takes at most 5 ms, and the application ends within 5% of the `stream`
  control.
- A pre-wait form is only usable for an interceptor if it works in group C too (applications
  that use their own blocking streams), unless the failure is limited to a case the interceptor
  can tell apart at the call.
- Expectations (not rules): pageable and pinned copies both hold launches, d2d and memset do not;
  cudaFree holds them (implicit sync); `pre_legacy` and `pre_ctx` work in group B; in group C
  `pre_legacy` may not wait for the blocking stream (then the copy still holds launches) while
  `pre_ctx` works.
