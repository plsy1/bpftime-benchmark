# Each framework's own tools on more applications, and block_sched on NVBit (2026-12-18)

User 12-18 (voice): add the entry-only comparison on NVBit, and run the comparison of each
framework's own storage against gpu-maps on more workloads than llama.cpp ("全部排进去，然后全干了").
No training workload: PyTorch is not installed on this board.

Two parts:
- `nvbit-bsx/`: Neutrino's block_sched ported to NVBit (entry and exit instrumentation only), on
  llama.cpp. Rules `nvbit-bsx/RULES-bsx.md` (written after single smoke runs, before the passes).
- This directory: hotspot, lud and a CUTLASS sgemm under all three frameworks (bpftime, Neutrino,
  NVBit), each tool with the framework's own storage and with gpu-maps. Rules `RULES-mw.md`
  (written after the untimed hook-and-count checks, before the timed passes).

Board: Jetson Orin Nano 8 GB (sm_87, 8 SMs), cpu5 1728000, GPU 1020000000 at every sample.
Builds: gpu-maps 76782e6 (`builds/gm-dev`, NVBit and Neutrino), bpftime `build-cuda` at 3198c12ed.

## 1. block_sched on NVBit (llama.cpp tg, graphs off; two passes, llama-bench -r 5)

Added milliseconds per token against no tool, pass 1 / pass 2 (`nvbit-bsx/bsx-analysis.txt`):

| Kernel | NVBit empty calls | start/elapsed only | NVBit channel | gpu-maps stream (lossless by size) | gpu-maps wait mode |
|---|---:|---:|---:|---:|---:|
| mul_mat_vec_q (62,042,112 records per run) | 77.3 / 78.1 | 92.8 / 92.7 | 103.5 / 103.9 | 141.5 / 141.1 | 203.7 / 202.4 |
| rope_norm (451,264 records) | 0.47 / 0.46 | 0.46 / 0.56 | 0.56 / 0.63 | 0.61 / 0.67 | 0.57 / 0.61 |

- Storage alone (over "start/elapsed only") on mul_mat_vec_q: channel 10.7-11.1 ms per token,
  gpu-maps 48.4-48.8, wait mode 109.7-111.0. All three deliver the same 62,042,112 records, 0
  dropped. On rope_norm the differences are within about 0.05 ms per token.
- **On NVBit with small records at kernel exit, NVBit's channel beats the record stream.**
  Single-run diagnosis (16 tokens, `nvbit-bsx/tool/inject_funcs.cu` diagnostic functions, not
  timed): not the delivery (7 or 477 passes: same speed), not the host's event hooks (a no-write
  probe with the stream open: same as no storage), not the memory orders (relaxed and acq_rel
  variants equal). The write itself: under NVBit's 24-register cap the gpu-maps path has about 47
  local-memory operations against 14 for the channel, and `record_output` reads the stream word
  inline and again inside the non-inlined emit; an inlined emit without the second read gives
  6.97 against 6.08 t/s (the channel 8.0-8.2). The rest of the gap is not explained.
- Records: lanes of a warp can leave through different EXITs (mul_mat_vec_q has three); the tool
  writes one record per warp, by the group that completes the warp's lane count, and gets the
  same 765,952 records per token as the bpftime and Neutrino block_sched cells.

## 2. More applications (two passes, 3 processes per item per pass; median of 6, ms of the program's own timer)

Cells (the 12-03 cells): `hot` Rodinia hotspot 1024/1000 steps (calculate_temp, 500 launches,
1,893,376 threads), `ludi` Rodinia lud 2048 (lud_internal, 127 launches), `csg` CUTLASS SIMT
sgemm 2048^3 x 90. `hots`/`luds`: 20 steps / lud 512, for NVBit's per-instruction tools (the full
forms do not finish under them). Every sample rc 0; `mw.tsv`, `mw-analysis.txt`.

### NVBit

| Tool, cell | no tool | NVBit empty calls | NVBit's storage | gpu-maps | same output |
|---|---:|---:|---:|---:|---|
| instruction count, hots | 37.4 | 5,454 | **80,143** | **7,055** | 120,609,840 both |
| instruction count, luds | 3.6 | 624 | **4,255** | **697** | 5,832,960 both |
| instruction count, CUTLASS 1 launch (single run) | 35 | 56,515 (3 launches) | did not finish in 400 s | 22,775 | - |
| memory trace, hots | 37.4 | 962 | 4,991 | 9,427 (wait mode) | 11,587,640 records, same checksum |
| memory trace, luds | 3.6 | 475 | 1,144 | 1,952 (wait mode) | 2,166,528 records, same checksum |
| block_sched, hot | 1,710 | 4,528 | 6,057 | 7,080 (drops 70%) / 17,928 (wait mode) | 29,584,000 records (channel, wait mode) |
| block_sched, ludi | 56.1 | 1,012 | 1,212 | 1,637 / 3,569 (wait mode) | 5,527,040 records |
| block_sched, csg | 1,047 | 1,075 | 1,075 | 1,080 / 1,079 (wait mode) | 186,368 records |

- Instruction count: gpu-maps' sum array costs 1.2-1.6 s over NVBit's own call; instr_count's
  managed counter with a synchronization per launch costs 73-75 s (hots) and 3.6 s (luds).
- Memory trace and block_sched: the channel is cheaper here, as on llama.cpp's mul_mat_vec_q. The
  plain stream at these sizes drops records on these programs (next section); the wait mode is
  lossless but slower than the channel by 1.6-3x.

### Neutrino

| Tool, cell | no tool | Neutrino's storage | gpu-maps | same output |
|---|---:|---:|---:|---|
| gmem_bytes, hot | 1,710 | **9,491** (writes 7.1 GB of trace per run) | **1,978** | 9,539,136,000 bytes both |
| gmem_bytes, ludi | 56.1 | 1,821 (1.4 GB) | 520 | 2,829,844,480 bytes both |
| gmem_bytes, csg | 1,047 | 1,289 | 1,140 | 50,381,979,648 bytes both |
| block_sched, hot | 1,710 | 2,650 | 2,156 (drops 70%) | stock 29,584,000 records; ours 8,947,848 kept |
| block_sched, ludi | 56.1 | **608** | **718** (698 / 738) | 5,527,040 records both |
| block_sched, csg | 1,047 | 1,116 | 1,050 | 186,368 records both |

- program_progress not timed: billions of records per run on these programs (Neutrino's own run
  was killed on lud, exited 1 on CUTLASS, did not finish in 600 s on hot after writing 184 GB of
  trace, deleted; ours dropped 85-99.7%).
- block_sched on lud: ours is slower than Neutrino's own, lossless. Not investigated.

### bpftime (gpu_ext's tools)

| Tool, cell | no tool | empty probe | bpftime's maps | gpu-maps | same output |
|---|---:|---:|---:|---:|---|
| threadhist, hot | 1,721 | 1,723 | 1,742 | 1,727 | sum 946,688,000 both |
| threadhist, ludi | 56.2 | 56.6 | **156.8** | **83.8** | sum 176,865,280 both |
| threadhist, csg | 1,052 | 1,050 | 1,053 | 1,053 | sum 5,963,776 both |
| kernelretsnoop, csg | 1,052 | 1,050 | 1,085 | 1,059 | 186,368 records both |
| kernelretsnoop, hot / ludi | - | - | cannot be created | runs (drops: E too small) | - |

- bpftime's GPU ringbuf (1527) reserves room per thread (about 2 KB): for hot's 1.9 M and lud's
  4.2 M threads it fails with ENOMEM at 1 GiB and at 8 GiB of segment on this 7 GB board.

## 3. Problems found (for the next improvement plan, not fixed here)

1. **The record stream's write is dearer than NVBit's channel under NVBit** (section 1): spills
   under the 24-register cap, a second read of the stream word, the emit not inlined.
2. **Delivery passes wait behind the application's queued kernels.** hotspot queues its 500
   launches without synchronizing; the delivery's scan kernel, launched on a non-blocking
   highest-priority stream about 400 ms into the run, completed only at about 2,080 ms (trace
   `runs/hot-trace.txt`). The plain stream then drops whatever exceeds E: 70% on hot under both
   Neutrino and NVBit. Stream priority does not let the pass in on this board. The wait mode is
   lossless but its overflow then carries nearly every record (NVBit hot: 29.55 M of 29.58 M).
3. **block_sched on lud under Neutrino:** gpu-maps 698-738 ms against Neutrino's own 606-610 ms,
   both lossless; cause not looked at.
4. bpftime's ringbuf cannot be created for kernels with millions of threads on an 8 GB board
   (bpftime's map, not ours; it limits where the old comparison can run).

## Files

- `nvbit-bsx/`: rules, runner, analysis, tool source (`tool/`; NVBit's channel flush kernel
  `tool_func/flush_channel.cu` is NVIDIA's and not copied; diagnostic exit functions kept in
  `inject_funcs.cu`), every pass's llama-bench output and tool JSON (`runs/`).
- `RULES-mw.md`, `scripts/` (cells, one-run scripts per framework, the pass driver, analysis),
  `mw.tsv` (every sample), `mw-analysis.txt`, `mw-passes.log`, `runs/` (NVBit tool JSON and
  stdout; Neutrino client logs and counts per sample; hook checks `c*`, `n0-*`, `b0-*`),
  `bpftime-runs/` (meta, server log and client tail of every bpftime run), `bpftime-bpfsrc/`
  (gpu_ext's tools with each cell's kernel name).
