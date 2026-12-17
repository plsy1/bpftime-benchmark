# SOSP draft: the Jetson to-do list (2026-12-18)

The paper draft's `notes/jetson-todo.md` (plsy1/sosp-2027-draft 27cf756) lists seven items that
need the Orin. User 12-18: pull the draft, read the notes, do them. Sections below follow the
list's numbering.

## Items 1-2: the wait mode against the documented guarantees (code; `item12/`)

gpu-maps fc23b78 (local), bpftime 0324fb65a (submodule moved, local).

1. **Acquire reservation.** The overflow writer's HEAD add is `atom.acquire.gpu` (was
   `relaxed`): the reopen is the crosser's `st.release.gpu` HEAD = 0 after it acquired the host's
   release clear of the doorbell, so a writer's stores into a reused round are now ordered after
   the host's reads of it (PTX ISA 9.5, 8.8-8.9: a relaxed RMW is not an acquire pattern).
2. **Every GPU wait bounded** (CUDA guide 5.9.2: progress guaranteed only within a thread-block
   cluster):
   - the crossing writer's wait for the writers inside its round: at most the wait bound
     (default 1 s); then GONE;
   - a writer's wait for the reopen: at most twice the bound without host progress (BEAT); then
     GONE (the crosser's own waits come first);
   - counters: `DC_TIMEOUTS` (status `OS_TIMEOUTS`);
   - **accounting:** records written into a round that GONE kept from being rung were neither
     delivered nor counted before. They are now counted at exit (`OS_LOST_UNRUNG` = written -
     enqueued - dropped by the host) and included in the stream's drop total, so every attempt
     is delivered or counted. The one exception is a writer that never ends (it is still
     inside its record when the process exits); the test below models it and expects exactly
     that one attempt to be missing.
- Tests (`item12/tests-4words`, `tests-36words`): the suite's cases overflow, slow, stall,
  gone, partial, drop, ptx all PASS as before; new case `unpub` (built with
  `GPU_MAPS_RECWAIT_FAULT=2`: one writer reserves a slot and never publishes) PASS: the crosser
  gave up at the bound (timeouts 1, longest launch 1.004 s), 26,213 records of that round
  counted as lost, delivered + dropped = all attempts but the stalled one. The control (the
  crosser never rings) is still caught, and its 26,214 unrung records are now counted (before:
  missing and uncounted). With 36-word records (mem_trace's size): overflow, slow, unpub PASS.
- bpftime with the new submodule (`item12/build_check.sh`, `out-build-check.log`): the 71
  reference objects' patched PTX identical to the build before, 71 of 71; suites: record
  stream 27/27, other GPU 81/81, no device 1/1, nv_attach 131 of 132 (the known
  `[ptx-failure]` case), as before.
- Not timed here: the drop-mode stream's code is unchanged; the wait mode's cost is measured
  again in item 5 (after the fixes).

## Item 3: device attributes on the Orin (`item3/attrs.c`, `attrs.txt`)

| Attribute | Value |
|---|---:|
| hostNativeAtomicSupported | **1** |
| pageableMemoryAccess | 0 |
| pageableMemoryAccessUsesHostPageTables | 0 |
| concurrentManagedAccess | 0 |
| canMapHostMemory | 1 |
| unifiedAddressing | 1 |
| integrated | 1 |
| directManagedMemAccessFromHost | 0 |

Driver API 13020, sm_87. hostNativeAtomicSupported = 1 is the condition libcu++ states for
concurrent atomics on CPU memory with thread_scope_system; the wait mode's host side uses GCC
`__atomic` loads and stores only (no RMW) on mapped pinned memory.

## Item 7: host-side lines (`item7/`)

- Neutrino: upstream open-neutrino/neutrino 4a82cd2 plus the four smoke-test patches (frozen
  copy `proto/neut-stock`) against the copy that hosts gpu-maps (`proto/neut`); two files differ
  (plus two tool files of ours, `block_sched_stream.py`, `block_sched_nowrite.py`):
  - patcher `probe/cuda.py`: +200 / -4 lines (of the added: 4 blank, 10 comment, 186 code);
  - shim `src/cuda.c`: +276 / -0 (4 blank, 36 comment, 236 code).
  The draft's 149 and 219 were counted at X3; X4-X7 added the sum array, keyed sum, per-thread
  array and hash map paths since.
- NVBit: `tools/gm_common/gm_host.hpp` 112 lines (90 without blank and comment-only lines), plus
  `gm_tool.cmake` 10 lines; the ported tools' storage modes are measurement scaffolding.

## Item 4: lane shards vs one counter per SM vs one counter (`item4/`)

Rules `RULES-sh.md` (written before the runs). Build x5f-5442de08b, PTX overrides of the
sum array's lookup (`make_sh.py`): `same` = lane shards (SM group x 32 + lane, the current
design), `persm` = lane 0 of the SM group (one counter per key and SM group), `one` = shard 0
(one counter per key). Every unit VALID with its override loaded. Two passes s1 / s2.

| Probe, cell | lane shards | per SM | one counter | no probe |
|---|---:|---:|---:|---:|
| constant key, lud (ms added) | +15.3 / +15.3 | **+2.3 / +2.4** | +2.8 / +2.7 | 56.6 ms |
| constant key, llama.cpp tg (throughput lost) | 3.54 / 4.14% | 4.14 / 4.23% | **2.81 / 2.99%** | 65.0 t/s |
| 16 keys per warp, lud (ms added) | +97.4 / +97.2 | +97.1 / +97.3 | +95.7 / +95.4 | 56.6 ms |
| 16 keys per warp, tg (throughput lost) | 31.15 / 30.94% | 30.65 / 31.20% | 29.24 / 29.38% | 65.0 t/s |
| latency histogram, tg (throughput lost) | **16.58 / 16.38%** | 21.72 / 21.04% | 46.67 / 46.21% | 67.0 / 66.4 t/s |
| latency histogram, pp512 (throughput lost) | **0.94 / 1.39%** | 2.93 / 3.08% | 6.63 / 6.29% | 2438 / 2442 t/s |

- **Constant key:** lane shards are the dearest on lud (+15.3 ms against +2.3-2.8): a warp's
  adds to one address are combined into one atomic only when they share the address. Per SM
  takes the whole gain on lud; on tg the three are within about 1 point.
- **16 keys per warp (synthetic):** the three forms are equal within 2 ms / 2 points; this
  probe's cost is not in where the add lands (all three are about 95 ms on lud, six times the
  constant key's lane-shard cost). Why a key read from the thread costs this much is open.
- **A real tool (the latency histogram, keys = log2 buckets that vary per thread):** lane
  shards are clearly the cheapest: on tg 16.4-16.6% against 21.0-21.7% per SM and 46.2-46.7%
  for one counter; on pp 0.9-1.4% against 2.9-3.1% and 6.3-6.6%.
- For the draft's pending box: lane shards are justified by keys that vary within a warp in a
  real tool on this 8-SM GPU (no larger GPU needed for the argument); a key known at patch
  time could collapse to one counter per SM (lud: 15.3 -> 2.3 ms). Choice left to the user.

## Item 5: the 80 GB memory trace, timed (`item5/`)

NVBit `mem_trace` on llama.cpp generation (`mul_mat_vec_q`, 16 tokens, -r 3), NVBit tools
rebuilt on gpu-maps fc23b78 (items 1-2). One process per store per pass, two passes (the
second in reverse order); 802,665,472 records of 36 words per run.

| Store | t/s pass 1 / 2 | Records delivered | Dropped |
|---|---:|---:|---:|
| none (empty probe) | 1.318 / 1.328 | - | - |
| NVBit's channel | 0.1836 / 0.1839 | 802,665,472 | 0 |
| gpu-maps, drop when full | 0.1847 / 0.1833 | 787,231,359 / 787,096,962 | 1.92 / 1.94% |
| gpu-maps, wait when full | **0.1749 / 0.1732** | 802,665,472 | **0** |

- Wait mode: every record delivered in both passes; 15.43 M records went through the
  overflow channel (1,090-1,091 rounds); in pass 2, 11 attempts the stream refused also went
  there. No drop by GONE, none lost unrung; GONE = 1 is the exit's (exit flush done).
- Wait mode is 4.8-5.8% slower than NVBit's channel; drop mode is within 0.6% of it.
- Content: the wait mode's metadata digest and the sum of the addresses' high 32 bits equal
  the channel's; the full checksum differs (address low bits: the wait mode's extra device
  allocation shifts llama.cpp's later buffers, as found 12-17).
- The draft's earlier drop shares (5.3%, 6.1%, single untimed runs) were before the 12-16
  pacing fix; here 1.9% in both passes.

## Item 6: kernelretsnoop and block_sched in one round on one build (`item6/`)

Rules `RULES-d.md` (written before the runs). bpftime `builds/wf-wip` (3198c12ed with gpu-maps
fc23b78), Neutrino hosting gpu-maps from the same commit; llama.cpp graphs off, -r 5. The first
round (d1, d2) is void for the Neutrino items: the harness did not create the trace directory's
parent and every Neutrino item exited at start (`out-d1-failed.log`); passes d3, d4 repeat every
item. Every row below delivered every record (counts equal across stores: rope_norm pp
2,162,688, tg 451,264; mul_mat_vec_q tg 490,975,232), 0 dropped.

Throughput lost against the pass's base (pp 2436 / 2442 t/s, tg 61.3 / 61.7 t/s):

| Tool, kernel, workload | own storage | ours on bpftime | ours on Neutrino |
|---|---:|---:|---:|
| kernelretsnoop, rope_norm, pp512 | 25.75 / 26.07% (bpftime's GPU ringbuf) | **9.35 / 9.26%** | - |
| kernelretsnoop, rope_norm, tg128 | 1.55 / 2.35% | **1.03 / 0.73%** | - |
| block_sched, rope_norm, pp512 | 4.51 / 4.53% (Neutrino) | 2.14 / 1.93% | **1.92 / 2.07%** |
| block_sched, rope_norm, tg128 | 24.75 / 25.93% (Neutrino) | 0.12 / 0.85% | **-0.08 / 0.93%** |
| block_sched, mul_mat_vec_q, tg128 | 62.29 / 62.86% (Neutrino) | **36.57 / 36.66%** | 36.58 / 37.33% |

- The table's rows now come from one round on one build (the draft's kernelretsnoop rows mixed
  two builds; block_sched had one valid pass).
- Drop check: 20 Neutrino-hosted `mul_mat_vec_q` runs (tg, -r 1), each 98,807,808 records
  attempted and delivered, **0 dropped in all 20** (`out-dropcheck.log`). The draft's 4 of 20
  runs dropping 0.7-2.1% were measured 12-15, before the 12-16 delivery pacing fix.
- The kernel names of the bpftime rows (from the objects' sections): block_sched ropek and
  kernelretsnoop attach to `rope_norm<true, false, float, half>`
  (`_Z9rope_normILb1ELb0Ef6__halfEv...`), block_sched mmvq to `mul_mat_vec_q<Q4_K, 1, true, false,
  false>` (`_Z13mul_mat_vec_qIL9ggml_type12ELi1ELb1ELb0ELb0EEv...`), the same kernels as the
  Neutrino rows.
