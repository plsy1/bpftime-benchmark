# Why delivery passes wait behind the application (2026-12-18)

Plan `gpu/rs-plan-20261218` step 1. Rules `RULES-dq.md` (written before the runs).

## Answer

**A blocking `cudaMemcpy` on the legacy default stream holds every other thread's
`cuLaunchKernel` in the same context until the copy returns.** hotspot queues its 500 kernels
and then waits with one blocking `cudaMemcpy` (device to host); the delivery thread's next launch
of the switch kernel blocked for the whole copy. The scan itself is fast once it runs.

## hotspot under nsys (Neutrino block_sched on gpu-maps, `hot-nsys-summary.txt`)

| Event | Time from the first delivery kernel |
|---|---|
| hotspot's 500 `calculate_temp` | +121.2 .. +1849.1 ms |
| hotspot's `cudaMemcpy` (waits for them) | +129.3 .. +1852.1 ms |
| delivery pass 2: `cuLaunchKernel` of the switch kernel | called +200.2, returned +1852.2 (**1652 ms**) |
| its switch and scan kernels | +1852.6 .. +1862.2 ms (scan 9.6 ms) |
| later passes' launch calls | 0.04-0.10 ms each |

The pass trace (`hot-trace.txt`) agrees: pass 2 at +0.2 s, pass 3 at +2.11 s, and the stream full
in between (25.4 M records dropped).

## Microbenchmark (`dq.cu`, no instrumentation)

One thread queues 500 kernels of 3.5 ms without synchronizing; a second thread launches a tiny
kernel on its own non-blocking stream every 200 ms. All variants of the rules (application on
the legacy or its own stream, the tiny kernel's stream at the highest or lowest priority, its
module loaded early or at first use, many short or few long blocks,
`CUDA_DEVICE_MAX_CONNECTIONS=32`): launch call 0.02-0.09 ms, launch to done 0.11-0.12 ms. The
platform interleaves the kernels.

How the application waits for its 500 kernels (one run each):

| Application waits with | Second thread's launch call | Launch to done |
|---|---:|---:|
| `cudaStreamSynchronize` | 0.05 ms | 0.11 ms |
| **`cudaMemcpy` device to host (legacy stream)** | **1,545 ms** (until the copy returned) | 0.01 ms |
| `cudaDeviceSynchronize` | 0.02-0.03 ms | 0.11 ms |
| `cudaEventSynchronize` | 0.03-0.04 ms | 0.12 ms |

## What it means

- Any delivery that has to launch a kernel stalls for as long as the application sits in a
  blocking copy; NVBit and Neutrino both dropped 70% on hotspot for this reason, and any host
  would.
- The wait mode was lossless there because its overflow channel needs no CUDA call: the GPU
  writes pinned memory and the host's drainer reads it (the 12-17 design keeps the drainer free
  of CUDA calls).
- Stream priority, module loading and hardware connections are not the cause (all ruled out
  above).
- Fix candidates, for the user: a delivery that needs no launch on integrated GPUs (the
  direct-read mode measured 12-17, `gpu/odr-20261217`); or the host turning the application's
  blocking copy into an asynchronous one plus polling (changes how the application waits).
