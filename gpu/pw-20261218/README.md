# Pre-waiting before blocking calls (2026-12-18)

Follows `gpu/dq-20261218` (a blocking `cudaMemcpy` holds other threads' `cuLaunchKernel` until it
returns). Question: if a host intercepts the blocking call and first waits with a call that does
not hold launches, does the original call still hold them? Rules `RULES-pw.md`, written before
the runs. Microbenchmark `pw.cu`, no instrumentation; `run.sh`; raw lines `A.txt`..`D.txt`.

Set-up as `dq.cu`: the application thread queues 500 kernels of about 3.5 ms (1.74 s of work)
without synchronizing, then makes the call; a second thread launches a tiny kernel on its own
non-blocking highest-priority stream every 200 ms. Two runs of every mode.

## Answer

**Yes: waiting first, then making the original call, removes the hold in every case tested.**
The right wait depends on the call:

| Call | Wait first with | Holds launches without it | With it: largest launch call | Original call then takes |
|---|---|---:|---:|---:|
| synchronous copies (`cudaMemcpy` any direction, pageable or pinned, `cuMemcpyDtoH`) | the legacy stream (`cuStreamSynchronize(CU_STREAM_LEGACY)`) | 1,530-1,549 ms | 0.03-0.06 ms | 0.12-0.71 ms |
| `cudaMemcpyAsync` to pageable memory | the stream the call names | 1,533-1,548 ms | 0.03-0.04 ms | 0.61-0.70 ms |
| `cudaFree`, `cudaFreeHost` | the whole context (`cuCtxSynchronize`) | 1,531-1,548 ms | 0.03-0.06 ms | 0.03-0.07 ms |

The application ends at 1,728-1,749 ms with any of these, the control (`cudaStreamSynchronize`)
at 1,731-1,746 ms: the pre-wait costs nothing measurable.

## Which calls hold launches (group A, application on the legacy stream)

| Holds (both runs, 1,541-1,549 ms) | Does not (0.03-0.06 ms) |
|---|---|
| `cudaMemcpy` device to host (pageable, pinned), host to device (pageable, pinned); `cudaMemcpyAsync` to pageable memory; `cuMemcpyDtoH`; `cudaFree`; `cudaFreeHost` | `cudaMemcpy` device to device; `cudaMemset`; `cudaMalloc`; `cudaStreamSynchronize` |

## Pre-waits (groups B, C and the added case)

- Group B (legacy stream): all three pre-waits (legacy stream, context, an event recorded on the
  legacy stream) work before all eight holding calls, both runs (largest launch call 0.03-0.06
  ms, the call after it 0.03-0.70 ms).
- Group C (application kernels on its own blocking stream, then a legacy call): all three work
  before `cudaMemcpy` both ways and `cudaFree`. Against the expectation in the rules, waiting on
  the legacy stream also waits for the blocking stream's work.
- Added after group C (not in the rules): application kernels on a **non-blocking** stream.
  - `cudaMemcpyAsync` to pageable memory on that stream holds launches (1,533 ms); waiting on
    the legacy stream first does **not** help (1,539-1,541 ms); waiting on the call's own
    stream does (0.03 ms).
  - `cudaFree` holds them (1,532-1,543 ms); the legacy stream does not help (1,532-1,533 ms);
    the context or the application's stream does (0.03-0.04 ms).
  - A legacy `cudaMemcpy` does not wait for a non-blocking stream at all (returns in 3 ms), so
    it does not hold launches.

By the rules, every pre-wait form that is used per call (copy: its stream, the legacy stream for
the synchronous API; free: the context) works in all groups, so it is usable for an interceptor:
the call itself says which wait applies.

## Not tested

`cudaMemcpy2D/3D`, `cudaMemcpyToSymbol/FromSymbol`, peer copies, `cudaHostRegister/Unregister`,
`cudaMallocHost`, the per-thread default stream (`--default-stream per-thread`), and libraries
that call the driver directly (cuBLAS). An interceptor at the driver level sees them all as
`cuMemcpy*`/`cuMemFree*`/`cuMemFreeHost` calls; the list to intercept comes from the driver API,
checked with this microbenchmark before it is relied on.
