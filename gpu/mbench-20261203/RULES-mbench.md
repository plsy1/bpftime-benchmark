# The five maps on more applications (rules, 2026-12-03)

User 12-02 / 12-03 ("开测"): after record stream stage one (B1-B7), measure the five maps of the
model on more benchmarks, CUTLASS, FAISS and Rodinia, 2-3 kernels each; then one unified
optimization plan (not here). Same method as the five-map table of B7
(`gpu/rec-e2e-20261203`, part 2): empty-probe zero point, one operation per probe, every
thread, throughput drop, real kernels. Build: `bpftime-proto-70f7/build-cuda` at 08ff7993f.
Written before any timed run; the cells of FAISS and CUTLASS are an addendum written before
their pre-checks.

## Probes and items

- Probes: `../srec/pt_mo5.bpf.c` unchanged (1530 store then load in the thread-local area, entry
  and exit probes; 1531 add to key 0; 1532 add to the thread's own key 0; 1533 look up a
  prefilled key and add; 1534 write one 8-B record), and the floors `../tools/pt_empty.bpf.c`
  (exit only: `empty`; entry and exit: `empty2`), on one kernel per cell, named by its mangled
  name (`PT_KNAME`, a set added to `pt_common.h`; the other sets unchanged). `build_mb.sh`.
- Items per cell: `base` (no agent), `empty`, `empty-aa`, `empty2`, `mo1530`, `mo1531`,
  `mo1532`, `mo1533` (`PT_PREFILL=m:1`), `mo1534` (pt_loader_srec consuming with the batch poll
  during the run), `mo1534-absent` (no consumer during the run; drained at exit).
- `BPFTIME_MAP_GPU_THREAD_COUNT` per cell = the largest launch of the probed kernel (grid x
  block, from the census), so that every thread of every launch has its own 1532 slot.
- One sample = one victim process under a fresh loader (`../rec/run_rec1.sh` via
  `run_mb.sh`), `CUDA_MODULE_LOADING=EAGER` (module loading and PTX patching before the timed
  region), the victim's own timer. 5 samples per item; all (item, sample) units of a pass
  shuffled together. Two passes s1, s2.

## Cells: Rodinia (yuhc/gpu-rodinia 9c10d3e, built SASS sm_87 + PTX compute_87)

Census (nsys, plain, the sizes below; `census/`):

| cell | program, input | probed kernel | its share of the timed region | largest launch (threads) | region |
|---|---|---|---|---|---|
| `hot` | hotspot 1024, pyramid 2, 1000 steps (generated temp/power files) | `calculate_temp` (500 launches) | 99.8% | 1,893,376 | about 1,710 ms |
| `srad1` | srad_v2 2048 x 2048, 100 iterations | `srad_cuda_1` (100) | 38% (srad_cuda_2 21%, copies 33%, the rest the CPU's reduction) | 4,194,304 | about 1,250 ms |
| `ludi` | lud `-s 2048` | `lud_internal` (127, shrinking grid) | 73% | 4,129,024 | about 53 ms |

Timers: lud's own stopwatch (`Time consumed(ms)`, closed by the device-to-host copy). hotspot
and srad_v2 print none: a copy of each (`rodinia-timed/`, `rodinia-timer.patch`) prints
`Region-ms` from `gettimeofday` at the start of the compute region to just after the
program's own closing sync (hotspot: the device-to-host copy; srad: its
`cudaThreadSynchronize`); no sync or other code added. Not used: pathfinder (the region is
15 ms), needle and lud's `-DTIMING` timers (no sync before they stop), backprop (one launch),
gaussian (does not build on CUDA 13).

## Read

- Per item the median of its 5 samples (ms); the drop of each map item against `empty`
  (1530 against `empty2`) in % of time: (map - zero) / map, i.e. throughput lost; the
  framework (`empty`, `empty2` against `base`); A/A `empty` against `empty-aa`.
- Resolution per cell: the larger of the A/A difference, the max-min of `empty`'s samples
  relative to its median, and the pass shift of `empty`. A drop below it is reported as
  "within resolution"; signs that differ between passes are reported as such.
- The drop is diluted by what the region spends outside the probed kernel (the census share);
  reported as measured, and also divided by the share as "per kernel time" (labelled so).
- 1534 per run (status words): attempts, kept fraction, records delivered, passes,
  SYNCS_COVERED, HELD_PASSES; and `mo1534` against `mo1534-absent` (delivery's part).

## Validity

rc 0 for loader and victim, the timer printed, the patched image loaded with the probe
(client log), no "outside" warning (a thread beyond the 1532 slots); 1534 as B7's part 2
(routing line: one emit call, nothing left; attempts = RESERVED + DROP_* with OPEN 0; with a
consumer ENQUEUED = CONSUMED = records received; FAULTS, UNACCOUNTED_MAX, READER_STATE 0).
An invalid sample is reported and left out; an item with fewer than 3 valid samples is not
read.

Board as B7: cpu5 at 1,728,000 kHz, GPU 1,020 MHz, EMC unchanged during a pass, apt idle,
MemAvailable minus 1,024 MiB at least 1,024 MiB, the GPU lock held, every run bounded; no
build or other CPU-heavy work during a timed pass.

## Pre-check

Each item once per cell, untimed (`PRE=1`, pass `pre1`), before the timed passes: validity as
above, and `empty` against `base` a percentage, not an offset.

## Pre-check outcome, Rodinia (pass pre1, before the timed passes were started)

- 26 of 27 units valid (rc 0, timer printed, the probe patched in, 1534's identities held,
  no error line in the client log). The FAISS build ran during pre1 (untimed, so the times
  are not read).
- Invalid: `srad1:mo1532`. The kernel faulted (`cuLibraryGetGlobal ... 700`, illegal address;
  the region ended after 108 ms, srad checks no CUDA error and exited 0). Cause, the
  workload: srad's kernels read their neighbours outside the arrays (`J_cuda[index_n]` with
  index_n = -cols + ... in the first block row, `index_s`/`index_e` up to cols past the end
  in the last; the values are overwritten afterwards); natively memory happens to be mapped
  there; with 1532's device allocation (32 MiB) the layout moves and the read faults. Check
  (pass diag1, a diagnosis-only copy `rodinia-diag/srad`, the six neighbour reads clamped
  into the array, not measured): 1532 runs, its values sum to 419,430,400 = 4,194,304
  threads x 100 launches, no error. As the standing rule (no target-app rewrites), the cell
  keeps the original program; `srad1:mo1532` is reported as not measurable, with this cause.
  Its units still run in the timed passes (their samples are reported, not read).
- Validity adds: no `[error]` line in the client log (the driver prints them).
- Seen, not read until the passes: on `hot` (500 back-to-back launches, no sync for 1.7 s)
  1534 with a consumer delivered one buffer (32,768 records) in 10 passes of 946 million
  attempts; on `srad1` (a sync every iteration) 1,343,488 in 48.

## Rodinia timed passes (s1, s2): done before this addendum

All 300 units ran; every sample valid but `srad1:mo1532` (10 of 10, the fault above). Read in
`analysis-rodinia.txt`.

## Addendum: the FAISS and CUTLASS cells (written before their pre-checks)

Programs (both drivers written for this round; method as above, read the same way):

- FAISS e1b4bdc, `libfaiss.so` built with GPU support for sm_87 (PTX embedded, checked),
  `faiss/mb_faiss.cpp`: random vectors (d = 128, seed 1534), the index built untimed, a
  warm-up search, then ITERS searches of NQ queries for K = 16 neighbours timed together
  (`search()` returns results to the host: the region ends synchronized). FAISS's scratch
  memory is set to 256 MiB and its pinned memory to 64 MiB: with the defaults the process
  was OOM-killed on the board (CPU and GPU share its 7.4 GB). This changes how FAISS tiles
  a flat search (more, smaller distance GEMMs), so the flat cell's kernel mix is this
  setting's.
- CUTLASS 0383f97 headers, `cutlass/mb_cutlass.cu`: the three device kernels whose profiler
  names are `cutlass_simt_sgemm_128x128_8x2_nn_align1`,
  `cutlass_tensorop_h16816gemm_128x128_32x3_nn_align8` and
  `cutlass_tensorop_h16816fprop_optimized_128x128_32x3_nhwc_align8`, instantiated with the
  same template parameters; operands filled on the device, a warm-up launch, ITERS launches
  timed together and closed by `cudaDeviceSynchronize`. The CUTLASS profiler itself was
  configured with exactly these three kernels but does not build on the board (its
  reference library needs 5.8 GB in one ptxas; OOM-killed three times).

Cells (census `census/fflat2`, `fivf2`, `csg`, `chg`, `chc`; the probed kernel is the
application's own, never cuBLAS):

| cell | run | probed kernel | share of the region | largest launch (threads) | region |
|---|---|---|---|---|---|
| `fsel` | flat L2, 200,000 vectors, 1,024 queries, 6 searches | `faiss::gpu::l2SelectMinK<int, float, 32, 2, 128>` (k-selection over a distance tile) | about 12% (cuBLAS sgemm and host work the rest) | 65,536 | about 960 ms |
| `fivf` | IVF-Flat, 1,024 lists, nprobe 32, 200,000 vectors, 1,024 queries, 25 searches | `faiss::gpu::ivfInterleavedScan<CodecFloat, L2Distance, 64, 32, 2>` | about 96% | 2,097,152 | about 1,040 ms |
| `csg` | SIMT sgemm 2048^3, 90 launches | the sgemm kernel | 99.6% | 65,536 | about 1,050 ms |
| `chg` | tensor-op fp16 GEMM 4096^3, 80 launches | the h16816 GEMM kernel | about 99% | 131,072 | about 1,000 ms |
| `chc` | tensor-op fp16 conv fprop, N 16, 56 x 56, C = K = 128, 3 x 3, 900 launches | the implicit-GEMM fprop kernel | 99.4% | 50,176 | about 955 ms |

Kernel names: `faiss/all_kernels.txt`, `cutlass/kernels.txt`. Everything else (items, 5
samples, two passes s1, s2 of these five cells, validity, resolution, reading) as above.
The `fsel` drop is diluted most (12%): reported as measured and divided by the share.

## Pre-check outcome, FAISS and CUTLASS (pass pre2), and what changes for them

Found (not fixed in bpftime here; for the plan):

1. CUTLASS, all three cells: no kernel was patched. The patched module starts with the
   trampoline's PTX, whose `.version 8.1` becomes the module's; CUTLASS's PTX is `.version
   9.2` (nvcc 13.2) and its multistage kernels use `used_bytes_mask`, which needs 8.3:
   "ptxas ... Feature 'used_bytes_mask' requires PTX ISA .version 8.3 or later", the fatbin
   runs unpatched (one module holds all three kernels, so the SIMT sgemm too).
   `rewrite_ptx_target` raises the version only for sm_100 and later. llama.cpp's and
   Rodinia's kernels use no 8.3 feature.
2. FAISS: each agent process handles every fatbin cudart loads, 2,992 with
   `CUDA_MODULE_LOADING=EAGER` (2,332 of them cuBLAS's, SASS only), each written to a file
   and given to cuobjdump: about 2 minutes per start and 4.5 GB resident; with the 1 GiB
   segment registered with CUDA, `fsel` ran out of memory in every agent item (FAISS
   aborts on a failed allocation, rc 134) and `fivf:mo1530` was OOM-killed.

For the measurement (no bpftime change):

- CUTLASS: each probe object's patched PTX is dumped once (`BPFTIME_CUDA_PTX_DUMP_DIR`,
  pass dump1), its `.version 8.1` replaced by `9.2` (nothing else), and compiled in its
  place through the existing measurement aid `BPFTIME_CUDA_PTX_OVERRIDE_DIR` (keyed by the
  generated PTX's sha256; as the override rounds of rcost). That is what taking the higher
  of the two versions would produce. The driver prints the override count per run; an
  agent item without its override is invalid.
- FAISS: `CUDA_MODULE_LOADING=LAZY` (cudart loads a fatbin at first use). The driver's
  untimed warm-up search runs every kernel the timed searches run, so loading and patching
  stay outside the region: it prints `MB-PHASE warm-up done` and `MB-PHASE region done`
  (flushed); a run with a fatbin loaded between them is invalid. Segment 256 MiB (`fsel`)
  and 512 MiB (`fivf`: 1532 needs 2,097,152 x 8 B x 9), CUTLASS 256 MiB; Rodinia unchanged.
- FAISS pre-checked again (pre3) before its timed passes.

Outcome (pre3, pre4; written before the timed passes of these cells): all 45 units valid.
FAISS with lazy loading loads 7-10 fatbins per process, none between the two marks;
`fsel` agent starts take about 72 s (patching the l2SelectMinK fatbin), `fivf` 7 s.
CUTLASS: the 21 overrides differ from their dumps in the version line only; every agent
item compiled its override (1 per run) and no error line.

## FAISS/CUTLASS timed passes (s1, s2), and the `fsel` cell set aside

All 500 units ran and were valid by the checks above. `fivf`, `csg`, `chg`, `chc` are read
(`analysis-faiss-cutlass.txt`). `fsel` is not: its samples drifted with the clock, every
item alike (`base` too), from about 5,400 queries/s at 06:40 to 3,600 at 08:35, then flat;
within an item up to 30% apart. Cause (census `fflat3`, `fsel_t1`..`t7`): with FAISS's
scratch memory at 256 MiB the flat search's distance tile does not fit, and every search
allocates and frees it with cudaMalloc/cudaFree (one pair per search, 30-70 ms each on the
Orin); the region was mostly that, and its cost followed the board's memory state. The
kernels' own times did not change (sgemm 313-316 ms, l2SelectMinK 139 ms in both
censuses). So the `fsel` cell as configured measured allocations, not the probed kernel;
its passes are kept and reported as such, not read.

`fsel` again (written before its pre-check and passes): scratch 1 GiB (`MB_TEMP_MB=1024`,
the victim's environment; no allocation per search: cudaMalloc 6 calls for 6 or 12
searches), 16 searches (about 975 ms, three plain runs 972-974 ms), largest launch of
l2SelectMinK still 65,536 threads, its share of the region about 32% (census `fflat4`:
331 ms of 17 searches; cuBLAS sgemm 69%). Pre-check pre5 (all items once), then two passes
s1, s2 of `fsel` alone, read as the other cells.

## Not concluded here

A comparison with llama.cpp's numbers beyond placing them side by side (other kernels, other
thread counts); any rate other than every thread; per-kernel costs measured with a profiler.
