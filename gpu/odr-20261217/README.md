# Orin direct read for the record stream: measured before building (2026-12-17)

Rules and predictions before any run: `RULES-odr.md`. Question: on a board where CPU and GPU
share DRAM, would a record stream whose buffer is mapped pinned host memory, read by the CPU in
place, cost less than today's path (device memory, a scan kernel into staging, a bulk copy)?

## Result

| Measurement | Value |
|---|---|
| The layer's own kernels on the reference cell (block_sched, every record, mul_mat_vec_q, tg) | 1.91 ms of GPU time per token (scan 1.78, switch 0.13), 1.53 ms of it overlapping the application's kernels |
| GPU writes of 65,536 40-byte slots, one atomic each (as the stream) | device 0.233-0.263 ms, pinned 0.274-0.280 ms (+6% to +18%) |
| The same without the shared atomic (slot by warp) | device 0.2025 ms, pinned 0.263 ms (+30%) |
| CPU memcpy of 30 MB | pinned 3.46 ms, malloc 3.46 ms (the same) |
| CPU memcpy of 2.6 MB the GPU just wrote (pinned) | 0.286 ms (about 9 GB/s) |

nsys run (`out-nsys.txt`): one llama-bench tg128 run under nsys -t cuda, 36.5 t/s, 98,807,808
records (765,952 per token), all delivered. Microbenchmark: `wbench.cu`, `out-wbench-*.txt`.

## Predictions

- P1 (the layer's kernels under 1.5 ms per token): **not held**, 1.91 ms.
- P2 (pinned writes slower by more than 20%): **held only without the atomic** (+30%); with the
  stream's one atomic per record +6% to +18%.
- P3 (CPU reads pinned at less than half the speed): **not held**, the same speed.

## Reading

By the rule written before the runs, a direct-read option passes (scan time above 1 ms per
token, pinned writes with the atomic within 20%, CPU reads not slower). The gain is bounded:

- At most the scan and switch kernels' 1.9 ms of GPU time per token, of which 1.5 ms runs
  beside the application's kernels, so their cost to the application is less than 1.9 ms
  (not measured apart).
- Minus the slower pinned writes: 0.3 to 0.9 ns per record, 0.2 to 0.7 ms per token at
  765,952 records.
- Net on this cell: about 0.5 to 1.5 ms of the 11 ms the tool adds per token (about 2 to 5
  points of throughput), an estimate. Cells with few records (rope_norm, about 1%) gain nothing.
- Integrated GPUs only: on a discrete GPU pinned writes cross PCIe.

Nothing built. Decision (user 12-17): not built for now.
