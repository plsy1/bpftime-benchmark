# X6: the latency histogram on Neutrino (thread-local state in Neutrino's probe registers, the
# histogram in the map model's sum array) against the same tool on bpftime (2026-12-16)

Written before any timed run. User 12-16: "跑延迟直方图" (after X5's reading: 1530 has no
host-neutral code; its role, per-thread state carried from a kernel's entry to a thread's exit,
is what Neutrino's probe registers already do).

## Tools

- **bpf**: `proto/tools/bpf/lat_ropek.bpf.o` / `lat_mmvq.bpf.o` (pt_lat.bpf.c: start in the
  thread-local map 1530, the log2-ns histogram in the sum array 1531, key k*65 + log2(ns),
  k = 3 rope_norm, 2 mul_mat_vec_q), build `builds/x5f-5442de08b`, its pass libraries, module
  cache in `x6/cache`. Runner `run_lat_bpf.sh`.
- **neut**: `x6/lat_ropek.toml` / `lat_mmvq.toml` on Neutrino (`proto/neut`): start =
  `%globaltimer` in probe register NR0 at the kernel's start, every thread; at each thread's
  exit the same bucket formula (63 - clz, at least 0) and +1 into the layer's keyed sum array
  ("sumk", 260 entries, libraries of x5f). Runner `run_lat_neut.sh`.
- **base**, **base-b**: llama-bench with no agent (`run_lat_bpf.sh ... NOAG=1`).
- All with `GGML_CUDA_DISABLE_GRAPHS=1` (Neutrino does not probe graph launches).

## Cells and passes

Cells: rope_norm tg128, rope_norm pp512, mul_mat_vec_q tg128. llama-bench TinyLlama Q4_K_M,
`-r 5`. Per pass: per cell base, base-b, bpf, neut; one process per item, order shuffled per
pass. A pre-check pass at `-r 1` (counts only), then passes x1 and x2.

## Checks (all must hold)

- C1 counts (every run): the histogram's total equals threads x probed launches and is the same
  for bpf and neut at the same `-r`; bpf's "no start" bucket (k*65 + 64) is 0; neut's 273-style
  exit delivery done (exit 1).
- C2 timing (x1, x2): overhead = (base - tool) / base, tokens/s median of 5; resolution
  |base - base-b| / base per cell and pass. neut is **not more expensive than bpf** beyond
  resolution in each cell, in both passes (Gate G's leg 1 for this tool). A cell missing one pass
  gets a third pass (x3) of that cell, as X4/X5.

## Predictions (not rules)

- rope tg: bpf about 1-2%, neut below it (Gate G: neut's per-warp probes cheaper than bpftime's
  per-thread probe calls; here both per thread, neut inline).
- mmvq tg: bpf in the teens (the 4-kernel lat tool was 16.6% at R1b, mmvq its bulk), neut lower.
- Histogram shapes: same total; the low buckets may differ by a bucket or two, since each tool's
  own probe code sits inside the measured interval differently (bpftime calls a probe function at
  entry and at exit; Neutrino inlines). Observed at -r 1 on rope tg: bpf buckets 8-11, neut 6-11.
