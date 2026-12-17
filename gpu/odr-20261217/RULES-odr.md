# Orin direct read: is it worth a record-stream mode where the CPU reads the buffer itself? (12-17)

Diagnostic only, written before any run; nothing is kept or reverted on it.

Question: on a board where CPU and GPU share DRAM (Orin), would a record stream whose
buffer lives in mapped pinned host memory, read by the CPU in place (no scan kernel, no
staging copy), cost less than today's (device memory, scan kernel into staging, bulk copy)?

## Measurements

1. Scan kernel's GPU time (nsys -t cuda, one run, untimed for throughput): block_sched with
   every record on mul_mat_vec_q, llama.cpp tg128 -r 1, graphs off, build gm2-wip (bpftime
   f249f582e). Sum of the layer's own kernels' durations per token, and whether they overlap
   the application's kernels.
2. Microbenchmark (standalone CUDA, no bpftime): 2048 blocks x 128 threads, each warp's first
   lane reserves a slot with one atomic on one counter and writes a 40-byte slot (five 8-byte
   stores), 8 times per warp per launch (65,536 records per launch, about the per-launch count
   of the reference cell's scale), into (a) cuMemAlloc device memory, (b) cuMemHostAlloc
   mapped pinned memory. Kernel time by CUDA events, median of 50 launches after 5 warm-up.
   Then CPU memcpy of 30 MB out of (b) and out of malloc'd memory, median of 20.

## Predictions

- P1: the layer's kernels take under 1.5 ms of GPU time per token on the reference cell.
- P2: writes into mapped pinned memory are slower than into device memory by more than 20%.
- P3: the CPU copies from pinned memory at less than half the speed of malloc'd memory.

## Decision rule for a follow-up build (the user decides)

Worth building as an option only if P1's measured time is above 1 ms per token AND the
microbenchmark shows pinned writes within 20% of device writes AND the CPU read from pinned is
not slower than today's two copies. Otherwise report and stop.
