# Record streams from GPU probes (1527): the current state. Rules, written before any run, 2026-11-28

The user chose record streams as the next direction ("做记录流", 11-28). As for hash maps
(`gpu/hash-current-20261126`), this first round measures today's record path; nothing is designed
or fixed in it. Today's path: map type 1527 (`GPU_RINGBUF_MAP`), written on the GPU by helper 25
(`bpf_perf_event_output`, the trampoline's `_bpf_helper_ext_0025`), read by the syscall server's
`bpftime_syscall_server__poll_gpu_ringbuf_map`.

How these rules were made: four read-only readers (code path, tools and workloads, earlier
results, harness) and a drafted rule set, reviewed by a methodology critic (21 points) and a
completeness critic (22 points); all in `survey/`. This file is the reviewed version: every
critic point is either applied (section 9 lists where) or answered.

- **No fixes this round**, including the defects listed in section 0.
- **Rules before runs.** Changes after a run go into dated addenda, each written before the run it
  governs.
- **Absolute values first, percentages last**, in every table of the result.

Paths: `P` = /home/jetson/src/bpftime-proto-70f7 (branch proto/map-model-70f7bc1f, HEAD
004216068); `W` = /home/jetson/src/bpftime-gpu-work; `R` = /home/jetson/src/results/gpu (branch
benchmark-results/jetson). Tags: [computed] arithmetic for this file; [estimate] a projection;
[choice] a rule picked, not derived; [inferred] read from code, not yet observed in a run.

**Build.** Agent and server come from `P/build-cuda` (libbpftime-agent.so 2026-11-28 16:19:04,
syscall server 16:19:22; HEAD 004216068), set with `GPU_BUILD` in every item (`W/run.sh` would
otherwise run the old 4708f409 candidate). Between 7d02d677 and HEAD only 1533 code changed;
`nv_gpu_ringbuf_map.*`, `gpu_helper_protocol.h` and helper 25 did not. The routing pass leaves a
module alone unless it holds a 1530-1533 map (`P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1054`),
and the record tools declare none. Nothing in `P` is changed or rebuilt during the round.

## 0. Today's record path (read from code; nothing here is measured)

- **The call.** A probe's `bpf_perf_event_output` is a same-module `.func` call to
  `_bpf_helper_ext_0025` (`P/attach/nv_attach_impl/trampoline/default_trampoline.cu:524-585`),
  the only record helper the GPU compile registers (`P/attach/nv_attach_impl/pass/ptxpass_core/src/core.cpp:235-253`).
  Helpers 502-511 (timer, block/thread indices, grid size, SM id, warp id, lane id) are
  `__noinline__` functions too (`default_trampoline.cu:588-690`).
- **One fixed ring per thread index.** The ring is chosen by `getGlobalThreadId()`, the
  launch-linear index z·W·H + y·W + x (`default_trampoline.cu:194-202`). A ring is a 24-B header
  {head, tail, busy, dropped} and max_entries slots of (8 + value_size) bytes
  (`gpu_helper_protocol.h:86-103`). The map reserves
  thread_count × ((value_size + 8) × max_entries + 24) bytes in the shared segment
  (`P/runtime/src/bpf_map/gpu/nv_gpu_ringbuf_map.cpp:11-23`); the agent registers the segment
  with `cuMemHostRegister`, so records live in pinned host memory.
- **Return codes** (positive; `ctx` and `flags` are never read; `:529-585`):

  | return | case | counted in `dropped`? | where |
  |---|---|---|---|
  | 1 | the map is not 1527 | no; prints a GPU `printf` on every call | :533-537 |
  | 1 | tid >= max_thread_count | no, nothing at all (silent) | :538-543 |
  | 3 | data_size > value_size | yes | :550-553 |
  | 2 | busy-word CAS failed (another writer on this ring) | yes | :554-559 |
  | 2 | ring full (tail - head >= entries) | yes, then `atomicExch` releases busy | :560-568 |

  The three counted cases share one uint32 per ring. A program testing `< 0` takes every loss as
  success.
- **A successful write**, in order: CAS on busy, `membar.gl`, volatile loads of tail and head, a
  byte-by-byte copy of the 8-B size word and of data_size bytes (`simple_memcpy`, `:188-192`),
  `membar.sys`, a volatile store of tail+1, `membar.gl`, `atomicExch` on busy (`:574-584`). In
  the shipped PTX: 1 `atom.cas.b32`, 2 `ld.volatile.u64`, 2 `membar.gl`, 1 `membar.sys`,
  8 + data_size byte stores, 1 `st.volatile.u64`, 1 `atom.exch.b32`, all on registered host memory
  (`P/attach/nv_attach_impl/trampoline_ptx.h:2065-2180`).
- **Thread count.** `BPFTIME_MAP_GPU_THREAD_COUNT` in the server's environment, else the
  attribute's default, 1,024 (`P/runtime/src/handler/map_handler.cpp:1107-1117`). The server logs
  "has space for thread count <requested>" before constructing; on Boost `bad_alloc` it halves
  and retries, then logs "Clamped GPU ringbuf thread count from R to N" (`:1589-1616`). A request
  above the whole segment may throw something other than `bad_alloc` and fail without halving
  [inferred]; pre-check P2 settles it.
- **Creating a 1527 map makes a CUDA context in the loader** (`cuCtxCreate`, `:1574-1587`).
- **Drain.** The tool finds `bpftime_syscall_server__poll_gpu_ringbuf_map(int mapfd, void *ctx,
  void (*fn)(const void *, uint64_t, void *))` with `dlsym`
  (`P/runtime/syscall-server/syscall_server_main.cpp:744-758`). `drain_data`
  (`nv_gpu_ringbuf_map.cpp:56-104`) walks every one of thread_count headers on every call, passes
  each record as (data, size) only (no thread index, no sequence, no drop count), thread-major,
  and stores head after each record. It takes no lock: several pollers on one map are unsafe by
  construction. Drops reach the tool only as a server log line, "the GPU dropped N records since
  the last poll (M in all)"; `dropped` is read with relaxed loads while the GPU adds with
  gpu-scope atomics, so only the count after the final drain is used here. 1527 has no epoll and
  no `bpf()` view (lookup, update, delete, next_key return ENOTSUP, `:110-137`).
- **The examples** (`P/example/gpu/kernelretsnoop`, `kernel_trace`): kernelretsnoop declares a
  1024-B value and 16 entries, writes a 56-B record per thread exit, and sleeps 10 ms, then polls,
  in a loop; neither example drains once more at exit, so records left in the rings at exit are
  neither delivered nor counted.
- **The harness has no record consumer.** `W/proto/tools/pt_loader.c` never polls and would look
  up every key of a 1527 map at exit.

## 1. What is already known and not measured again

| what | figure | source | use here |
|---|---|---|---|
| Unit tests of helper 25 on 64 threads | drain once, head = tail after a drain, drop-newest (6 written, 4 kept, dropped 2), oversize counted and clamped | `P/runtime/unit-test/cuda` `[cuda-ringbuf]` | k1 adds scale and the real attach path |
| Upstream "GPU Ringbuf" micro on old bases | dev 34.4-214.4 µs per launch | `R/compare-20261110/summary.md:7-11,32-37` | not re-run |
| Sampling probe, thread 0, 201 launches | 186 delivered + 15 counted = 201 | `R/fixes-20261109/protocol/README.md:99-103` | accounting at small scale |
| Hand-written record pieces on empty kernels (not helper 25) | 32-B per-warp record with `membar.sys` 10.06 ns per warp (registered), 7.98 (device); unfenced 1.61 / 1.50; `membar.sys` 6.9 ns, `membar.gl` 1.0 ns per warp; per-lane add on its own word 0.291 ns (registered) vs 0.057 (device) | `R/step0-checks-20261115/README.md:47-50,68-73`; `R/step0b-checks-20261116/README.md:23,46-55` | what a redesigned writer could reach; read beside the overrides (Q3) |
| Batching many warps behind one `membar.sys` | 10.6 ns per warp record (one fence each) to 3.3-3.8 ns at 384-1,536 warps per fence | step0b C4 | the same |
| `bpf()` drain of an ARRAY, one reader | about 7.18M 40-B records/s | step0 e6 | not 1527's drain; Q8 measures `drain_data` |
| Segment limits | 2,047 MiB registers, 2,048 MiB fails | step0 README:105 | the cap in section 4 |
| Exact thread counts | rms_norm p32: 45 launches, 512-16,384 threads, 705,536 per run; RoPE-K pp512: 22 x 524,288 = 11,534,336 per run; mmvq tg128: 7,040 launches, 262,144-720,896, 3,137,339,392 per run; four-kernel leader 78,202 per tg process | `R/llama-census-20261113/census/*-graph.csv`, README:66-79; S8 `analysis-add3.txt` | expected attempts |
| Default 1,024 slots of a per-thread map | 99.60% of rms_norm pp512 threads not counted | census README:66-79 | the silent class, now for 1527 |
| The rate filter alone | 16.2-16.3% of tg128 | `R/hash-current-20261126/README.md:69` | why tg and ldr items have their own zero points |
| gpu_ext on an RTX 5090 | warp-leader RoPE-K on 1527: 90.7% throughput loss, 892 MiB for 22 MiB of records; per-warp device array 5.4-5.6% | RESEARCH_DIRECTIONS (origin/main) 61-69; `R/buffer-survey-20261111/notes.txt:135-152` | context for the pp cell only; no verdict (Q7) |

From the census rows [computed]: rms_norm p32 = 43 launches of 16,384 threads and 2 of 512 (the
only two-size split of 705,536 over 45 launches with those bounds; the p32 raw run checks it), so
per process (warm-up + 5 runs = 6 runs) a thread index below 512 writes 270 times and one from 512
to 16,383 writes 258 times. RoPE-K pp512: every index below 524,288 writes 132 times per process.

## 2. Questions and rules

**Q1. Accounting and integrity.** Does every helper-25 call end as exactly one of delivered, counted
drop or silent, each record delivered once, whole, and in order per thread?
- Measured by k1 (pt_victim, untimed, `REC_CHK`) and by the content checks of every item.
- k1 records are 32 B: word 0 = tid | SM << 32 | warp slot << 40 | lane << 48 | kernel << 56;
  word 1 = globaltimer; word 2 = a per-tid sequence number from a 1512 counter (atomic add with
  fetch); word 3 = check = word 0 ^ word 1 ^ word 2 ^ 0x5a5a5a5a5a5a5a5a.
- **Rules (k1):** chk words per kernel (probe runs, ret 0, 1, 2, 3) give ret0 + ret1 + ret2 + ret3 =
  attempts, and probe runs = threads × launches separately (for the warp-leader item, attempts =
  leaders). Delivered = ret0; the final "(M in all)" = ret2 + ret3; ret1 = the predicted silent
  count (section 3.2). Per tid: sequence numbers delivered are 0, 1, 2, ... with gaps only where
  drops are counted for that tid, no repeats; the check word holds; word 1 is non-zero; tids never
  decrease within one poll (this also checks that the tool's tid equals the ring index); for
  drop-by-construction items the delivered records are each tid's first `entries` attempts
  (drop-newest). Any failure is a finding and is reported before any cost.
- **Rules (timed items):** delivered + M + predicted silent = expected attempts; the remainder is
  reported as "unaccounted N of E" and must be 0. Per tid in delivery order: word 1 strictly
  increasing, no repeated (tid, word 1), tids non-decreasing within a poll, tid < thread_count, size
  = the data size. A missing drop line where drops are expected (> 0) makes the item invalid, not 0.
- **"Left in the rings" is 0 by construction** (the final drain ends with a poll that returns 0);
  it cannot be read through the API.

**Q2. Concurrent writers on one ring.** Two launches whose threads share indices, running at once
(two streams; `docs`: "slots belong to a thread index").
- Measured by k1's two-stream item (`pt_victim2`, section 3.2): never-full by construction, so
  every ret 2 is a busy collision; plus one untimed llama check (ldr-go, section 3.3).
- **Rule:** report collisions per attempt and whether delivered + collisions = attempts; 0 in
  pt_victim2 is reported as "none observed at that overlap", with the measured overlap (the two
  streams' kernels' start and end globaltimers, recorded by the tool).

**Q3. Cost of a successful record, and its parts.** On rms_norm p32 (llama.cpp), never-full by
construction (288 entries, drained at exit):
- rec − none = helper 25 per record (and the record's stack stores if P1 finds them sunk into the
  never-taken branch in none).
- Parts, by overrides of rec's patched PTX (P6): o-nosys (`membar.sys` removed), o-word (the byte
  loops replaced by three 8-byte stores for the size word and the 16-B record), o-nolock (CAS and
  exchange removed), o-ret (helper 25 returns 0 at entry: the call alone). Each part = rec − o-x.
- Reported per record in ns per attempt over a run [(s per run(X) − s per run(Z)) / attempts per
  run], with the resolution of section 5. None of the parts is expected to add up to the whole
  (the fence's cost depends on outstanding stores); no rule on the sum.

**Q4. Cost of a dropped call and of a silent call.** p32 drop1 (1 entry, at exit) and drop16
(16 entries, at exit): both drop-dominated with exact counts (3.3); silent (thread_count 32).
- drop-path cost per attempt = (drop16 − none) and (drop1 − none) per attempt, stride 408 B and
  48 B; with the write path's share removed using Q3's per-record figure
  [(cost − delivered × per-record) / dropped], stated as [computed].
- silent-path cost per attempt = (silent − none) per attempt (8,640 of 4,233,216 attempts write).

**Q5. Placement, rate, record size and stride** (p32, all never-full, at exit):
- entry vs exit: (rec-te − none-te) vs (rec − none). Entry coverage: rec-te must deliver exactly
  4,233,216 records (only exit probes were count-checked before, census README:66-79).
- warp leader: (rec-w − none-w) per attempt and per thread execution.
- size: sz16v128, sz56, sz128 (records of 16, 56, 128 B into one map of 128-B values, 288
  entries): ns per byte = slope over the three; the intercept is reported too.
- stride: sz16v128 vs rec (16-B records into 128-B vs 16-B values: 39,192 vs 6,936 B per ring).
- **Rule:** a difference smaller than the resolution is reported as "within resolution".

**Q6. The consumer.**
- p32 rec-live − rec: the live consumer's effect at a fixed layout (both never-full; rec-live polls
  every 10 ms). decl-live − decl: polling empty rings.
- Part D (no victim): the idle poll's time per call against thread_count and ring stride; the
  loader's thread CPU per second.
- The final drain (p32 rec, about 4.23M records at exit): records per ms, with the light callback.
- In every live item: polls, polls with records, the largest number of records in one poll, poll
  time median and p99, the polling thread's CPU time per wall second and per delivered record.
- **Rule:** report; an interval I is "kept" at thread_count N if the in-run p99 poll time at N is
  below I (part D is an idle lower bound).

**Q7. Completeness and cost at the examples' settings and out of the box.**
- krs-def (p32, pp): kernelretsnoop's map and record (1024-B value, 16 entries, 56-B record), the
  default thread count (no environment), 10 ms sleep-then-poll: delivered / dropped / silent.
- ex, ex-1ms (p32) and rec-ex (pp): 16-B records, 16 entries, thread_count large enough
  (16,384; 524,288), polled every 10 ms (1 ms).
- rec-w (pp, tg), rec-gx (pp: gpu_ext's warp-leader setting, 32-B records, 44 entries).
- Reported per cell with the split base / empty / decl / none / rec in s per run, per attempt and
  per delivered record; the percent loss against base is given last, with the base rate named.
  gpu_ext's figures are quoted beside the pp cell as context; no verdict rule (different
  hardware, implementation and configuration).
- "Keeps up" = dropped 0 and silent 0 in both passes; otherwise the shares are reported.

**Q8. Memory and start-up.**
- Reserved bytes (formula at the effective thread_count) and the minimum segment that holds them
  (P2) are the provisioning cost (pinned memory); MemAvailable is compared only between items with
  equal segments; the loader's VmRSS, RssAnon, RssShmem at ready and at exit.
- load_ms (around `bpf_object__load`) against reserved bytes (part D, every cell).
- **Rule:** an item whose effective thread_count differs from the request is invalid (effective =
  requested iff no "Clamped" line and no "Unable to allocate map" line).

**Q9. Demand per SM and warp slot** (what a hardware-sized ring must absorb).
- From p32 rec-raw (untimed; all 4.23M records, each carrying SM, warp slot and lane): per SM and
  per (SM, warp slot), records per launch and per 1 ms and 10 ms window of GPU time (peak, median);
  the per-slot ring size that would have kept drops at 0 with a drain every 1 ms and every 10 ms
  [computed].
- pp and tg: the same quantities [computed] from the census (threads per launch, launches, GPU
  time), assuming records spread evenly over the 8 SMs; stated as an estimate.
- Whether slots change between a thread's entry and exit is not asked (step0 check 1 measured
  stability; no such probe pair is run).

**Q10. Sizing behaviour (P2).** What a too-large request does: created, halved with "Clamped", or
refused; RESEARCH_DIRECTIONS (origin/main:45) is corrected to what is observed.

**Q11. A sparse record.** ldr (tg128, four kernels, global thread 0 of each launch, 78,202 per
process, never-full): (ldr − ldrf) per call, with its resolution (about 1.2 µs per call from
S8's spread [computed]). This is the cost of one `membar.sys` record on a launch's path.

## 3. Items

### 3.1 The tool (`W/proto/rec/pt_rec.bpf.c`)

- Exit probe (kretprobe) by default; `REC_ENTRY` makes it an entry probe (kprobe).
- Rates: `REC_THREAD` every thread; `REC_WARP` lane 0 (helper 511); `REC_LEADER` global thread 0.
- Modes: `REC_DECL` the probe returns at once and the 1527 map is declared; `REC_NONE` the record
  is built and helper 25 sits behind a branch that is never taken (`word 1 == 0`; globaltimer is
  never 0); `REC_REC` the call is made. `empty1` (`W/proto/tools`, `PT_EXIT_ONLY`, no map) is the
  probe floor.
- The record (timed items): 16 B, word 0 = tid | SM << 32 | warp slot << 40 | lane << 48 | kernel
  << 56, word 1 = globaltimer; tid is the 3-D formula of `getGlobalThreadId` from helpers 503, 504,
  505, 508; SM, warp slot and lane from 509, 510, 511. Every item that builds a record calls the
  same eight helpers. `REC_SZ` 56 or 128 pads with zeros. k1 adds words 2 and 3 (Q1).
- Map: `REC_VS` value size, `REC_MAX` entries (all value sizes multiples of 8).
- `REC_CHK` (k1 only): per kernel, words in a 1503 array (created as 1513) for probe runs and ret
  0-3, and the 1512 sequence counter.

### 3.2 k1: pt_victim, untimed (segment 512 MiB [choice], thread_count 131,072 unless stated)

Sizes: D16 = `pt_victim 16 0` (16 launches of pt_kdiv, 391 × 256, divergent exits: 1,601,536
attempts, 16 per tid); G8 = `pt_victim 0 8` (16 launches of pt_kflat through a graph, 300 × 48:
230,400 attempts, 16 per tid). Warp leaders: 3,128 per pt_kdiv launch, 600 per pt_kflat launch.

| item | map (value, entries) | drain | expected delivered / dropped / silent, D16 | G8 |
|---|---|---|---|---|
| k-rec | 32, 16 | at exit | 1,601,536 / 0 / 0 | 230,400 / 0 / 0 |
| k-live | 32, 16 | every 1 ms | 1,601,536 / 0 / 0 | 230,400 / 0 / 0 |
| k-te (entry) | 32, 16 | at exit | 1,601,536 / 0 / 0 | 230,400 / 0 / 0 |
| k-w (lane 0) | 32, 16 | at exit | 50,048 / 0 / 0 | 9,600 / 0 / 0 |
| k-drop1 | 32, 1 | at exit | 100,096 / 1,501,440 / 0 | 14,400 / 216,000 / 0 |
| k-silent (thread_count 32) | 32, 16 | at exit | 512 / 0 / 1,601,024 | 512 / 0 / 229,888 |
| k-over (40-B record) | 32, 16 | at exit | 0 / 1,601,536 / 0 | 0 / 230,400 / 0 |

- **k-2s (Q2):** `pt_victim2 2s 64`, a copy of pt_victim with one more mode: a spinning kernel
  (300 × 48 threads, each spins about 50 µs on clock64) launched 64 times on each of two
  non-blocking streams, alternately; thread_count 16,384, 32-B records, 128 entries (16,384 ×
  5,144 B = 80.4 MiB [computed]), at exit. Expected: delivered + ret 2 = 1,843,200 (2 × 64 ×
  14,400), every ret 2 a collision. The tool's chk words also record per stream the first and last
  globaltimer seen, to show the overlap.
- **P3 (the drop line on an exact case):** k-drop1 D16's last "(M in all)" must equal chk ret 2 +
  ret 3 = 1,501,440. If not, drops on llama.cpp are reported as "not available" and Q1 there is
  unchecked.

### 3.3 llama.cpp cells (timed)

TinyLlama Q4_K_M, llama-bench `-r 5` with warm-up, `-o json`, graphs on as built, llama.cpp
7874988; segment 1,024 MiB in every cell [choice: one size, so MemAvailable compares]; all records
16 B unless stated. Base runs llama.cpp without the agent (the loader runs, as in S8).

**p32: rms_norm, `-p 32 -n 0`, thread_count 16,384, 4,233,216 attempts per process (warp leaders
132,288).** "288" = 16-B values, 288 entries (6,936 B per ring, 108.4 MiB); never-full since
270 ≤ 288.

| item | mode, map | drain | expected delivered / dropped / silent [computed] |
|---|---|---|---|
| base | no agent | - | - |
| empty | empty1 | - | - |
| decl | decl, 288 | at exit | 0 / 0 / 0 |
| decl-live | decl, 288 | 10 ms | 0 / 0 / 0 |
| none | none, 288 | at exit | 0 / 0 / 0 |
| rec | rec, 288 | at exit | 4,233,216 / 0 / 0 |
| rec-live | rec, 288 | 10 ms | 4,233,216 / 0 / 0 |
| o-nosys, o-word, o-nolock | rec's PTX with the override (P6) | at exit | 4,233,216 / 0 / 0 |
| o-ret | rec's PTX, helper 25 returns 0 | at exit | 0 / 0 / 0 |
| drop1 | rec, 16-B values, 1 entry (0.75 MiB) | at exit | 16,384 / 4,216,832 / 0 |
| drop16 | rec, 16-B values, 16 entries (6.4 MiB) | at exit | 262,144 / 3,971,072 / 0 |
| silent | rec, 288, thread_count 32 | at exit | 8,640 / 0 / 4,224,576 |
| none-te, rec-te | entry probe, 288 | at exit | rec-te: 4,233,216 / 0 / 0 |
| none-w, rec-w | lane 0, 288 | at exit | rec-w: 132,288 / 0 / 0 |
| sz16v128, sz56, sz128 | rec, 128-B values, 288 entries (612.4 MiB); records 16, 56, 128 B | at exit | 4,233,216 / 0 / 0 |
| krs-def | rec, 1024-B values, 16 entries, 56-B record, no thread-count variable (1,024: 16.1 MiB) | 10 ms | silent 3,962,880; delivered + dropped = 270,336 |
| ex | rec, 16-B values, 16 entries | 10 ms | measured (mixed) |
| ex-1ms | as ex | 1 ms | measured (mixed) |

24 items. "rec-raw" is one more, untimed run of rec that writes every record to a file (Q9); it
runs once, outside the passes.

**pp: RoPE-K, `-p 512 -n 0`, thread_count 524,288, 69,206,016 attempts per process (leaders
2,162,688), at most 132 per tid.** All agent items poll every 10 ms.

| item | mode, map | memory [computed] |
|---|---|---|
| base, empty | | |
| decl, none | 16-B values, 16 entries | 204.0 MiB |
| rec-ex | rec, the same map | 204.0 MiB |
| none-w, rec-w | lane 0, the same map | 204.0 MiB |
| rec-gx | lane 0, 32-B record and value, 44 entries (gpu_ext's) | 892.0 MiB |
| krs-def | as p32's krs-def | 16.1 MiB; silent 69,070,848 [computed] |

9 items. Never-full needs 132 entries, 1,596 MiB with llama.cpp beside it: not run [choice].

**tg: mul_mat_vec_q, `-p 0 -n 128`, thread_count 720,896, 15,711,207,424 per-thread attempts
per process (leaders 490,975,232).** All agent items poll every 10 ms; 16-B values, 16 entries
(280.5 MiB).

| item | |
|---|---|
| base, empty, decl | |
| none-w, rec-w | lane 0 |
| none-t, rec-t | every thread, only in passes t1 and t2 if the gate (5.4) passes |

**ldr: tg128, four kernels (pt_common.h's LLAMA4 set), global thread 0 of each launch, thread_count
1, 16-B values, 131,072 entries (3.0 MiB), at exit; 78,202 records per process.**

| item | |
|---|---|
| ldrf | none, leader |
| ldr | rec, leader |
| ldr-go (untimed, after the passes) | ldr with `GGML_CUDA_GRAPH_OPT=1`: any drop is a collision (Q2); reported with whether llama.cpp ran streams concurrently (not provable from its default log; stated) |

tg's base serves ldr (same workload).

### 3.4 Part D: the consumer alone

Loader with a decl object and no victim, 20 s, sleep-then-poll every 10 ms; thread_count 16,384,
65,536, 131,072, 524,288, 720,896; layouts 16-B values × 16 entries (408 B per ring) and
32-B × 44 (1,784 B): 10 items. Segment 1,024 MiB (the 1,784-B layout at 720,896 is 1,226.5 MiB:
that point is skipped and stated).

### 3.5 Memory per layout [computed: thread_count × ((value + 8) × entries + 24)]

| layout | bytes per ring | 16,384 | 131,072 | 524,288 | 720,896 | 4,194,304 (largest launch) |
|---|---:|---:|---:|---:|---:|---:|
| 16-B, 16 entries | 408 | 6.4 MiB | 51.0 MiB | 204.0 MiB | 280.5 MiB | 1,632 MiB |
| 16-B, 288 entries | 6,936 | 108.4 MiB | 867 MiB | 3,468 MiB | 4,769 MiB | 27,744 MiB |
| 32-B, 44 entries | 1,784 | 27.9 MiB | 223.0 MiB | 892.0 MiB | 1,226.5 MiB | 7,136 MiB |
| 1024-B, 16 entries | 16,536 | 258.4 MiB | 2,067 MiB | 8,268 MiB | 11,368 MiB | 66,144 MiB |

For comparison [computed]: one 408-B ring per warp slot (8 SMs × 48) = 156,672 B; per SM = 3,264 B.

## 4. Infeasible or not run

- The cap is the 2,047 MiB registration limit, then the board's memory (no swap; about 3.9 GB
  available on 11-28 with nothing running).
- kernelretsnoop's layout at 131,072 threads or more; 16-B × 288 at 131,072 or more; any layout at
  the largest launch (4,194,304) above 16-B × 16: over the cap or the memory.
- RoPE-K never-full (132 entries, 1,596 MiB): not run [choice].
- Per thread on every kernel: computed rows only (192.56M records per pp512 run).
- `REC_CHK` on llama.cpp: side counts in registered memory would dominate (S8 addendum 1); counts
  there come from the loader and the census.

## 5. Metrics

- **Throughput:** median `samples_ts` per item; s per run = tokens / t/s. Runs per process: 6
  for p32 and pp, 5 + 1/128 for tg (warm-up included in attempts, not in timing: attempts per
  timed run = attempts per process / runs per process).
- **Per attempt:** (s per run(X) − s per run(Z)) / attempts per run. Per delivered record where
  dropped = silent = 0.
- **Resolution (llama.cpp):** for each cell, the larger of (a) the spread of base's 5 samples
  within a pass and (b) the difference of base's medians between passes, in s per run, divided by
  the attempts per run of the item; per item also its own within-pass spread. A difference below
  resolution is "within resolution".
- **Completeness:** delivered = the loader's count; dropped = the last "(M in all)" after the
  final drain; silent = predicted (3.3); unaccounted = expected − delivered − dropped − silent.
- **Memory:** reserved bytes; segment size (client.log "Registered shared memory"); MemAvailable
  before, after and the minimum from a 1 s sampler; loader VmRSS/RssAnon/RssShmem at ready and exit
  (RssShmem counts the segment).
- **Consumer:** per poll CLOCK_MONOTONIC around the call; the polling thread's
  CLOCK_THREAD_CPUTIME_ID; polls, polls with records, most records in one poll, rings with records
  per poll (counted as tid changes in thread-major order), median and p99 poll time.
- **Final drain:** records and ms of the drain after SIGINT, with the light callback (counts and
  per-tid checks only).
- **Start-up:** load_ms; server timestamps; walls reported only.
- **Board:** cpu5 cur/min, GPU, EMC (`/sys/class/devfreq/bwmgr/cur_freq`) before every item.

## 6. Validity, order, passes, time

### 6.1 Every timed item

- Clocks before every item: cpu5 cur and min 1728000, GPU 1020000000, EMC equal to its value at
  the pass start (3199000000 on 11-28); otherwise the pass stops.
- apt's daily services idle (wait at most 40 min).
- Each pass under `timeout -k 30 10800 flock -o <scratchpad>/gpu.lock bash <driver> <PASS>`.
- Before a pass: no llama-bench, pt_victim, pt_loader or example process; no `bpftime*` segment in
  /dev/shm (root-owned included); nothing else on the GPU.
- Items shuffled per pass (seed = the pass label); board state logged before and after each.
- MemAvailable − segment ≥ 1,024 MiB before an item, else it is skipped and reported.

### 6.2 Validity of a run (an invalid run is excluded and reported, not re-run in that pass)

1. client and server rc 0, no timeout.
2. Attach proof: "[ptxpass] kretprobe: matched=" (or kprobe_entry for entry items) and "loaded the
   patched image of the fatbin" naming the probed kernel(s).
3. The segment line equals the requested segment.
4. Effective thread_count = requested (Q8 rule); no routing or "Device hash maps in" lines.
5. Record items deliver > 0 (except o-ret); none, decl, empty, o-ret deliver 0 with no drop line;
   no "more than ... records apart" or "record of ... bytes" warnings.
6. llama.cpp: `samples_ts` with 5 values.
7. The loader's rec.json shows the final drain ended with a poll that returned 0.
8. Override items: "PTX override" in client.log, as many times as dumped modules were replaced.
9. Q1's counts (a count failure in a timed item is a finding; its cost figures are not used).

### 6.3 Untimed pre-checks, each with its consequence

- **P1. Code shape.** One p32 run each of none and rec with `BPFTIME_CUDA_PTX_DUMP_DIR`; ptxas
  sm_87 on both. Recorded: whether helper 25 stays a call; whether none's record stores sit on
  the fall-through path or were sunk into the never-taken branch. Consequence: Q3's definition of
  rec − none is stated accordingly; nothing is rebuilt.
- **P2. Sizing (Q10).** Loader only, 128 MiB segment: (a) a 1527 that fits (16,384 × 408 B);
  (b) a 64 MiB ARRAY declared first, then a 1527 of 80 MiB (205,600 × 408 B), more than is left;
  (c) a 1527 of 155.6 MiB (400,000 × 408 B), more than the segment. Recorded: created, clamped, or
  refused, and the log lines (also that warnings reach server.log).
- **P3.** In k1 (3.2).
- **P4. Ready wait.** rec-gx's 892 MiB map under the new runner: the victim starts only after the
  loader printed "ready".
- **P5. Memory with llama.cpp.** One pp rec-gx run: rc 0 and minimum MemAvailable ≥ 512 MiB
  [choice]; otherwise rec-gx leaves the matrix (addendum).
- **P6. Overrides.** From P1's rec dump: the four edited PTX files; ptxas sm_87 accepts each; one
  run each shows "PTX override" and, except o-ret, delivers 4,233,216 records with intact content.
  An override that fails any of these leaves the matrix (stated).

### 6.4 Order

1. Build tools, loader, runner, scripts. P1, P2, P6's edits.
2. k1 (with P3), part D, rec-raw, P4, P5, P6's runs.
3. l1, l2: the p32, pp, tg and ldr items in one shuffled list per pass (40 items).
4. The gate for tg per thread: c = drop16's per-attempt cost over none (p32, l1 and l2, the
   larger); Δ = c × 3,137,339,392 per run; projected item wall = 64 s + 5.008 × (1.88 s + Δ). t1
   and t2 (none-t, rec-t) run only if the projection is ≤ 1,800 s [choice]; otherwise Δ is reported
   as [computed].
5. ldr-go; analysis; README; results under `R/rec-current-20261128/`.

### 6.5 Bounds and estimate

- pt_victim items: outer 420 s. Part D: 120 s. llama.cpp items: outer 2,400 s (server 2,300,
  victim 2,200). A pass: 10,800 s.
- Estimate [estimate]: pre-checks and k1 about 25 min; part D 5 min; l1 and l2 about 55 min each
  (p32 24 × 41 s, pp 9 × 165 s, tg 5 × 70 s, ldr 2 × 120 s); t1/t2 up to 60 min if the gate
  passes. About 2.5 h without t1/t2.

## 7. What is built (`W/proto/rec/`; bpftime and llama.cpp unchanged)

1. `pt_rec.bpf.c` (3.1) and `build_rec.sh` (one line per object).
2. `pt_loader_rec.c` from pt_loader.c: 1527 skipped in the exit dump; `PT_DRAIN_US` (0 = only at
   exit; else sleep that long, then poll, as the examples); the light callback (counts, per-tid
   last word 1 and last sequence, order and check-word checks, rings per poll); `PT_REC_RAW=path`
   writes every record (rec-raw and k1 only); poll and thread-CPU statistics; load_ms;
   VmRSS/RssAnon/RssShmem; on SIGINT the final drain (polls until one returns 0, at most 1,000);
   rec.json. No file opened before `bpf_object__load`.
3. `pt_victim2.cu`: pt_victim plus the two-stream mode.
4. `run_rec1.sh`: run.sh, waiting for "ready" in server.log (at most 120 s) instead of 1 s of
   quiet, sampling MemAvailable every second, logging EMC.
5. Drivers `run_rec_k1.sh`, `run_rec_d.sh`, `run_rec_llama.sh`; analyzers `analyze_rec_k1.py`,
   `analyze_rec_llama.py`, `analyze_rec_d.py`, `analyze_rec_raw.py`.

Hazards: the run.sh default build (GPU_BUILD set); flock without `-o` (fd shift, PTX sha change,
overrides not applied: validity 8 catches it); the ready race with large maps (run_rec1.sh);
`BPFTIME_MAP_GPU_THREAD_COUNT` sizes every per-thread map (only k1's 1512 counter besides 1527;
k1's thread counts cover it); a non-1527 map passed to helper 25 printfs on every thread (the tool
passes only its 1527).

## 8. Known limits

- One board, one build. pt_victim is used for counts only; no pt_victim timing this round (the
  slopes' resolution, 8.6-127 ns per record [estimate], is far coarser than p32's).
- Drops are counted per ring without a reason; outside k1-2s and ldr, ret 2 is not split into
  full and busy.
- Mixed-regime items (live drains that drop) give per-attempt costs that mix write and drop.
- Silent losses on llama.cpp are predicted from the census, not counted.
- Not measured: record latency (globaltimer to a CPU clock is undocumented), several consumers,
  pinned consumers, preemption other than what runs here.
- The 1,800 s gate, the 512 MiB and 1,024 MiB memory margins and the segment size are choices.

## 9. Critic points and where each is answered

Methodology (`survey/crit1.json`): 1 → Q9 and the record's SM/warp/lane; 2 → Q3 overrides;
3 → Q5 size on one map and a separate stride pair; 4 → silent at thread_count 32 (Q4, k1);
5 → zero points with the same drain mode, rec-live (Q6); 6 → Q2 k1-2s and ldr-go, ldr framed as a
sparse record (Q11); 7 → Q1 sequence and check words, per-poll order, drop-newest; 8 → Q7 units and
no verdict; 9 → Q8 rule; 10 → P1; 11, 12 → pt_victim untimed (8); 13 → section 0; 14 → section 0
(final count only); 15 → sleep-then-poll, examples' missing final drain (0); 16 → empty items in
every cell; 17 → part D 1,784-B layout and rings per poll; 18 → section 1 and P2's ARRAY;
19 → 6.4's formula; 20 → Q1 attempts vs probe runs; 21 → section 0 facts.
Completeness (`survey/crit2.json`): 1 → silent at 32; 2 → Q5; 3 → empty items; 4 → drop-path
strides stated, write share removed [computed] (Q4); 5 → p32 never-full at 288 used for every path,
stride pair in Q5; 6 → rec-live, decl-live; 7 → pt_victim untimed, llama resolution (5); 8 →
predicted silent, unaccounted; 9 → P1 mandatory; 10 → empty1 as the floor; 11 → no krs layout
comparison on the drop path (dropped); 12 → no verdict; 13 → overrides; 14 → in-run p99 (Q6);
15 → resolution (5); 16 → Q8; 17 → "left" by construction, order per poll; 18 → section 0;
19 → items without a question removed (rec-t-live, base-ng); 20 → Q8 provisioning; 21 → per
delivered record, light callback; 22 → EMC.

## Addendum 1 (2026-11-28, saved before pre3, which started 22:26; before the timed passes)

Written after the untimed pre-checks P1, P2, P6, P3/k1, part D, rec-raw and the pp half of P4/P5
(passes `pre1`, `pre2`), and after a second review of these rules (three lenses, each finding
checked by a skeptic: `survey/review2-raw.json`; 11 of 14 findings upheld). Changes:

1. **Resolution (section 5) is redefined.** llama-bench's first timed sample is 17-20% slow in
   every earlier p32 pass (S8 l1-l6: 0.80-0.83 of the median), so a 5-sample range measures that
   sample, not the noise (7.0-8.2 ns per attempt). Resolution of a difference X − Z is now the
   largest of, each divided by the attempts per run: (i) base's median shift between passes;
   (ii) X's and Z's own median shifts between passes; (iii) max − min of samples 3-5 of X, of Z
   and of base; (iv) the difference between the cell's two A/A zero points in the same pass
   (below). Medians stay over all 5 samples. The ratio of samples 1 and 2 to the median is
   reported per item as its own observation. Q11's resolution follows the same formula. Section
   8's "far coarser than p32's" is withdrawn until the passes give p32's figure.
2. **A/A zero points:** each cell runs its zero point twice per pass: p32 `none-aa`, pp
   `none-aa`, tg `none-w-aa`, ldr `ldrf-aa` (same objects as none, none, none-w, ldrf).
3. **Q4, drop path:** in drop1 and drop16 every write happens in llama-bench's warm-up (each
   thread index writes 43-45 times per run, the rings hold 1 or 16), so the 5 timed runs are all
   drops. The cost per drop is (drop − none) per attempt directly; the write-share subtraction is
   dropped. The drop-newest content check stays.
4. **pp gets `none-gx`** (lane 0, the 32-B × 44 map, 32-B record, 10 ms polls), the zero point of
   rec-gx; none-gx − none-w is reported as the layout, poll and record-build term.
5. **Q9 for pp and tg** is computed from the per-launch start and end times in the nsys census
   databases (`W/llama/census/*-graph.sqlite`), not from the CSV aggregates (they hold no times):
   records per wall-time window (1 ms, 10 ms) and per launch, spread evenly over SMs and slots
   [assumption, stated]. For pp the binding figure is records per launch per SM and slot: no 1 or
   10 ms drain fits inside a 72 µs RoPE-K launch.
6. **k-2s as built and run in pre2** (it ran before this text; the earlier text in 3.2 is
   replaced): `pt_victim2 2s 256`: pt_kspin, 8 blocks × 48 threads (one block per SM, so both
   streams are resident), each thread spinning 50 µs from its own start, 256 launches on each of
   two non-blocking streams; thread_count 512, 32-B records and values, 512 entries: 513 × (40 ×
   512 + 24) B = 10.0 MiB; 196,608 attempts, 512 per thread index, never full, so every ret 2 is a
   busy collision. The victim's printed overlap is block 0's spin interval (thread-0 stamps, without
   the exit probe and the other blocks): context only, not a bound. The per-stream chk sentence is
   dropped (one kernel symbol). Sequence numbers are checked as a set (no repeats), not in order.
   Added: the distribution of gaps between consecutive records of one thread index (word 1), and
   **k-2s-nolock**, k-2s with o-nolock's edit applied to pt_victim2's patched PTX (dumped by
   `k-2s-dump`) as a positive control: what the busy word prevents (lost, duplicated or torn
   records are expected; reported, not a failure).
7. **P5 for tg and ldr:** every agent item commits and prefaults the whole segment, so map size
   does not change MemAvailable within a cell; the risk is the cell, not the map. P5 on pp has run
   (rc 0, minimum 1,923 MiB at 1,024 MiB). tg:rec-w and ldr:ldr run once now at 1,024 MiB (their
   victims compile the 11.5 MB ggml-cuda module inside llama.cpp). Rule: rc 0 and minimum
   MemAvailable ≥ 512 MiB; otherwise that cell's segment is lowered to one that holds its map (tg
   384 MiB, ldr 128 MiB), checked by the segment line and the no-"Clamped" rule.
8. **Corrections of fact:** reserved bytes = (thread_count + 1) × ((value + 8) × entries + 24)
   (the map also allocates one unused ring, `local_buffer`); ldr's map is 6.0 MiB. kernelretsnoop
   sleeps, then polls, so it polls once more after SIGINT (unless the signal lands during a poll);
   kernel_trace polls, then sleeps, so its last records are neither delivered nor counted. The
   successful write also has one `rem` (tail % entries; `rem.u32` when both fit 32 bits), which no
   override isolates; o-word removes the byte stores and the byte loads from the stack. 16-B × 288
   is infeasible only from 524,288 threads (867 MiB at 131,072 fits). In k-silent the 1512
   sequence counter covers tids 0-31 only; the tool then puts ~0 in word 2 and still calls helper
   25 (pt_rec.bpf.c), so ret 1 counts the silent calls; the hazard sentence of section 7 is
   corrected accordingly.

Pre-check results so far (recorded, used in the result):
- P1: helper 25 stays a `CALL` in SASS; none's two record stores (`STL.64`) are on the
  fall-through path in PTX and SASS, so rec − none is helper 25 alone. `membar.sys` →
  `MEMBAR.SC.SYS`, volatile tail/head → `.STRONG.SYS`.
- P2 (Q10): (a) created; (b) 205,600 threads requested, "Clamped ... from 205600 to 102800" and
  the map made with half the threads (only a WARN in the server log); (c) 400,000 threads (155.6
  MiB in a 128 MiB segment): "Unable to allocate map 1527 (Cannot allocate memory)", ENOMEM,
  libbpf retries once, the loader fails.
- P3: k-drop1 D16's "(1501440 in all)" = chk ret 2 = 1,501,440: drops on llama.cpp are read
  from the server log.
- P4: rec-gx's 892 MiB map loaded and attached before the victim started (load 0.4 s in part D).
- P6: all four overrides compiled (ptxas sm_87) and logged "PTX override"; o-nosys, o-word and
  o-nolock delivered 4,233,216 records with clean checks; o-ret delivered 0.

The timed pass list becomes 45 items: p32 25 (with none-aa), pp 11 (with none-aa, none-gx), tg 6
(with none-w-aa), ldr 3 (with ldrf-aa).

## Addendum 2 (2026-11-28, saved before pre4, which started 22:30; before the timed passes)

pre3 ran P5 for tg and ldr (rc 0; minimum MemAvailable 1,938 and 1,800 MiB at 1,024 MiB: both
cells keep 1,024 MiB) and the k-2s PTX dump. Its ldr:ldr run (untimed) gave 47.6 t/s against S8's
56.5-56.9 t/s for the filter alone: about 28 µs per record [computed from those, not from a pair
in one pass], far above p32's per-record figure. To tell whether a sparse record's cost is its
system fence (one `membar.sys` at the end of a launch's thread 0, after the kernel's own writes),
ldr gets two more items, overrides of ldr's patched PTX made as P6's (all dumped modules of
`ldr-dump`): **o-nosys** (no `membar.sys` in helper 25) and **o-ret** (the call alone). Q11 then
reports ldr − ldrf, ldr − o-nosys (the fence) and o-ret − ldrf (the call), with the addendum-1
resolution. Validity as P6: "PTX override" logged, 78,202 records delivered (o-nosys) or 0 (o-ret).
The timed pass list becomes 47 items (ldr 5).

## Correction (2026-11-29, after the runs)

The two addenda's headings first gave 22:40 and 22:50; they were saved before pre3 (22:26) and pre4
(22:30) as the headings now say. Addendum 2's "about 28 µs per record" compared ldr with S8's
filter-only item; against this round's own zero point (ldrf, which computes the same thread index)
the timed passes did not resolve the sparse record's cost (result, section 8). No rule changed.
