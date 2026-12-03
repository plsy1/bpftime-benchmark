# The five maps on more applications: Rodinia, FAISS, CUTLASS (2026-12-03)

After record stream stage one (B1-B7, `gpu/rec-e2e-20261203`), the five maps of the model, as
built on bpftime `proto/map-model-70f7bc1f` at 08ff7993f, measured on eight kernels of three
more applications, by B7's method: empty-probe zero point, one operation per probe, every
thread, the drop of the application's own throughput, real kernels. Rules written before the
runs, with addenda written before each later step: `RULES-mbench.md`. Next (not here): one
unified optimization plan.

## The cells

| cell | application, run | probed kernel | share of the timed region | threads in its largest launch |
|---|---|---|---:|---:|
| `hot` | Rodinia hotspot 1024, 1,000 steps | `calculate_temp` (500 launches) | 99.8% | 1,893,376 |
| `srad1` | Rodinia srad_v2 2048 x 2048, 100 iterations | `srad_cuda_1` (100) | 38% | 4,194,304 |
| `ludi` | Rodinia lud 2048 | `lud_internal` (127, shrinking) | 73% | 4,129,024 |
| `fsel` | FAISS flat L2, 200,000 x 128-d, 1,024 queries, k 16, 16 searches | `l2SelectMinK<int, float, 32, 2, 128>` (k-selection) | 32% (cuBLAS sgemm 69% of the GPU time) | 65,536 |
| `fivf` | FAISS IVF-Flat, 1,024 lists, nprobe 32, 1,024 queries, 25 searches | `ivfInterleavedScan<CodecFloat, L2, 64, 32, 2>` | 96% | 2,097,152 |
| `csg` | CUTLASS SIMT sgemm 2048^3, 90 launches | `simt_sgemm_128x128_8x2_nn` | 99.6% | 65,536 |
| `chg` | CUTLASS tensor-op fp16 GEMM 4096^3, 80 launches | `tensorop_h16816gemm_128x128_32x3_nn` | 99% | 131,072 |
| `chc` | CUTLASS tensor-op fp16 conv fprop, N 16, 56 x 56, C = K = 128, 3 x 3, 900 launches | `tensorop_h16816fprop_optimized_128x128_32x3_nhwc` | 99.4% | 50,176 |

Each sample is one process under a fresh loader, timed by the application's own timer
(lud's stopwatch; a timer added to copies of hotspot and srad, stopping at their existing
sync; the FAISS and CUTLASS drivers written for this round, `faiss/`, `cutlass/`). 10 items
per cell, 5 samples each, two passes s1, s2, all units of a pass shuffled: 900 timed
processes run, 800 read (the first `fsel` configuration's 100 set aside, below). Census of every cell: `census/census.txt`.

## Median time of the timed region, ms (pass s1 | s2)

| item | hot | srad1 | ludi | fsel | fivf | csg | chg | chc |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| no agent (`base`) | 1721.52 \| 1723.90 | 1227.07 \| 1227.80 | 52.56 \| 52.58 | 988.04 \| 985.15 | 1039.05 \| 1038.30 | 1052.14 \| 1051.66 | 990.46 \| 977.17 | 960.89 \| 960.56 |
| empty exit probe (`empty`) | 1724.18 \| 1723.63 | 1228.79 \| 1230.56 | 52.99 \| 52.95 | 988.48 \| 986.44 | 1040.09 \| 1039.34 | 1052.66 \| 1052.00 | 984.70 \| 980.14 | 961.39 \| 962.41 |
| the same again (`empty-aa`) | 1723.28 \| 1724.26 | 1228.75 \| 1229.31 | 52.95 \| 53.06 | 987.51 \| 986.05 | 1039.52 \| 1039.64 | 1052.40 \| 1051.38 | 977.24 \| 978.19 | 962.82 \| 962.29 |
| empty entry and exit probes (`empty2`) | 1723.18 \| 1724.35 | 1230.34 \| 1230.27 | 53.35 \| 53.37 | 987.48 \| 985.42 | 1039.77 \| 1039.63 | 1052.15 \| 1052.53 | 977.38 \| 976.35 | 962.45 \| 961.35 |
| 线程本地 map(1530) | 1729.34 \| 1729.42 | 1231.73 \| 1231.87 | 59.99 \| 60.16 | 988.66 \| 986.06 | 1047.90 \| 1047.66 | 1052.32 \| 1053.02 | 982.92 \| 977.52 | 961.28 \| 963.12 |
| 求和数组(1531) | 1726.37 \| 1726.95 | 1230.17 \| 1227.45 | 60.78 \| 60.51 | 988.03 \| 986.16 | 1042.88 \| 1042.17 | 1052.55 \| 1053.14 | 987.16 \| 977.57 | 963.70 \| 965.68 |
| 每线程数组(1532) | 1739.90 \| 1739.59 | not measurable | 81.03 \| 81.30 | 1023.64 \| 1020.04 | 1047.66 \| 1047.86 | 1054.38 \| 1054.33 | 987.29 \| 979.25 | 969.46 \| 968.53 |
| 设备哈希表(1533) | 1727.28 \| 1727.44 | 1224.08 \| 1227.16 | 63.47 \| 63.53 | 988.08 \| 986.55 | 1043.22 \| 1043.25 | 1053.24 \| 1053.14 | 976.97 \| 980.52 | 965.50 \| 963.74 |
| 记录流(1534), a consumer | 1730.23 \| 1730.58 | 1233.47 \| 1235.72 | 65.92 \| 65.62 | 989.04 \| 987.03 | 1045.96 \| 1046.23 | 1053.77 \| 1053.25 | 980.83 \| 978.09 | 964.24 \| 964.34 |
| 记录流(1534), no consumer | 1729.82 \| 1729.98 | 1225.84 \| 1234.75 | 65.76 \| 65.84 | 989.10 \| 987.95 | 1045.62 \| 1045.58 | 1053.78 \| 1053.31 | 993.30 \| 984.58 | 965.26 \| 964.45 |
| resolution (A/A, samples, pass shift) | 0.06 / 0.07% | 0.20 / 0.30% | 1.10 / 0.73% | 0.21 / 0.79% | 0.10 / 0.26% | 0.13 / 0.06% | 1.17 / 1.42% | 0.33 / 0.40% |

## Drop against the zero point (s1 / s2)

The share of the item's time the probe adds, (map - zero) / map (= the throughput lost;
1530 against `empty2`, the others against `empty`). "res" = within resolution in both
passes, "±" = signs differ between passes. llama.cpp from B7 for comparison (tg
`mul_mat_vec_q`, 720,896 threads; pp RoPE-K, 524,288).

| map | hot | srad1 | ludi | fsel | fivf | csg | chg | chc | llama tg | llama pp |
|---|---|---|---|---|---|---|---|---|---|---|
| framework (`empty` vs `base`) | ± (0.15 / -0.02%) | res | res | res | 0.10 / 0.10% | res | res, ± | res | 2.01 / 1.91% | res |
| 线程本地 map(1530) | 0.36 / 0.29% | res | 11.06 / 11.29% | res | 0.78 / 0.77% | res | res | res | 2.25 / 2.14% | 0.49 / 1.31% |
| 求和数组(1531) | 0.13 / 0.19% | res, ± | 12.81 / 12.48% | res | 0.27 / 0.27% | ± | res | res | 5.02 / 4.85% | ± |
| 每线程数组(1532) | 0.90 / 0.92% | not measurable | 34.60 / 34.87% | 3.44 / 3.29% | 0.72 / 0.81% | 0.16 / 0.22% | res | 0.83 / 0.63% | 24.81 / 24.81% | 10.25 / 10.33% |
| 设备哈希表(1533) | 0.18 / 0.22% | -0.38 / -0.28% | 16.50 / 16.65% | res | 0.30 / 0.37% | 0.06 / 0.11% | res | 0.43 / 0.14% | 8.89 / 9.58% | ± |
| 记录流(1534), a consumer | 0.35 / 0.40% | 0.38 / 0.42% | 19.61 / 19.30% | res | 0.56 / 0.66% | 0.11 / 0.12% | res | res | 11.95 / 11.74% | 1.30 / 1.98% |
| 记录流(1534), no consumer | 0.33 / 0.37% | ± | 19.41 / 19.57% | res | 0.53 / 0.60% | 0.11 / 0.12% | res | 0.40 / 0.21% | 10.52 / 10.47% | ± |

Divided by the probed kernel's share of the region (a per-kernel estimate, `analysis-*.txt`):
srad1 1534 1.0-1.1%; ludi 1530 15%, 1531 17%, 1532 47-48%, 1533 23%, 1534 27%. The other
cells' shares are 96-99.8%. fsel's 1532 drop is not divided: it is about 35 ms over
4,456,448 probe calls, 7.9 ns a call (lud_internal: 0.16 ns), so probably not in the
kernel (see 3). `chg`'s 1534 rows include a delivery
difference of -1.27 / -0.66% (consumer faster than none), beyond its resolution in s1 only;
`srad1`'s 1533 is faster than the zero point in both passes (beyond resolution in s1); not
attributed.

## Record stream: what was delivered (from its status words)

| cell | attempts per run | records delivered, with a consumer | passes (DELIVERIES) | syncs in the run |
|---|---:|---:|---:|---|
| hot | 946,688,000 | 32,768 | 10 | none in the region |
| ludi | 176,865,280 | 32,768 | 6 | none |
| csg | 5,963,776 | 32,768 | 6 | warm-up and end only |
| chg | 10,616,832 | 32,768 | 6 | warm-up and end only |
| chc | 45,208,576 | 32,768 | 6 | warm-up and end only |
| srad1 | 419,430,400 | 1,212,416-1,802,240 | 42-61 | one per iteration |
| fsel | 4,456,448 | 262,144-294,912 | 363-367 | per search |
| fivf | 54,525,952 | 327,680-517,056 | 52-69 | per search |

Every identity held in every run (attempts in exactly one term; enqueued = consumed =
received). Without a consumer a run reserved 32,768-98,304 records and delivered one or two
buffers (32,768-65,536) at exit. For 1531-1533 the values' sum equals the probe's
executions (= 1534's ATTEMPTS) in every run, no failed lookup (`check_sums.txt`; srad1's
1532 sums 0, the fault).

## What this shows

1. Where a kernel's threads do much work per probe call (GEMM, convolution, a stencil, the
   IVF scan), all five maps cost under 1% of the application's time, most within or near
   the resolution: hot 0.13-0.92%, fivf 0.27-0.81%, csg at most 0.22%, chc at most 0.83%,
   chg nothing beyond its 1.2-1.4% resolution.
2. Where a thread does little (lud_internal: 16 multiply-adds per thread), the call itself
   dominates, and the order matches llama tg's: 1532 35% (tg 25%), 1534 19.5% (12%), 1533
   16.6% (9%), 1531 12.6% (5%), 1530 11.2% (2.2%). lud_internal launches 4.1 million
   threads that each live briefly; tg's mmvq does more per thread.
3. 每线程数组(1532) is the most expensive map in hot, ludi, csg and chc, tied with 1530 on
   fivf (0.72-0.81% against 0.77-0.78%), and the only one above resolution on fsel (3.4%).
   On fsel that is 7.9 ns per probe call, about 50 times lud_internal's, which points away
   from the kernel; consistent with 1532's delivery at the application's syncs (in one run
   48 ms over 38 deliveries, one snapshot launch 23 ms). Not settled.
4. 记录流(1534) delivered records during a run only in the cells whose application
   synchronizes (srad, FAISS: 0.26-1.8 million records a run, DELIVERIES 42-367). In the five
   that queue launches back to back (hot, ludi, csg, chg, chc) a run with a consumer
   delivered one buffer (32,768 records) in all, as without one; DELIVERIES 6-10 for the
   whole run (the agent's log: 3-7 passes). Why is not settled: on hot a 1531 snapshot also waited 1.6 s behind the
   queued kernels (consistent with the shared hardware queues B5 named), but on csg, chg
   and chc 1531's snapshots completed 44-50 times, each after about one kernel, while 1534
   made 3 passes, so 1534's own pass scheduling is in it too.
5. Two bpftime problems found by these applications (not fixed here; for the plan):
   - The patched module takes the trampoline's `.version 8.1`; CUTLASS's PTX (nvcc 13.2,
     `.version 9.2`) uses `used_bytes_mask` (8.3+), so ptxas refused the module and every
     CUTLASS kernel ran unpatched. Measured here through the PTX override aid with only
     the version line changed to 9.2 (`ovr/`, 21 files, each one line from its dump).
   - With `CUDA_MODULE_LOADING=EAGER` the agent handles each of the 2,992 fatbins
     libfaiss and cuBLAS load (2,332 without PTX), each written to a file and given to
     cuobjdump: about 2 minutes per process start (127 s against 3.7 s without the agent),
     MemAvailable down to 0.57-0.71 GB against 2.44 GB for the same run without the agent
     (the 1 GiB segment registered with CUDA included); FAISS's flat search then ran out of
     memory. FAISS ran with lazy loading (patching outside the timed region, checked by
     the driver's marks). Still about 72 s per `fsel` start: nvPTXCompiler compiling the
     whole patched 5.4 MB module that holds l2SelectMinK (68 s), for one probed kernel.
6. Workload findings, not bpftime's: srad reads up to 8 KB outside its arrays (first and
   last block rows); with 1532's device allocation the layout moves and the read faults
   (CUDA 700, srad exits 0 without checking). With the reads clamped (diagnosis copy,
   `rodinia/rodinia-diag`, not measured) 1532 runs and its values sum to 4,194,304 x 100.
   The cell keeps the original program; 1532 is "not measurable" there.

## Set aside

The first `fsel` configuration (FAISS scratch 256 MiB, 6 searches; passes
`out/mb-s1-20261203-063925`, `out/mb-s2-20261203-083437`, its rows in
`analysis-faiss-cutlass.txt`): every flat search fell back to cudaMalloc/cudaFree of its
distance tile (30-70 ms each), the region was mostly that, and it drifted with the board's
memory state from 5,400 to 3,600 queries/s over two hours, `base` alike. Measured again
with 1 GiB scratch (no allocation per search), passes `mb-s1-20261203-104503`,
`mb-s2-20261203-114720`.

## Not concluded here

A ranking across applications beyond the table (other kernels, other thread counts, other
shares); any rate other than every thread; per-kernel times from a profiler.

## Files

- `RULES-mbench.md`: rules, the pre-check outcomes and every change, each written before
  the runs it governs.
- Drivers and builds: `run_mb.sh` (one pass), `build_mb.sh` (probes per cell; the probes are
  B7's `pt_mo5.bpf.c` and the floors, on any kernel by name through `PT_KNAME`, a set
  added to `pt_common.h`), `timed_*.sh`, `build_rodinia*.sh`, `rodinia-timer.patch`
  (`rodinia/*_timed.cu`), `faiss/mb_faiss.cpp`, `cutlass/mb_cutlass.cu`,
  `cutlass/build_cutlass.sh`, kernel names `faiss/all_kernels.txt`, `cutlass/kernels.txt`.
- Analyses: `analyze_mb.py` -> `analysis-rodinia.txt`, `analysis-faiss-cutlass.txt`
  (`fsel` there: the set-aside configuration), `analysis-fsel.txt`; `check_sums.py` ->
  `check_sums.txt` (1531-1533 sums against the probe's executions).
- `out/`: pass logs (pre1-pre5, dump1, diag1, s1/s2 of each group); `runs/`: each run's
  meta, client and server logs (large ones gzipped), `rec.json`; the 1532 value dumps
  (`m.bin`, `per_tid.bin`) are not kept. `census/`: the census logs and `census.txt`.
