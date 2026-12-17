# Research directions

The research directions chosen after the official-vs-dev GPU comparison (2026-11-10/11): the
current conclusions and the evidence for them. How they were reached is in `TIMELINE.md`, the
results branch, and the earlier full versions of this file ("Earlier versions" at the end).

## Current state (2026-12-16)

- **Focus: a GPU map model, framed as a storage layer for GPU instrumentation** (tentative
  framing, 12-14). Five map types are built on the prototype branch (`proto/map-model-70f7bc1f`),
  optimized, and the four that keep data the CPU reads are extracted into a host-neutral layer
  (`gpu_maps/`, public repository plsy1/gpu-maps) that runs under three hosts: bpftime,
  Neutrino and NVBit.
- **On the hosts' own tools the layer wins or ties:** gpu_ext's three llama.cpp tools on bpftime
  and Neutrino's four tools on Neutrino keep their output and cost far less than with their own
  storage; on NVBit, instr_count costs far less and mem_trace about the same as NVBit's own
  storage; on an 80 GB trace the record stream's wait-when-full mode loses nothing, as NVBit's
  channel, at 0.177 against 0.183 t/s (direction 1, "Evaluation").
- **Not aimed at a deadline** (user 12-14).
- **Direction 2** (GPU-to-CPU host calls): its engineering layer is in dev, two items still open;
  the research scheme is dropped.
- **Open:** a discrete GPU; the items under direction 1's "Open questions".

Terms:
- **Host call:** a GPU probe's helper call that the CPU serves while the GPU thread waits.
- **CPU-style tool:** an eBPF tool written as for the CPU: CPU map types (HASH and the like),
  printk, entry/exit state keyed by thread.
- **GPU-native tool:** a tool written for GPU probes with bpftime's GPU map types (15xx).
- **GPU map model:** what storage a GPU-side map has (how much, indexed by what, where in memory),
  what happens when it is full, and what the CPU-side reader sees.
- **Host:** the instrumentation framework that patches the kernels and runs the probes (bpftime,
  Neutrino, NVBit); the storage layer is what the probes' maps are.

## Direction 1: a GPU map model

### The problem

Two bpftime GPU map types keep one copy per GPU thread index, the thread's linear global id in the
launch:

| type | number | memory |
|---|---|---|
| per-thread array (`PERGPUTD_ARRAY_MAP` / `_HOST_MAP`) | 1502 / 1512 | value_size x max_entries x thread_count |
| GPU ringbuf (`GPU_RINGBUF_MAP`) | 1527 | (header + max_entries x (8 + value_size)) x thread_count |

- **thread_count is fixed when the map is created**, by the syscall server, before any launch and
  in another process. Default 1,024; the only override is `BPFTIME_MAP_GPU_THREAD_COUNT` on the
  server (official ignores it for 1512, the Orin's type; dev 3823cac5 reads it).
- **Threads past it lose data.** The ring returns silently. The per-thread array writes past the
  map on official; dev returns NULL / -E2BIG with one warning, and counts nothing.
- **Memory grows with the grid, not with the GPU.** The Orin holds 12,288 threads at a time (8 SMs
  x 1,536). When a ring does not fit the segment, the server halves its thread count.
- **Slots belong to a thread index, not to a running thread:** concurrent kernels share them.

### Evidence

Ours, llama.cpp on the Orin (`results/gpu/llama-census-20261113`; TinyLlama Q4_K_M, graphs off):
- Threads per launch: 512 to 4,194,304 in a 512-token prefill, 256 to 4,096,000 in decode; one
  kernel spans 125x across call sites. The application's configuration (ubatch, model sizes,
  batch) sets the bound; only the launch knows it.
- Default 1,024 slots: 99.6% of rms_norm's thread executions at 512 tokens went uncounted, with one
  GPU warning line and no count.
- Sized by hand, counts are exact: threadhist on rms_norm cost 3.3% of the prefill (262,144 slots,
  2 MiB). Every kernel would need 4.19M slots (32 MiB), at about +58% probe cost [inferred].
- Per-thread records in kernelretsnoop's layout would need about 63-65 GiB at 4.1-4.2M threads
  [projected].

gpu_ext's revision notes (RTX 5090, llama.cpp 512-token prefill; not in its paper except the 5.57%;
`results/gpu/buffer-survey-20261111`, `results/gpu/overlap-survey-20261113`):
- kernelretsnoop on bpftime's per-thread ring: about 91% throughput lost (99% with full records);
  892 MiB allocated for 22 MiB of records. With full per-thread records a hand-written GPU arena
  still cost 39.1% (12.9% with a warp-contiguous layout); the 5% below is for per-warp records.
- A hand-written GPU-memory buffer with a slot per warp: 22.1 MiB, 5.4-5.6% (the paper's 5.57%
  against NVBit). Separate campaigns; placement, layout, publication and drain timing changed
  together. Draining the ring continuously or at the end made no difference: the cost is on the
  producer side.
- Placement alone (a 5090 microbenchmark, one 32-thread block): an update to a device-memory array
  3.85 us per launch, to a host-mapped one 36.2 us (9.4x); lookups differ by 1.09x. On the Orin
  every map is host-mapped, and the gap to device memory was not measured ("GPU map types on an
  integrated GPU" below).
- Capacities were set from offline thread counts (524,288 at 512 tokens); an earlier capped 8,192
  run lost records, and a 32-token preflight dropped 450,560 events. The final runs lost nothing:
  the point is that capacity had to be tuned by hand.

Upstream bpftime: only stopgaps (#423, #501, #515, #490, #522); CI sets a different thread count
per example (#490); #530 (threadhist counts 1,024 threads) closed with the env. Thread-count checks
and drop counts exist only on unmerged `official/revision/*` branches. No commit touched the GPU
maps between 2026-09-01 and 745443f6 (2026-11-13).

### How other systems bound their storage

| system | storage | when full |
|---|---|---|
| Neutrino (OSDI '25) | per launch, sized from the grid, copied back after each launch | no bounds check |
| NVBit | one channel per context, warp-level reservation | writers wait for the host |
| KPerfIR / Proton | fixed buffer per warp group / per segment | overwrite / drop |
| hip-analyzer (MI210) | 4 KiB chunks per wavefront (kernel slowdown median 1.33x vs 1.96x for a global atomic) | - |
| GT-Pin | buckets per hardware thread | - |
| CUPTI activity | per-context device buffers | drop, counted |
| gpu_ext | bpftime's maps sized by hand, one hand-written per-warp buffer | maps as bpftime; the buffer counts drops |

KPerfIR and Proton were read only through documentation summaries, and hip-analyzer's numbers are
from an unpublished thesis: re-check before citing.

- Per-launch copy-back dominates on large grids (Neutrino Conv2D with per-thread maps: 5.3-5.45x of
  the kernel in all, about 4x of it collection; per warp 1.36x). Blocking when full looks expensive
  (GVProf median 31x whole-run without sampling; the buffer's share not isolated).
- gpu_ext's paper describes per-warp/per-SM shards merged with relaxed consistency, but they are not
  in its repository (its own 2026-09-04 audit; their code was not run), and the paper never sizes a
  thread-indexed map.
- No GPU eBPF map type is sized by the launch or by the hardware (only hand-written uses). The new
  part is a model that does so within eBPF map semantics. The 11-11 survey found no buffer
  measurements on an integrated GPU.

### Requirements (our proposal)

1. Storage bounded by the hardware (per SM, per warp slot: 8 and 384 on the Orin) or by an explicit
   budget, never by the grid.
2. No silent loss: exact counters (aggregate in the warp, write per hardware slot, sum on read), or
   drops counted and shown to the reader.
3. Bounded record streams: a ring per SM or warp slot with warp-level reservation, drained while
   running.
4. GPU cost close to the hand-written buffers (about 5%) without hand-writing.
5. A defined CPU-side view through the standard `bpf()` API, ideally per-CPU map semantics.
6. Hardware only as cost parameters (uncached registered host memory on the Orin, device memory
   and copy-back on a discrete GPU).

### The map model as built (prototype branch, 12-16)

Five map types, each exact on llama.cpp, Rodinia, FAISS and CUTLASS (`gpu/rec-e2e-20261203`,
`gpu/mbench-20261203`, `gpu/acc-20261211`):

| map | storage | when full / out of range | CPU view |
|---|---|---|---|
| thread-local area (1530) | one value per running thread, in a register of the patched kernel, zero at each launch | - | none (state between probe points) |
| sum array (1531) | rows sharded by (SM, lane), atomics on the shard | - | summed rows, delivered after the application's syncs |
| per-thread array (1532) | one slot per thread index, numbered warp-adjacent, device memory | NULL, counted | slots, delivered after syncs |
| device hash map (1533) | keys in a device directory (claimed by CAS, permanent), values in 1531-style rows | first touch refused and counted | mirror + status array, after syncs |
| record stream (1534) | one buffer per device, one reservation word, records written in place | refused in the probe, counted per SM group | records drained by a delivery thread into a CPU queue, bulk |

- **What a map costs** (`gpu/ovr-20261206`): the memory operations each thread issues per probe
  call, not the instruction count. Fine kernels pay most (llama.cpp generation, Rodinia lud).
- **The optimization plan** (`gpu/opt-plan-20261207`, every step with rules before timing) cut each
  map's minimal probe on llama.cpp generation (`gpu/cum-20261210`): thread-local 5.8 -> 2.8-3.0%,
  sum array 4.8 -> 3.9-4.0%, per-thread array 24.9 -> 17.0%, hash map 8.9-9.0 -> 5.1%, record stream
  10.3-10.5 -> 8.0-8.1%; on lud 1530 10 -> 0.4-0.9%, 1534 19.4 -> 10.7%. The framework's side:
  patched modules keep the highest PTX version (CUTLASS probed without overrides), eager loading
  extracts only fatbins with a probed kernel (FAISS IVF start 127.7 -> 5.8 s), patched modules are
  cached on disk (k-selection start 72 -> 3.3 s), a register cap where the probe would cost a block
  per SM.
- **Record stream at high volume** (`gpu/rsd-20261214`, `gpu/b2-chunk-20261214`): delivery copied
  records one by one and dropped half of mul_mat_vec_q's 33M records a second; bulk copies in 64 KiB
  chunks deliver every record (0 dropped). Cost on that cell: 4.27 ms per token plus about 9 ns per
  delivered record; the 4.27 ms (`gpu/fixed-part-20261216`) is the probe without its write
  (2.45-2.53 ms: entering the probes 0.5, the lane-id helper 0.5, the timing work 1.4) plus 1.7 ms
  of the write path that does not grow with delivered records. Pacing (`gpu/pace-20261216`): the pass guard (4x the last pass's work) had a
  feedback gain of about 1 there, so one slow pass doubled the passes until a buffer filled
  (Neutrino host: drops in every run); a CPU-time guard that never waits past half of E filling
  delivers every record (7 Neutrino runs, and under an injected stall that dropped 11% before),
  the thread at 17-18% of a core.
- **CUDA graphs** (`gpu/graph-20261216`): bpftime-hosted rounds (minimal probes, the optimization
  plan, the real tools, gpu_ext's tools) ran with llama.cpp's graphs on; the Neutrino comparisons
  and the high-volume record stream with graphs off (Neutrino does not see graph launches). With
  graphs on block_sched adds the same time per token (mul_mat_vec_q 10.9-11.2 ms), counts equal,
  no drops; the percent is 1.3-2.2 points higher because the token is shorter.
- **Special-register helpers inline** (`gpu/inl-20261216`): the global timer, SM id, warp id and
  lane id helpers were real calls that kept the probe's frame; read inline, the latency histogram
  on generation drops from 16.3-16.7% to 10.2-11.0% and block_sched on mul_mat_vec_q from
  40.2-40.6% to 36.9-37.7% (the register cap applies once the frame is gone).
- **Warp-combined adds** (`gpu/wa-20261216`, PTX overrides): on the latency histogram the whole
  add is worth 1.3-1.5 points of 16.2% on generation and grouping costs 2 points more; with 16 keys
  per warp it saves a quarter. Constant keys are already merged by ptxas; not built.
- **Real tools on llama.cpp** (`gpu/real-tools-20261212`, `gpu/r1b-regcap-20261213`): threadhist
  (per-thread array) generation 24.7 -> 12.6%; the latency histogram (thread-local + sum array)
  16.6% on generation.
- **A probe's code shape can change how the whole host kernel compiles** (registers, blocks per
  SM): FAISS k-selection 48 -> 49 registers cost 3.4% (`gpu/opt-checks4-20261209`); the empty probe
  is not always a clean zero (`gpu/fivf-1532-20261211`).
- Not served: per-thread hash keys, stores and deletes in 1533; weak loads of state words (closed
  by the PTX memory model, `gpu/s9-weak-loads-20261210`); a map written by the host and read by
  the GPU (gpu_ext's launchlate queue: ported by moving the pairing to the CPU).

### Storage layer and its hosts (12-14 to 12-17)

- **Framing (tentative, 12-14):** the map model is a storage layer for GPU instrumentation, not
  bpftime's maps; bpftime is the first host, Neutrino the second.
- **Extraction** (`gpu/extract-plan-20261214`, steps X0-X6, bpftime up to 0cf8560dc): layouts,
  device code and PTX emitters, the record stream, sum array, per-thread array and the device hash
  map's mirror, copy and delivery are in `gpu_maps/`, which includes no bpftime header and reaches
  its host only through `gpu_maps_host.h` (C callable). Every step kept the patched PTX of 71
  reference probe objects byte-identical and the test suites unchanged; the steps that moved CPU
  code were timed against the build before them. Stays in bpftime: recognizing map calls in llvmbpf's PTX, the hash map's
  multi-process ownership (claim, seal, CPU writes before the GPU copy), the thread-local area
  (Neutrino's probe registers are its equivalent).
- **Neutrino as host** (`gpu/x3-neutrino-20261215` .. `gpu/x6-lat-20261216`): its patcher splices
  the layer's emitters for five map kinds (stream, sum, keyed sum, per-thread, hash); its shim opens
  the maps once per process, launches without per-launch copy-back, forwards the application's
  syncs (CUDA 13 cudart reaches the driver through `cuGetProcAddress`). Stock Neutrino needed four
  patches to run on the Orin with CUDA 13.
- **Gate (12-15), block_sched on llama.cpp** (stock Neutrino / ours on bpftime / ours on Neutrino):
  rope_norm generation 25.3-25.5% / 0.96-0.98% / 0.78-0.93%, prefill 4.5-4.9% / 1.8-2.2% /
  0.7-1.6%, mul_mat_vec_q generation 62.2% / 40.8% / 36.8%, equal records. The layer costs no more
  on the second host. Neutrino's per-launch sync, copy and file write is about 250 us per probed
  launch; the layer's own cost per record is 11-12 ns on either host.
- **NVBit as host** (`gpu/nvbit-20261217`, gpu-maps 11c8e67): NVBit's probes are CUDA C compiled
  by nvcc, so they call the layer's CUDA C forms (`device/gpu_maps.cuh`, checked slot for slot
  against the PTX emitters); the host side is 112 lines (the layer's CUDA calls run as an NVBit
  tool thread, syncs from NVBit's driver callbacks, exit delivery at context end). The record
  stream's reference cells (rope_norm 704 and mul_mat_vec_q 765,952 records per token) deliver
  every record, as on the other two hosts.

### Evaluation: each host's own tools on the layer

| tool (source) | cell | own storage | the layer |
|---|---|---:|---:|
| threadhist (gpu_ext, bpftime) | llama.cpp prefill | 24.8-25.0% | 0.7-0.8% |
| kernelretsnoop (gpu_ext, bpftime), every record | prefill / generation | 18.6% / 1.9-2.3% | 5.7-6.5% / 0.4% |
| launchlate (gpu_ext, bpftime) | generation | 1.4-2.0% | 0.6-0.8% |
| gmem_bytes (Neutrino) | rope_norm generation | 25.9-26.2% | about 0% |
| program_progress (Neutrino) | rope_norm generation | 61.7-62.5% | 1.2-1.4% |
| dmat (Neutrino) | rope_norm generation | 32.0-32.2% | 2.0% |
| tensorop / gmem_bytes (Neutrino) | mul_mat_q prefill | 2.6-3.2% | 0.3-0.7% |
| instr_count (NVBit) | rope_norm generation / prefill | 63.1-63.2% / 96.4% | 53.2-53.4% / 75.1-75.4% |
| mem_trace (NVBit) | rope_norm generation / prefill | 10.0-10.3% / 23.3-24.2% | 9.2-9.9% / 24.3-24.5% |

Output is the same as the tool's own storage in every row (counts, per-thread digests, address
sets; histograms in the same bins); only the map declarations changed. Memory: kernelretsnoop's
rings about 740 MB against a 173 MB stream; program_progress's trace about 9 GB per run against a
64 MB stream. Results `gpu/gpuext-port-20261213`, `gpu/ll-port-20261214`, `gpu/r2-scangrid-20261213`,
`gpu/x7-neutools-20261216`, `gpu/nvbit-20261217`. Every number is on the Orin (integrated GPU); llama.cpp
with graphs on for threadhist and kernelretsnoop, off for launchlate, the Neutrino and the NVBit rows.
On NVBit most of instr_count's cost is NVBit's own (an empty instrumentation call: 52% generation,
74% prefill). instr_count's own storage adds 9.3-9.8 ms per token over the layer: in generation
about half is the synchronization around each launch, about 3.2 ms the managed counter's atomics
on this board (a device-memory counter leaves 6.1 ms), the rest one counter against shards.
mem_trace's channel already writes into mapped host memory without per-launch synchronization,
and there the layer ties (generation 0.08-0.15 ms per token cheaper, prefill 0.4-1.4% slower). On
mul_mat_vec_q (80 GB of trace in 16 tokens, untimed) both are bound by the receiving thread; the
channel holds the GPU back and loses nothing; the record stream in its default (drop) mode
dropped 5.3%, in its wait-when-full mode nothing (0.177 against the channel's 0.183 t/s; gpu-maps
345c06a, results `gpu/wait-20261217`: an overflow channel drained by a host thread without GPU
work, since a GPU full of waiting writers cannot run the stream's own kernels).

- **Ceiling:** entry and exit probes give a thread at most one or two records per launch;
  Neutrino's instruction-level probes (program_progress, dmat) raise the volume, and the record
  stream carried them.
- **Would overturn it:** the layer's advantage turns out specific to the integrated GPU's
  host-mapped memory; or a host's own storage, given always-on delivery, reaches the same cost
  without the layer's design.

### Open questions

- A discrete GPU: device memory and copy-back change the cost terms (gpu_ext measured host-mapped
  writes 9.4x dearer than device memory on an RTX 5090).
- Multi-process sharing of the hash map is bpftime's; whether the layer should own it.
- A third host or a non-eBPF tool chain (NVBit) to test the layer's interface further.
- Concurrent kernels: `%warpid` and `%smid` can change after preemption (PTX), which
  hardware-position slots must allow for.

### Next steps (proposed)

1. Write the storage-layer framing into the paper draft with the evaluation table above.
2. A discrete-GPU platform for the same tools.
3. The probe framework's per-thread entry (0.5 ms per token on mul_mat_vec_q): run the probe
   only in the warp's first lane when the probe returns at once on other lanes.

## Direction 2: GPU-to-CPU host calls (research scheme dropped 2026-11-14)

**What goes to the host.** The trampoline (dev 52126f33, `default_trampoline.cu`) has the only six
`host_call()` sites: lookup and update on any map that is not 1502, 1503/1504, 1512, 1513 or an
ordinary ARRAY with a device address; delete on any map but such an ARRAY; `bpf_trace_printk`;
`puts`; and `bpf_get_current_pid_tgid` in a module the agent did not write.

**How a call works and what it costs.** One request slot per process; a lane queues on a per-module
lock, takes the slot, writes the request, waits for the watcher thread; lanes take turns; four
`membar.sys` per call. On llama.cpp a call took 10.8 us (about 4.9 us bare round trip plus about
6 us protocol [inferred]), served one after another: a HASH lookup per thread on rms_norm made a
32-token prefill take 7.63 s instead of 24.9 ms (307x).

**Done, in dev:**
- ordinary ARRAY maps on the GPU (1b3d9c99) and pid as a per-module constant (aa6eb973): CPU Array
  update 320 -> 51 us, lookup 371 -> 49 us, CUDA Counter 3,487 -> 2,929 us per launch
  (`results/gpu/hostcall-l1-20261111`);
- the watcher's waiting rules (52126f33, `results/gpu/watcher-policy-20261112`): a sparse call
  about 70 us (14 us with WFE, which held a whole core), 0.02-0.13 of a core, graph launches 70 us;
  WFE waiting is opt-in (`BPFTIME_CUDA_WATCHER_WFE=1`).

Still open: several CUDA processes on one segment (each agent zeroes the request slot, and any
process's watcher may serve any request: a correctness bug); lookup address translation (two driver
calls per hit).

**Why the research scheme was dropped.** Host calls come from CPU-type maps, printk/puts and deletes.
CPU-style tools use them (all 59 surveyed sites are in bpftime's own GPU examples,
`results/gpu/callsite-survey-20261113`); the tools already run on real kernels make none (gpu_ext's
15; bpftime's four on llama.cpp, PyTorch, FAISS, CUTLASS); and no CPU tool runs on the GPU
unchanged (below). A faster or deferred host call (layer 2's protocol, the per-call-site design in
`results/gpu/dir2-design-20261113`, never built) would serve only CPU-style tools, and no tool run
on real kernels is one. What remains, arbitrary-key maps on the GPU, moved to direction 1.

## Background facts

### No CPU eBPF tool runs on the GPU unchanged (read from code, not run)

- **Attach points:** a CUDA kernel's entry or exit (`kprobe/`/`kretprobe/` plus the mangled name,
  program names starting with `cuda__`), or `kprobe/__memcapture` before every PTX load and store
  (the PTX line's text, no address). No register or argument context.
- **Helpers:** the PTX path registers 1, 2, 3, 6, 14, 25 (GPU ringbuf only) and the 5xx GPU helpers
  (`ptxpass_core/src/core.cpp:235-253`). Any other helper fails PTX generation, and
  `generate_ptx`'s `ExitOnError` then ends the application
  (`vm/llvm-jit/src/llvm_jit_context.cpp:907, 938`).
- **What CPU tools use** (57 libbpf-tools, `.bpf.c` files naming each): `bpf_ktime_get_ns` 36,
  `bpf_get_current_comm` 35, `bpf_probe_read*` 25, `bpf_perf_event_output` 22, `bpf_get_stackid` 7;
  HASH maps 48. pid is one constant for every GPU thread, there is no comm or stack, and per-thread
  entry/exit keys become millions of keys.

What carries over is the programming model (eBPF, libbpf, standard map APIs, common idioms).

### GPU map types on an integrated GPU

- Without CUDA IPC (`cuIpcGetMemHandle` returns 801 on the Orin) dev creates 1502 as 1512, 1503 as
  1513 and 1501 as an ordinary HASH (3823cac5, `bpftime_shm.hpp:137-154`); 1504 and 1527 are
  unchanged. On official, creating 1501/1502/1503 fails on the Orin.
- 1501 keeps its keys and index in the shared segment and its values in GPU memory; the trampoline
  has no device path for it, so every GPU operation is a host call on any GPU.
- The Orin's GPU caches device memory but not pinned or registered host memory (CUDA for Tegra,
  Table 1; registered memory is cached only with full coherency, Thor onward). The 1512/1513 values
  and the segment are registered host memory, and the 1512, 1513 and ordinary-ARRAY paths add a
  `membar.sys` per lookup and update.
  Device memory is out because the CPU tool in another process must read the map (no CUDA IPC; the
  shareable-handle export was not tried).

### gpu_ext (`results/gpu/overlap-survey-20261113`, read again 2026-11-14)

- **What it is:** "eBPF extension in GPU driver": struct_ops hooks in a fork of NVIDIA's open kernel
  modules (575.57.08) for UVM eviction and prefetch and for scheduling; 83 host-side eBPF programs
  (policies, tests, tracers; the paper evaluates 59 policies) acting through a few kfuncs; the
  device side is bpftime's CUDA attach. Its central case is memory
  oversubscription on a discrete GPU; the Orin's GPU runs on `nvgpu`, so the driver part does not
  apply here.
- **Paper:** OSDI '26 rejected; ASPLOS '27 accepted as "gpu_ext: Safe and Programmable OS-Level GPU
  Resource Management with eBPF" (arXiv 2512.12615 is the OSDI-era text). The OSDI version named
  three challenges: a safe driver policy interface (C1), eBPF semantics against SIMT (C2), and
  host-device shared state (C3). The accepted version is framed around AI-generated policies and an
  asynchronous execution model.
- **Built:** C1 (the driver hooks, kfuncs and policies; its headline results, up to 1.76x over
  application-tuned baselines); the SIMT verifier (in bpftime only on unmerged PR #624). **Not in
  the public repository:** warp-leader aggregation, hierarchical maps (the camera-ready describes
  them as implemented; their code was not run, the authors' local trees not checked).
- **Device-side tools** (`results/gpu/callsite-survey-20261113`): 15 programs, 43 map call sites,
  all GPU types except two ordinary-ARRAY sites in a microbenchmark arm; no HASH; every key a
  bounded index.
- **Activity:** last commit 50a51ad (2026-09-24).

### Real applications (`results/gpu/real-scenarios-20261113`, `results/gpu/llama-census-20261113`)

- None of the published work we read measures what share of real workloads these operations take.
- The top-ranked GPU instrumentation scenarios (ranked by the number of tools, not by usage:
  correctness checking, instruction mix, address traces, region timing) first need attach points
  bpftime lacks: any instruction, the effective address.
- On the Orin only an application's own kernels built with PTX can be probed: cuBLAS, cuDNN and
  cuRAND carry PTX only for sm_120/121, and Triton's module loads are not hooked.
- llama.cpp: a 512-token prefill is 444 launches and 192.6M thread executions; decode is 424
  launches and 39.4M thread executions per token. An empty probe costs nothing once patched.
- Agent start-up added 14.4-14.8 s (likely the 10 lazily loaded modules patched again in every
  run, missing the patch cache; not timed per step), outside both directions.

## Earlier versions

The version before the map model was built (2026-11-15 .. 11-29) is in
[06669ffdf](https://github.com/plsy1/bpftime-benchmark/blob/06669ffdf/RESEARCH_DIRECTIONS.md)
(hash map stage one and today's record path in detail). The full record up to 2026-11-14, with the surveys' details, direction 2's layers 2 and 3, the
2026-11-13 paper framing and the watcher measurements, is in
[fce97abb](https://github.com/plsy1/bpftime-benchmark/blob/fce97abb/RESEARCH_DIRECTIONS.md). Raw
results are on the results branch under `gpu/`.
