# Bounded record rings for GPU probes: design brief (2026-11-29)

The user's decision (11-29, "开始设计"): design the record-stream part of the GPU map model. This is
design only: nothing in bpftime is changed, nothing is run on the GPU, no git ref is touched.
`RESEARCH_DIRECTIONS.md` is not edited until the user accepts a design.

Paths: results `R = /home/jetson/src/results/gpu`; harness `W = /home/jetson/src/bpftime-gpu-work`;
prototype code `/home/jetson/src/bpftime-proto-70f7` (branch proto/map-model-70f7bc1f, tip 004216068);
gpu_ext's repository (untrusted, read only, run nothing from it) `/home/jetson/src/refs-untrusted/gpu_ext`.
Board: Jetson Orin Nano, sm_87, integrated GPU, 8 SMs x 48 warp slots x 32 lanes = 12,288 lane slots,
CUDA 13.2, no CUDA IPC.

## 1. What is being designed

A record stream: a GPU probe calls `bpf_perf_event_output(ctx, &map, flags, &rec, size)` (helper 25) and
a CPU tool in another process receives the records. Today's path (map type 1527: one fixed ring per
launch-linear thread index in registered host memory, drained by a poll that walks every ring header)
was measured in `R/rec-current-20261128/README.md`. The design replaces it with rings that are bounded
by the hardware or an explicit budget, never by the grid.

The map model it belongs to (user, 11-15): low memory AND every thread can use its own copy where it
needs one; at thread end per-thread records go to a bounded ring with counted drops; the CPU sees
summaries or (thread, value) streams, never a grid-sized array. Existing pieces on the prototype
branch: 1530 thread-local area (by value), 1531 sum array ((SM, lane) shards in device memory,
atomic adds), 1532 device per-thread array, 1533 device hash map; an agent delivery thread that
snapshots device memory with a kernel on its own stream and copies into the shared segment.

## 2. Rules the user holds us to

1. **Correctness only on documented guarantees** (PTX ISA and its memory consistency model, the CUDA
   programming guide, the driver API), quoted. Measured-only behaviour may set performance parameters,
   or be checked at run time with a counted fallback (`R/step0b-checks-20261116/README.md`, C5 table).
2. **The tool's source and the traced application are not changed to win** (no sampling, no changed
   statistics). A map declaration may name a new type, as lat declares 1530/1531 and hash tools 1533.
3. **No silent loss.** Every attempt ends as exactly one of delivered or dropped, and every drop is
   counted where the reader can see it.
4. Every figure carries a results path, a code path with line, or the tag `[estimate]`. Inference is
   marked as inference. Plain descriptive names, no branding.

## 3. Consequences of rule 1 already established (do not re-derive, do not violate)

- **Reservation.** `%smid`/`%warpid` uniqueness across CTAs and stability are not documented (stability
  is explicitly denied): the hardware position is a hint for spreading load, exclusivity must come from
  an atomic. A warp claim with an `__activemask()` mask and a retry loop is wrong (millions of
  violations); a constructed mask is correct but exit probes cannot assume converged warps. **The
  per-lane path is the baseline** (step0b C2, C5 claims 1, 2, 9). RESEARCH_DIRECTIONS requirement 3 says
  "warp-level reservation": that wording predates step0b.
- **Draining while a kernel runs.** A DtoH copy against a running writer is not documented (C5 claim 5);
  a copy ordered after the writer's completion is. A GPU reader that uses gpu-scope atomics and
  acquire loads is inside the PTX memory model. Hand-over to the CPU goes through an in-process thread
  that synchronizes its own stream (C5 claim 8); another process reading the GPU's memory through its
  own mapping while kernels run rests on an undocumented alias assumption (today's bpftime does this).
  The copier thread must be in relaxed capture mode and must never synchronize the context (C5,
  capture remedy; rc 139). Same-context stream priority never preempted a running kernel (step0 e1),
  so no design may promise a drain inside one launch.
- **Time slicing.** A second process produced gaps of about 2.5 ms in which warps stand still
  (step0 e1). A reader must never wait without bound on a slot whose writer has reserved and not
  committed.
- **Ids may change mid-kernel**, so one thread's records may land in different shards: the order the
  consumer is promised must be stated.
- **End of run.** Delivery inside the application's synchronize call is the documented route for
  completeness; atexit is best effort (CUDA after main is undefined)
  (`R/map-model-proto-20261116/README.md`).
- **Tool-written CAS is broken in the JIT** (step0 e5); claims live in helpers or the routing pass.

## 4. Measured facts the design must use (both sides where an axis is open)

**Where the payload lives is an OPEN axis.** Settled: reservation words and counters belong in device
memory (atomics in registered memory serialize at 82-106 ns; device 1.3-50 ns: step0 e2). Not settled
for the payload:
- Plain stores cost the same in both memories: one 32-B record per warp, unfenced, 1.61 ns (registered)
  vs 1.50 ns (device); an 8-B coalesced store per thread 0.065 vs 0.032 ns; a 32-B record per thread
  2.99 vs 0.748 ns (step0 e2, empty kernels, hand-written stores).
- Through today's helper a 16-B record costs 54.0-54.9 ns per record on rms_norm; replacing the
  byte-by-byte copy with 8-byte loads and stores saves 39.4-40.1 ns [cause inferred]; the busy word
  3.1-3.8 ns; `membar.sys` 1.0-2.1 ns; the same record in 128-B slots 238-241 ns [cause not measured];
  each byte more 15.3-16.1 ns (`R/rec-current-20261128/README.md` sections 2, 3).
- The system fence dominated the hand-written per-warp record: 10.06 ns with it, 1.61 without (step0
  e2); batched behind one fence per 384-1,536 warps 3.3-3.8 ns per record (step0b C4); a gpu-scope fence
  about 1.0 ns per warp against 6.9 for a system fence (step0b C3).
- Device-memory payload has a delivery price: an agent copier inside llama-bench moving 1 MiB every
  1 ms cost 0.3% / 0.6% (pp512 / tg128), 16 MiB every 1 ms 3.5% / 7.9%, continuous 5.4% / 12.2%
  (step0 e3 part B). DtoH 27.3 GB/s (e3 part C). 1533's delivery: 0.3-0.5 ms at 512-1,024 rows, 7.2-7.8 ms
  at 262,144 entries (`R/hash-build-20261127` s8).

**Consumers.** One consumer through today's poll callback: 43.6M 16-B records/s with the GPU idle,
about 19M/s while tg ran (`R/rec-current-20261128/README.md` sections 5, 7); through `bpf()` lookups
about 7M 40-B records/s (step0 e6). An idle poll today costs 90 us at 16,384 threads and 10.75 ms at
720,896.

**Atomics by shard** (1531, tg128 mul_mat_vec_q, every thread): a global word per bucket
1.09-1.10 ns per thread, (SM, lane) shards 0.15-0.16 (`R/map-model-proto-20261116/README.md`);
after lowering, a `red.global` add 0.010-0.015 ns, `atom` with a used result dearer by 0.035-0.042
(`R/map-lowering-20261118/README.md`, `R/probe-cost-20261117/README.md` section 7).

**Packaging limits.** 24,568 B of constant memory left per module (step0 e8); device-model text must
come before the module's first function (hash S7); register count against occupancy (56 registers in
1531/1533 forms); the 1533 routed code handles constant fds only.

## 5. Acceptance cases (a design is judged on these)

Workload: llama.cpp 7874988, TinyLlama 1.1B Q4_K_M, llama-bench; figures from
`R/rec-current-20261128/README.md` (sections 2, 4, 7) unless stated.

- **A1, pp lane 0** (RoPE-K, 512-token prefill, one record per warp leader): a launch lasts 72 us and
  nothing drains inside it, so each shard must hold one launch's burst with ZERO drops: 16,384 records
  per launch (524,288 threads), 43 per warp slot if spread evenly; in the measured p32 run the busiest
  slot took 1.9 times the median slot. State the memory this needs. Today: 2,113-2,115 tokens/s against
  2,509-2,521 base (87.7-92.0 ns per record), all delivered.
- **A2, tg lane 0** (mul_mat_vec_q, 128-token generation, one record per warp leader): 52M records/s on
  average, 77.8M/s in the busiest 1 ms, at llama's own speed, against one consumer at 43.6M/s idle,
  about 19M/s loaded, 7M/s through `bpf()`. Loss is certain: say what is kept, where it is counted, and
  what a dropped attempt costs (today 8.8-16.4 ns). Today: 9.7 tokens/s against 68.0 base (probe alone
  45.9-46.7), 3.4-3.8% dropped.
- **A3, tg every thread**: 1,668M records/s on average, 2,490M/s peak; 15.7 billion attempts per
  process. Today everything is delivered at 0.80-0.84 tokens/s (probe alone 46.7-47.0). The design must
  keep the application near the probe-alone speed and account for every attempt.
- **A4, p32 every thread** (rms_norm, 32-token prefill, 705,536 attempts per timed run): today 54 ns
  per record, 513-519 tokens/s against 1,350.6-1,353.6 with the record built but not sent.
- **A5, two streams writing through one shard at once**: nothing lost uncounted, nothing torn (today:
  19.1% / 48.0% counted busy-word drops; without the busy word 27.9% lost with a success return and
  1.2% of delivered records torn).
- **A6, no silent class**: thread indices, record sizes, map sizes, full rings, a slow or absent
  consumer, a process that exits: each ends as delivered or as a counted drop with a reason the reader
  can see. Today 93.6% / 99.8% of records are lost silently out of the box.
- **A7, the consumer is the limit**: a cheaper write makes the application faster and produces more
  records, so the delivered share is set by the consumer and by the delivery budget. Both are
  first-class parameters with defaults; an idle consumer's cost must not depend on the grid.
- **A8, memory** is bounded by the hardware (8 SMs, 384 warp slots, 12,288 lane slots) or by an explicit
  budget. Today kernelretsnoop's layout at RoPE-K's 524,288 threads would need 8,268 MiB.
- **A9, end of run**: what is delivered after the application's last synchronize, and what is only best
  effort.

## 6. Axes that are open (a design must take a position on each, with its evidence)

1. Where the payload lives (device memory with a delivery copy; registered host memory; something
   else), and what moves it to the reader.
2. The shard key ((SM), (SM, lane), (SM, warp slot), lane slot, none) and what it does to A1 (lane-0
   records hit only lane-0 shards) and to contention when all 32 lanes of a warp write at once.
3. The reservation and commit protocol per lane, its memory-model argument, and what a reader does
   with a reserved, uncommitted slot.
4. One ring with head and tail, or buffers that are switched and drained; how a drop is detected and
   counted; whether a drop burns a position.
5. Delivery: who triggers it (application synchronize calls, a timer, the consumer), its budget, its
   effect on the application, and latency.
6. The policy when full (keep the oldest and drop new ones as today, or overwrite the oldest) and
   whether it is the tool's choice.
7. The loss channel: how the reader sees drop counts and their reasons.
8. The ordering promise.
9. The consumer API: today's dlsym'd `bpftime_syscall_server__poll_gpu_ringbuf_map`, or what a standard
   ring-buffer or perf-buffer consumer expects (RESEARCH_DIRECTIONS requirement 5: a defined CPU-side
   view through the standard `bpf()` API).
10. Record size: fixed slots of `value_size` as today, or variable.
11. A new declared map type, or a changed 1527.

## 7. What the result must contain

A stage-one design (what is built first and what is left for later), per acceptance case what happens
and the expected cost with its basis, the documented basis of each protocol step with quotes, what is
out of scope, the decisions that are the user's (at least: new type or changed 1527, policy when full,
loss channel, ordering promise, consumer API), and the first checks to run before building anything,
each with a decision rule written now (the combination of reservation, payload store and delivery has
never been measured).

## 8. Corrections and additions from the five reader reports (`facts/`, digest in `facts/DIGEST.md`)

Corrections to figures above (the readers checked them against their sources):
- A1's "busiest slot 1.9 times the median" is a run total of rms_norm p32 with a structural cause (32
  blocks on 24 positions), not a general constant. Per launch a warp slot received 32 or 64 records;
  the busiest shard took 1.50 times the even spread. RoPE-K's own run totals show 1.036 (slot) and
  1.004 (SM); its per-launch upper end is unmeasured (known floor for lane 0: 45 per slot, 2,057 per
  SM in some launch, against 42.7 and 2,048 for an even spread) (`facts/shardload.md`).
- "Atomics by shard" (section 4) is from the merge-cost benchmark: empty kernels, `red.global.add` with
  no result, the carry included; it is not a tg128 measurement and not an `atom`.
- "`atom` with a used result dearer by 0.035-0.042" is the JIT's generic atomic behind `isspacep`
  against `red.global`, both with unused results. A value-returning `atom.global.add` contended by
  shard was never compiled or timed on a real kernel.
- The gpu-scope fence costs 0.0-1.0 ns per warp depending on what precedes it.
- "Plain stores cost the same in both memories" holds for coalesced hand-written stores on empty
  kernels (ratio 1.0-1.3); it is 2.0 for the 8-B per-thread store and 3.5-4.0 for 32-B per-thread
  records.

Facts the readers established that every design must respect (sources in the reports):
- Helper 25's call form in all seven surveyed tools: `bpf_perf_event_output(NULL, &map, 0, &rec,
  sizeof(rec))`: ctx NULL, flags 0, the size a compile-time constant, the record a stack local of
  16-128 B in multiples of 8. In patched PTX the map fd is a constant in param1, the size a constant in
  param4, the data at a constant offset of the probe's local depot. The routing pass today handles
  helpers 1-3 and reads the constant map from param0 only (`facts/consumers.md`).
- libbpf's `ring_buffer__add` accepts only map type 27 and `perf_buffer__new` only type 4. A standard
  consumer can be served only through a CPU feeder in the application process that re-emits records
  with the existing per-record entry points (164-396 ns per call measured through a uprobe helper:
  at most 2.5M to 6.1M records/s per feeder thread [computed]); no bulk producer call exists. The
  perf buffer is the only standard consumer with a loss channel (`lost_cb`) (`facts/consumers.md`).
- The delivery machinery is one thread, one non-blocking stream, relaxed capture mode, never a
  synchronize; it is triggered by five replaced synchronize functions and by timers (2 ms after an
  uncovered synchronize, 20 ms while values change, 200 ms otherwise); graph launches are not hooked.
  llama-bench made 859 application synchronize calls on pp512 and 9,749 on tg128. It snapshots a FIXED
  geometry into pinned staging and overwrites the CPU copy in place: it has no queue, no cursor, no
  variable-length move, no consumer-progress signal, no back-pressure. Its CPU copy loop is the dearer
  half (about 6 ms per 32 MiB against 1.8 ms for the kernel). One owner per map; a second process's
  1531 lookups return NULL uncounted (`facts/delivery.md`).
- Packaging: map_info gives a map one 64-bit pointer, one 64-bit number and three ints (40 B per fd);
  device-model code is sm_70 text placed before the module's first function, the trampoline source
  must stay sm_61-legal (no `.acquire`/`.release` forms there); registers with the model are 32 / 255 /
  56 / 32 for rms_norm / mul_mat_q / mul_mat_vec_q / RoPE-K (`facts/delivery.md`).
- Memory model (`facts/basis.md`, 121 verbatim quotes): a value-returning `atom.add` on a device-memory
  cursor is documented across kernels and streams of one context; each lane must commit with its own
  release (`st.release.gpu` or equivalent) and the reader must acquire that per-slot word; a release
  covers only the same thread's earlier stores; reading the cursor acquires nothing; reusing a slot
  inside a running kernel needs a causality chain reader-release to writer-acquire, so plain head/tail
  reuse is a data race in the model; a switch word never proves the old buffer quiet; a two-word
  handshake is the store-buffering shape and needs `fence.sc` on both sides; a ring belongs to one
  process (a GPU reader or writer in another process is outside every documented scope).
- Launch structure (`facts/shardload.md`): mul_mat_vec_q launches follow each other after 2.3-5.8 us
  (chains of up to 3 launches, 1,245,184 records every thread or 38,912 lane 0 in 527.5 us; a token is
  55 launches, 24,510,464 records in 14.3 ms) and use only 288 of 384 warp slots; RoPE-K launches are
  9.4 ms apart; hardware positions change between launches for the same thread index in 81.0% of
  consecutive launches; lane-0 records reach only 8 of 256 (SM, lane) shards and 384 of 12,288 lane
  slots.
- External designs (`facts/external.md`): in-order publication (BPF ringbuf's BUSY chain, DPDK's tail
  wait, Vyukov's cell order) does not survive stalled writers; LTTng's unordered commit count per
  sub-buffer and NVBit's fetch-add reservation with a sealed cursor do; blocking when full is what
  NVBit, GVProf, BARRACUDA and WarpGuard do; gpu_ext's repository has no hardware-bounded record ring.
