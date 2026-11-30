# Lane-slot record rings: per-thread record storage virtualized onto hardware lane slots

Design for the bounded record rings of `BRIEF.md` (2026-11-29), written 2026-11-30. Design only:
nothing was built, nothing was run on the GPU, no git ref was touched. One of six independent
designs; the other design files were not read.

Starting point given to this designer: the map model taken literally. A thread's own record storage
is virtualized onto the hardware position it occupies (SM x warp slot x lane = 8 x 48 x 32 = 12,288
lane slots on the Orin); the atomic stays because uniqueness of the position is not documented.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`P` = `/home/jetson/src/bpftime-proto-70f7` (tip 004216068), `F` = `W/proto/recdesign/facts`.
Quote numbers (P1-P91, G1-G18, D1-D9, X1-X2) are those of `F/basis.md` section 1.
Tags: [estimate] = my arithmetic on cited parts, not a measurement of this design; [inference] = my
derivation from quoted text; [reading] = supported by the text but not stated in so many words.
File abbreviations: `MM` = `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`,
`RT` = `P/attach/nv_attach_impl/nv_thread_local_routing.cpp`,
`TR` = `P/attach/nv_attach_impl/trampoline/default_trampoline.cu`,
`MH` = `P/runtime/src/handler/map_handler.cpp`.

Words used here:
- **lane slot**: one hardware position (`%smid`, `%warpid`, `%laneid`). A hint, never a proof of
  exclusivity (P87-P89, G14).
- **ring**: K fixed slots plus a 32-byte header, in device memory. At most one ring per lane slot.
- **bind table**: one 64-bit word per lane slot that names the lane slot's ring. Written once.
- **position**: a 32-bit count of reservations in one ring; slot index = position mod K.
- **stamp**: the first 8 bytes of a slot; a writer's release store of it is the commit.
- **delivery**: one run of the agent's reader kernels plus the copy to the consumer's queue.
- **attempt**: one helper-25 call. **delivered**: placed in the consumer's queue. **pending**:
  reserved in a ring, not yet delivered.

## 1 Summary

### 1.1 The design in one page

- **Storage.** Each lane slot that ever writes gets one ring of K records from a pool of P rings in
  device memory (bound on first use, never unbound). A tool that writes from lane 0 only binds 384
  rings; a tool that writes from every thread binds up to 12,288. Nothing is indexed by the grid.
- **Writer (helper 25, per lane).** Load the bind word, load the ring's control word
  `W = tail << 32 | head`, and if `head - tail >= K` count a drop with one `red` on the ring's own
  word and return. Otherwise take position `head` with one acquire compare-and-swap on W, store the
  record with ordinary 8-byte stores, and commit with one release store of the slot's stamp. A drop
  burns no position.
- **Reader.** A kernel on the agent's delivery stream, one thread per bound ring: read stamps in
  position order with acquire loads, stop at the first slot that is not committed (no wait, no
  skip), copy the committed run into a staging buffer by a fetch-add on a staging cursor, then
  advance the ring's tail with one release add on W. The next writer's acquire CAS on W is the
  reader-to-writer edge that makes slot reuse inside running kernels race-free in the PTX model.
  There is no seal, no buffer switch and no second buffer.
- **Hand-over.** Staging belongs to the agent's stream alone, so the device-to-host copy is ordered
  after the reader kernel and never meets a running writer. The agent then copies into a fixed-size
  queue in the shared segment and release-stores its producer position. The per-delivery budget is
  `min(configured records, free queue space)`, so the queue never overflows and the only place a
  record is dropped is the GPU writer, where the reason is counted.
- **Accounting.** Every path of the writer ends in exactly one of: a successful reservation, or one
  add to a drop counter of one reason (full, no ring, contended, too large, not routed). Counters are
  cumulative 64-bit words in device memory, summed by the reader and published as status words.
- **Order.** Per ring, records are delivered in reservation order with a gapless 32-bit sequence in
  each record's tag. No order across rings.

### 1.2 What the starting point bought, and where it failed (numbers)

1. **Order within a launch: nothing for the tools surveyed.** All seven tools emit at most one
   record per probe call, from an entry or an exit probe (`F/consumers.md` section 3.1), so "a
   thread's records of one launch together and in order" is one record. Order of one thread's
   reservations in one ring follows from program order under any shard key (P68), not from the lane
   slot. Conceded.
2. **No contention: real, small per record, decisive only on the drop path.** A value-returning
   atomic on the lane's own word cost 0.057 / 0.153 / 0.195 ns per thread against 0.275 / 0.465 /
   0.445 with all 32 lanes on one word per warp (empty kernels, device;
   `R/step0-checks-20261115/README.md:68-69`; `F/basis.md` section 4.1). That is 0.2-0.3 ns per
   record. On tg128 every-thread (A3) it matters more than it looks: 0.065 ns per thread takes
   mul_mat_vec_q from 60.5-60.9 to 55.2-55.6 tokens/s and 0.010-0.015 ns to 59.6
   (`R/probe-cost-20261117/README.md:196-222`), so every 0.01 ns on the drop path is 1.2-1.4% of
   tg128 [computed from those rows and from 24.5M attempts per 21.3 ms token].
3. **Exclusivity from a claim against the hint costs more than a per-record atomic.** A claimed
   slot (claim, tag, release, exit accounting) cost 0.214 ns per thread, 0.117 over an unclaimed
   slot (`R/step0b-checks-20261116/README.md:38`); an acquire CAS claim plus a release store on the
   lane's own word 0.417 ns, 0.312 over a tag store
   (`R/step0b-checks-20261116/c3-costparts/real-run/run-20261116-001331/summary.md:212, 222`).
   With one record per thread per launch, owning the lane slot for the launch buys nothing over
   reserving one position per record. So this design does **not** claim the lane slot; it reserves
   per record with the same two operations C3 priced (`slot_cx`). Ownership for a launch would pay
   only for threads that emit several records (item 6).
4. **In-order publication becomes tolerable.** The readers' digest rules it out because one stalled
   lane holds back everybody behind it (`F/external.md` 11.1 item 3). With one ring per lane slot
   the only thread behind a stalled writer is, in every measurement, the stalled thread itself: no
   two warps reported one (SM, warp slot) closer than 471.8 us (`F/shardload.md` C.2). The blast
   radius is one ring of K slots. This is what lets the design use a plain head/tail ring freed by
   a GPU reader, without sealing or switching. The price is a conditional end-of-run promise
   (section 5.3 case I5, section 8 A9).
5. **Memory: the literal form fails for lane-0 tools by a factor of 32, binding repairs the count
   of rings but not the ring length.** 12,288 rings sized for A1 are 18.4 MiB of which a lane-0
   tool uses 384 rings = 0.57 MiB. Binding rings on first use lets an explicit budget of 384-512
   rings serve a lane-0 tool (1.1-2.4 MiB in all, section 2.4). What it does not repair: the ring
   length K is one number per map, and the K that carries a lane-0 tool's rate is up to 32 times
   the K an every-thread tool needs for the same total (section 8, A2). The tool's declaration has
   to choose K knowing which lanes write. Conceded as the design's main weakness.
6. **Staging in the 1530 thread-local area and writing once at exit: not for stage one.** The
   tools' records already are staged in thread-local memory: the record is a local of the probe,
   stored to the probe's `.local` depot just before the call (`F/consumers.md` section 3.2). A
   second staging step in the 1530 area needs an exit hook the runtime inserts before every `ret`,
   costs the carry (0.104 ns per thread with both probes, `R/step0b-checks-20261116/README.md`, C1)
   and saves one CAS plus one release (0.31-0.42 ns, item 3) per record after the first. It breaks
   even at about two records per thread per launch [estimate from C1 and C3, empty kernels] and
   rests on local memory surviving preemption, which is only partly documented (C5 claim 6). The
   map model's own sentence, "at thread end per-thread records go to a bounded ring", is served
   here by an exit probe that reads its 1530 value and calls helper 25 once.
7. **Draining 12,288 buffers without walking them: yes.** The reader walks the pool's bound prefix
   `[0, min(pool cursor, P))`, on the GPU, one thread per ring, and compacts by a fetch-add into
   staging. The CPU touches a 128-byte result block and the bytes that were delivered (the
   stream-ordered copy moves the budget's bytes, 96 KiB when idle). The consumer reads two queue
   positions. Nothing on the CPU scales with lane slots or with the grid.

## 2 Layout

### 2.1 Parameters

| name | meaning | source | default |
|---|---|---|---|
| S | record bytes per slot (payload) | the map's `value_size`; multiple of 8, 8..1,024 | - |
| SB | slot bytes = S + 8 (stamp + payload) | derived | - |
| K | records per ring | the map's `max_entries`, rounded up to a power of two, 1..2^20 | - |
| NLS | lane slots the table can address = 8 x 64 x 32 = 16,384 | pow2(SM count) x pow2(warp slots per SM) x 32, from `CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT` and `MAX_THREADS_PER_MULTIPROCESSOR / 32` (the attributes C2 used: `R/step0b-checks-20261116/c2-claim/README.md:104-106`) | 16,384 on the Orin (12,288 reachable) |
| P | rings in the pool | `min(8 x 48 x 32, floor(ring budget bytes / (32 + K x SB)))` | budget 32 MiB, so P = 12,288 whenever 12,288 rings fit |
| G | staging records = the most records one delivery moves | `BPFTIME_GPU_REC_DELIVERY_RECORDS` | 65,536 |
| Q | records in the consumer's queue (power of two) | `BPFTIME_GPU_REC_QUEUE_RECORDS` | 262,144 |

The index into the bind table uses masks only, so it is always in range whatever the special
registers return: `L = ((%smid & 7) << 6 | (%warpid & 63)) << 5 | %laneid`.

### 2.2 Device memory (one `cuMemAlloc` per map and process, zeroed before its address is published)

All offsets follow from (K, S, P, G) through one shared layout header, as `gpu_devhash_layout.h`
does for 1533 (`F/delivery.md` c5).

| offset | size | content | written by | accessed as |
|---|---|---|---|---|
| 0 | 4,096 B | header page: +8 `POOL_NEXT` (ring claims so far), +16 `STG_CUR` (staging cursor), +24 `BIND_LOST` (rings wasted by a lost bind race), +32 `OPEN_STOPS` (reader stopped at an open reservation with later positions reserved), +64 `UNROUTED` (drops counted by the trampoline branch) | writers (`POOL_NEXT`, `BIND_LOST`, `UNROUTED`), reader (`STG_CUR`, `OPEN_STOPS`) | 64-bit `atom`/`red`/`ld.relaxed`, `.gpu` |
| 4,096 | 8,192 B | three drop counters sharded by (SM & 7, lane) = 256 words each: `NO_RING`, `CONTENDED`, `TOO_LARGE` (1,024 words reserved) | writers | `red.relaxed.gpu.global.add.u64`; reader `ld.relaxed` |
| 12,288 | NLS x 8 = 131,072 B | bind table: word L = 0 (unbound), 1 (refused: the pool was empty), or ring index + 2 | writers, once | `ld.relaxed`, `atom.cas` |
| 143,360 | P x 32 B | ring headers: +0 `W` = tail << 32 \| head; +8 `DROP_FULL`; +16 `TAKEN` (records the reader took, 64-bit, reader only); +24 spare | writers (`W` head, `DROP_FULL`), reader (`W` tail, `TAKEN`) | `W`: `ld.relaxed`, `atom.acquire.cas`, `atom.release.add`; `DROP_FULL`: `red` |
| 143,360 + 32P | P x K x SB | slots, position-major: slot (ring r, index i) at `(i x P + r) x SB`. Slot = stamp (8 B) + S payload bytes | writers; read by the reader | stamp: `st.release.gpu` / `ld.acquire.gpu`; payload: plain 8-byte `st` / `ld` |
| after the slots | G x SB | staging: compacted records, tag (8 B) + payload | reader kernel only | plain stores; read only by the stream-ordered copy |
| after staging | 128 B | result block (16 words) | reader's summary kernel | plain stores |

Position-major slots keep a converged warp's 32 stores adjacent when its 32 lanes hold adjacent
rings at equal positions (the usual case for an every-thread probe). That is a performance
parameter only; nothing depends on it.

Stamp and tag are the same 64-bit value: `lane slot L << 48 | record bytes << 32 | (position + 1)
mod 2^32`.

### 2.3 Host memory

| where | size | content |
|---|---|---|
| pinned host memory in the application process (`cuMemAllocHost`, as `MM:1297-1304`) | G x SB + 128 B | destination of the stream-ordered copy of staging and of the result block |
| shared segment, the map's object | 4,096 B + Q x SB | header: `prod` and `cons` (64-bit record counts), Q, SB, 32 status words; then Q slots of tag + payload |

### 2.4 Total, and its value for A1

```
device bytes = 4,096 + 8,192 + 131,072 + P x 32 + P x K x (S + 8) + G x (S + 8) + 128
host bytes   = G x (S + 8) + 128 (pinned)  +  4,096 + Q x (S + 8) (shared segment)
```

A1 is RoPE-K lane 0, 16-B records, 16,384 records per launch on 384 lane slots: 42.7 per slot at an
even spread, at least 45 on some slot in some launch, 64 with the readers' 1.50 allowance
(`F/shardload.md` A.4, C.1c). K = 64 holds one launch if the busiest slot stays at or below 64 and a
delivery frees the rings between two launches (9.4 ms apart); both are first checks (section 13).

| setting (S = 16, K = 64) | P | G | device | pinned | shared (Q = 262,144) |
|---|---:|---:|---:|---:|---:|
| default budget (every lane slot can bind) | 12,288 | 65,536 | 20,983,936 B = 20.0 MiB | 1.5 MiB | 6.0 MiB |
| budget set for a lane-0 tool, with margin | 512 | 65,536 | 2,519,168 B = 2.4 MiB | 1.5 MiB | 6.0 MiB |
| smallest that holds A1 (384 rings, one launch per delivery) | 384 | 16,384 | 1,138,816 B = 1.09 MiB | 0.38 MiB | 0.38 MiB at Q = 16,384 |

Of the smallest setting, the payload slots are 384 x 64 x 24 = 589,824 B; the bind table and the
counters are 143,360 B whatever the tool does. If one launch per delivery cannot be relied on, K =
128 doubles the slots (1,179,648 B for 384 rings). Today's layout for the same case: 204.0 MiB at 16
entries (`R/rec-current-20261128/README.md` section 5 table, 524,288 threads) and 8,268 MiB for
kernelretsnoop's declaration (same file, section 6).

What the table concedes: the default allocates 18.4 MiB of rings of which a lane-0 tool binds 3%,
and the small settings are correct only if somebody knows that the tool writes from lane 0. With a
budget below the number of lane slots that write, binding is first come, first served: lane slots
that arrive after the pool is empty are refused for the life of the process and every attempt there
is a counted `NO_RING` drop (section 12, risk 1).

## 3 Writer path

Reached two ways. (a) **Routed** (the normal path): the routing pass rewrites a helper-25 call
whose map (param1), size (param4) and data pointer (param3, `%SP` + constant) are constants at patch
time (`F/consumers.md` section 3.2) into the inline steps W1-W6 followed by a call of the device
function `__bpftime_rec_emit` for W3a-W3d and W7-W11. All geometry (table base, header base, slot
base, K, P, SB) and the size are immediates. (b) **Not routed** (non-constant map or size, a call
block that is not plain): the trampoline branch counts a drop and returns (section 10.4).

Every control word is accessed only with the forms shown, always 64-bit, always `.gpu`, always
through the `.global` address of the one `cuMemAlloc` block.

| step | PTX-level operation | result |
|---|---|---|
| W0 (patch time) | size constant `sz`; if `sz > S` or `sz` not a multiple of 8 the call site becomes: `red.relaxed.gpu.global.add.u64 [TOO_LARGE + 8 x shard], 1` and `mov` -7 | return -7 (E2BIG), counted |
| W1 | `mov.u32 %smid`, `%warpid`, `%laneid`; masks and shifts give L; `shard = (%smid & 7) << 5 \| %laneid` | - |
| W2 | `ld.relaxed.gpu.global.u64 b, [TAB + 8L]` | bind word |
| W3 | `b == 0`: bind (W3a-W3d). `b == 1`: `red.relaxed.gpu.global.add.u64 [NO_RING + 8 x shard], 1` | return -12 (ENOMEM), counted |
| W3a | `atom.relaxed.gpu.global.add.u64 r, [POOL_NEXT], 1` (old value) | a ring index, or `r >= P` |
| W3b | `v = (r < P) ? r + 2 : 1` | - |
| W3c | `atom.relaxed.gpu.global.cas.b64 got, [TAB + 8L], 0, v`. `got == 0`: `b = v`. Otherwise `b = got`, and if `r < P`: `red.relaxed.gpu.global.add.u64 [BIND_LOST], 1` (ring r stays empty for ever) | the lane slot's ring is fixed from here on |
| W3d | `b == 1`: as W3 | return -12, counted |
| W4 | `hd = HDR + (b - 2) x 32` | - |
| W5 | `ld.relaxed.gpu.global.u64 w, [hd]`; `h = w & 0xffffffff`, `t = w >> 32` | - |
| W6 | if `(u32)(h - t) >= K`: `red.relaxed.gpu.global.add.u64 [hd + 8], 1` | return -28 (ENOSPC), counted as full; no position used |
| W7 | `nw = (w & 0xffffffff00000000) \| ((h + 1) & 0xffffffff)`; `atom.acquire.gpu.global.cas.b64 got, [hd], w, nw`. `got == w`: position h is this thread's. Otherwise `w = got`, recompute h and t, go to W6; after 4 failed CAS: `red.relaxed.gpu.global.add.u64 [CONTENDED + 8 x shard], 1` | return -11 (EAGAIN), counted; no position used |
| W8 | `slot = SLOTS + ((h & (K - 1)) x P + (b - 2)) x SB` | - |
| W9 | for each 8-byte word i of the record: `ld.u64 x, [data + 8i]` (the probe's local depot through its generic address), `st.global.u64 [slot + 8 + 8i], x` (plain, weak) | - |
| W10 | `st.release.gpu.global.u64 [slot], (L << 48 \| sz << 32 \| (h + 1) & 0xffffffff)` | the commit |
| W11 | `mov` 0 | return 0 |

Notes.
- The CAS's new value is computed with masks, so the head never carries into the tail.
- A failed CAS writes nothing. With one resident per lane slot it can fail only when the reader's
  tail add lands between W5 and W7, once per delivery; four tries is generous. `CONTENDED` is the
  counted outcome if the hardware ever shares a lane slot heavily.
- Return codes are negative errno values as for 1533 (`F/consumers.md` 1.5); today's helper returns
  positive 0-3. A decision for the user (section 14).
- `ctx` and `flags` are not read, as today.
- The steps before W7 touch two words (bind word, W) on the success path and on the full path. The
  full path writes one word in the same 32-byte header as W.

## 4 Reader and delivery path

### 4.1 Who runs it, and when

The agent's existing delivery machinery in the application process: one thread, one non-blocking
stream, relaxed capture mode, never a synchronize, waiting by `cuStreamQuery` every 50 us
(`MM:493-507`, `828-845`; `F/delivery.md` a2). Record maps are a third registered kind with their own
module and their own `broken` flag, as 1533 has (`MM:433-437`).

Triggers (the existing ones; nothing new is hooked):
- after an application synchronize that no delivery has covered, at most one delivery per 2 ms
  (`BPFTIME_GPU_DELIVERY_SYNC_GAP_MS`);
- a timer: 2 ms while the last delivery moved records, left records pending or was cut by its
  budget, 20 ms while any counter changed, 200 ms otherwise;
- with `BPFTIME_GPU_DELIVERY_AT_SYNC`: on the application's thread inside its synchronize call
  (`MM:967-980`);
- at exit (`atexit`, best effort).

Never: inside a launch (G3; `BRIEF.md` section 3), per graph replay (graph launches are not hooked,
`F/delivery.md` a3), or on a signal from the consumer (the consumer acts only through the free
space of its queue, D2 below).

### 4.2 One delivery, step by step

| step | where | what |
|---|---|---|
| D1 | CPU | take `run_mutex`. If an earlier delivery timed out with its tasks still queued, wait for the stream again and continue at D8 with that delivery's parameters; no new reader kernel is enqueued while staging may hold records |
| D2 | CPU | `c = cons` (acquire load); free `Fq = Q - (prod - c)`; `g = min(G, Fq)` if the last delivery left records pending or was the first, otherwise `g = min(G, Fq, max(4096, 2 x records of the last delivery))` (g is also the size of the copy in D6, so an idle stream copies 96 KiB, not 1.5 MiB). If `Fq == 0`: count `LIMITED_BY_QUEUE`, skip D4 (the rings are left as they are) |
| D3 | CPU | read the application's synchronize count, before any enqueue (the rule of `MM:612-619`) |
| D4 | stream | `cuMemsetD32Async` of the 128-B result block; then **kernel A** with parameters (g, quota q, rotation) |
| D5 | stream | **kernel B**: one block; sums the sharded counters and header words into the result block; thread 0 does `atom.relaxed.gpu.global.exch.b64 n, [STG_CUR], 0` and stores n |
| D6 | stream | `cuMemcpyDtoHAsync(pinned, result block, 128)`; `cuMemcpyDtoHAsync(pinned + 128, staging, g x SB)` |
| D7 | CPU | `wait_stream` (deadline 1 s as today). On a deadline: remember the delivery as in flight (D1) and count `DELIVERY_TIMEOUTS`; after 3 in a row also set the status word BROKEN. The batch is never given up: every later delivery starts by waiting for it again (D1), and no other reader kernel is enqueued before it is handed over |
| D8 | CPU | `n = min(result[0], g)`; `memcpy` n x SB bytes from pinned staging into the queue at `prod` (two pieces at the wrap) |
| D9 | CPU | store the status words (section 6.2), `SYNCS_COVERED` = the count of D3; `prod += n` with a release store; `DELIVERIES` + 1 with a release; wake a waiting consumer (futex, inside `attach_callback_suppression_scope`, `MM:751-755`) |
| D10 | CPU | release `run_mutex`; set the next due time |

`q = max(1, floor(g / max(1, rings bound at the last delivery)))`. The rotation `rot` is the
delivery number times an odd constant, mod P; it is a kernel parameter, the same for every thread.

**Kernel A** (PTX text at sm_70, as the snapshot kernels; T threads in blocks of 256, at most 48
blocks). **Exactly one reader thread handles a ring in one kernel, by construction:** thread i
(0 <= i < T) walks the logical indices `j = i, i + T, i + 2T, ...` below P and handles ring
`r = (j + rot) mod P`. T, P and `rot` are launch constants, so the map from rings to threads is a
bijection of `[0, P)` onto the (thread, step) pairs whatever any thread reads from memory. Each
thread loads `n = min(ld.relaxed POOL_NEXT, P)` once and skips rings with `r >= n`; n may differ
between threads while lane slots are still binding, which only decides whether a still-empty ring
is looked at. The kernel never reads the bind table. Per ring r:

| step | operation |
|---|---|
| A1 | `ld.relaxed.gpu.global.u64 w, [HDR + 32r]`; h, t; `avail = (u32)(h - t)`. If 0, go to A7 |
| A2 | for `i = 0 .. min(avail, q) - 1`: `ld.acquire.gpu.global.u64 m, [slot(r, (t + i) & (K - 1))]`; stop at the first `(u32)m != (u32)(t + i + 1)`. `n` = slots passed. If it stopped and `i + 1 < avail`: `red.relaxed.gpu.global.add.u64 [OPEN_STOPS], 1` |
| A3 | if `n > 0`: `atom.relaxed.gpu.global.add.u64 s, [STG_CUR], n`; if `s >= g` then `n = 0`, else `n = min(n, g - s)` |
| A4 | for `i < n`: load the slot's SB / 8 words (`ld.relaxed.gpu.global.u64` for the stamp, plain `ld.global.u64` for the payload) and store them with plain 8-byte stores to `STG + (s + i) x SB` |
| A5 | if `n > 0`: `atom.release.gpu.global.add.u64 [HDR + 32r], n << 32` (tail += n; the carry leaves the word at the top) |
| A6 | if `n > 0`: `TAKEN[r] += n` (reader only) |
| A7 | `red.relaxed.gpu.global.add.u64` into the result block: this ring's `DROP_FULL` (one `ld.relaxed`), and `avail - n` as pending |

Staging stays gap-free: a thread uses `[s, s + n)` exactly, or `[s, g)` when clipped, and every
fetch-add after a clip returns a value above g. A record is copied (A4) before its slot is freed
(A5).

### 4.3 What the reader does with a reserved, uncommitted slot

It stops there for this ring and returns; it never waits and never skips. The slot's writer keeps
its position; the records the ring holds behind it stay pending and are taken by the first delivery
after that writer's commit. `OPEN_STOPS` counts how often a ring was left with reserved positions
behind an open one. The slot is never freed under its writer: freeing it would let a new writer store
into a slot the old writer may still be storing to, which is the data race the ring avoids.

### 4.4 How storage is reused

By the tail add of A5 alone. A writer may use slot `h mod K` again as soon as its acquire CAS reads a
W whose tail is above `h - K`. Rings are never rebound, resized or reset in stage one.

### 4.5 The budget

- Records per delivery: at most g (D2), so at most `G x SB` bytes copied; default 65,536 records =
  1.5 MiB at 16-B records.
- The queue cannot overflow: g is at most the free space read at D2, this agent is the only producer
  of this queue (one owner per map, section 7.4), and the consumer only frees. So no drop happens on
  the CPU side; when the consumer is slow or absent the rings fill and the writers count
  `DROP_FULL`.
- When g runs out, which rings are served: every bound ring may place q records, the rotation
  changes which thread handles which ring each delivery, and beyond that the order of the staging
  fetch-adds decides (the GPU's scheduling order; no fairness promise).
- Delivered rate is at most `min(consumer, g / period, rings in use x K / period)`. The third term
  is the one this design adds; section 8 A2 sizes K against it.
- Time [estimate, never measured for a delivery that moves records, `F/delivery.md` gap 1]: the
  floor of one delivery is that of `lat`'s, 113-196 us with the GPU free and 565-682 us behind
  application kernels (`F/delivery.md` b5), plus the copy (1.5 MiB at 20.6-28.3 GB/s idle is 53-73 us,
  `R/step0-checks-20261115/README.md:82`) and the `memcpy`.

## 5 Memory-model argument

### 5.1 Conditions every step shares

From `F/basis.md` section 2: every access to a control word (bind word, `POOL_NEXT`, W, stamp,
counters, `STG_CUR`) is a strong 64-bit `.gpu` operation through the one device address (P11, P13,
P21-P23), on sm_70 or later (P1, P80). A CPU thread never touches the device block. The agent reads
the memory synchronization domain count at start-up and refuses the map if it is not 1 (G4, G8, G9;
documented as 1 below compute capability 9.0, not yet read on the board: `F/basis.md` gap).

### 5.2 Per step

| step | documented guarantee | what is a reading or an inference |
|---|---|---|
| W3a, W3c bind | `atom` loads the old value and stores the result as one step (P75); two atomics are atomic to each other when each scope includes the other (P78; axiom P64-P67; P27); kernels on other streams of the context are inside `.gpu` (P14) | [inference] the bind word is written once: every CAS compares with 0, so after the first success none succeeds; every later strong load returns that value or 0 (P2, P63) |
| ring memory before first use | the block is zeroed on a private stream that is synchronized before the address is published (P47, P50), and kernels start after the enqueue that follows (P48, P49) | the driver calls carrying the runtime's edges is the reading 1531 already rests on (D9; `F/basis.md` step 6) |
| W7 reserve | as W3a: RMW atomicity (P75, P78, P64-P67), for one kernel and for two kernels on two streams (P14) | [inference] all operations on W are pairwise morally strong atomics, so coherence order is total on W (P61); a successful CAS compared head and tail in one step, so `head - tail < K` held at the reservation and no two successes get one position |
| W9 payload | a weak store becomes visible "only when synchronization is established by other means" (P81, P83) | none: W10 is the other means |
| W10 commit | `st.release` is a release operation on the stamp word (P29, P30); it covers the same thread's earlier stores (P33); each lane commits its own record because the warp is not a scope (P16) | none on sm_87 |
| A2 acquire | `ld.acquire` is an acquire operation (P35, P36); it synchronizes with the release whose value it reads (P46, both `.gpu` on one address: P20-P23); then stores, release, acquire, loads chain in causality order (P54-P57, P59) and the loads cannot return anything older (P70) | [inference] the stamp names its lap: slot `p mod K` holds the stamp of p, of `p - K`, or the initial 0 (P3); these differ because K is a power of two below 2^32 |
| A5 free | `atom.release` is a release operation on W (P9, P30) and covers the reader thread's earlier loads of the slots it frees (P33) | none |
| W7 as the acquire for reuse | `atom.acquire` is an acquire operation (P8, P36); observation order runs from the reader's add to the writer's read "through an optional sequence of atomic read-modify-write operations" (P43-P45); so the reader's release synchronizes with the writer's acquire (P46), and the writer's later stores are causally after the reader's loads and after the previous writer's stores (P41, P56): no data race between laps (P25), and no stale read (P69, P70) | [inference] the tail only grows, so a CAS that read a tail above `h - K` read a value at or after the add that freed slot `h mod K` in coherence order |
| successive deliveries | stream order (P47, G2): a later reader kernel starts after the earlier one completed, so its load of W cannot return an older tail (P70); within one kernel a ring has exactly one reader thread (4.2, I13) | none |
| counters | `red` and `atom` against `ld.relaxed` are morally strong (P11, P21-P23): single-copy atomicity (P63), no add lost (P64-P67); `atom.exch` on `STG_CUR` meets no concurrent access (kernel B runs after kernel A, P47) | [inference] a counter read during a run is a value some add wrote; exact only at a completion edge (section 6.3) |
| D6 copy | the copy is enqueued after kernels A and B on one stream (P47, G2) and no application kernel writes staging; a copy ordered after the writer's completion is class D (C5 claim 5, `R/step0b-checks-20261116/README.md`, C5 table). No copy meets a running writer | what the copy reads is all the driver text says (D7) |
| D7-D8 hand-over | end of the kernel's threads, end of the kernel (P48), completion of the stream's last task and return of the synchronize (P50), a successful query behaves the same (P52, D1) | [reading] that the driver's `cuStreamQuery` carries the edge the text states for the runtime's call (D9); inherited from 1531's delivery |
| D9 to the consumer | none from NVIDIA: CPU shared memory (C5 claim 8) | recommended practice only (X1, X2): release store of `prod`, acquire load by the consumer |

### 5.3 Interleavings considered

- **I1, one writer, the reader at any point.** Before W7: the reader sees the old head. Between W7
  and W10: the stamp is the previous lap's or 0, the reader stops (A2). During W9: the same; the
  payload is not loaded. After W10: the acquire reads the new stamp or still the old one (the model
  orders, it does not time: `F/basis.md` step 4); in the second case the record waits one delivery.
- **I2, a writer stalled 2.5 ms between W2 and W5, or W5 and W7.** The bind word cannot change once
  set. If W changed, the CAS fails and W6 is re-evaluated on the value the CAS returned. If W is
  bit-identical, the CAS succeeds and its own read is the acquire, so the reuse argument holds for
  the value read at the CAS, not for the stale load. An exact repeat of W after 2^32 reservations is
  therefore harmless: the slot index `h & (K - 1)` is the same on every lap of the 32-bit position
  because K divides 2^32, and `h - t < K` held at the CAS.
- **I3, a writer stalled between W7 and W9, inside W9, or between W9 and W10.** Its position is
  reserved and not committed. The reader stops at it at every delivery, for as long as it takes; no
  one else can be given that slot, because the tail cannot pass it. Other writers of the same ring
  can reserve at most K - 1 more positions and then count `DROP_FULL`.
- **I4, two kernels on two streams, same ring.** The CAS orders them; they get different positions
  and different slots. Each commits its own. A loser of four CAS in a row counts `CONTENDED`.
- **I5, two kernels, the first stalled (the case that limits the end-of-run promise).** Kernel B's
  lane reserves position p in a ring and stalls. Lanes of kernel A reserve p+1.. in the same ring
  (the documents allow a lane slot to be shared or a thread to have moved), commit, kernel A
  completes and the application synchronizes A's stream. The delivery that covers that synchronize
  stops at p: A's committed records in this ring are pending, not delivered, until B's lane commits.
  They are not lost and not miscounted, and the ring keeps accepting up to K - 1 records; after that
  `DROP_FULL`. Measured likelihood: no second warp reported a (SM, warp slot) within 471.8 us of the
  first (`F/shardload.md` C.2), 0 id changes under time slicing (`F/basis.md` section 6 item 6); the
  documents promise neither.
- **I6, the reader's tail add between a writer's W5 and W7.** The CAS fails once; the retry sees the
  new tail.
- **I7, the reader between a writer's bind steps.** A ring whose index was handed out but whose bind
  CAS has not happened yet has `W == 0`; the reader finds nothing. A ring bound after the reader
  loaded `POOL_NEXT` is walked at the next delivery.
- **I8, two binders for one lane slot.** Each takes a ring index; one CAS wins; the loser uses the
  winner's ring and counts `BIND_LOST` (its own ring stays empty and unused, 32 + K x SB bytes).
- **I9, the reader kernel does not run next to the writers, or late.** Not promised either way (G1,
  G3). Only latency and the fill level of the rings change.
- **I10, a delivery that times out.** The tails may already have moved. The records are in staging
  and the tasks are still queued; the next delivery waits for the same stream first (D1). They are
  lost only if the process ends first (section 6.4).
- **I11, an acquire that returns a stale stamp although the commit is earlier in wall-clock time.**
  Allowed (no clause bounds visibility in time, `F/basis.md` step 4). The reader stops one record
  early; nothing else follows.
- **I12, a reader thread and a writer on the stamp word of one slot.** Morally strong (strong, one
  address, 64-bit): the load returns the old or the new value whole (P63).
- **I13, two reader threads on one ring.** Must not happen: both would copy the same run and both
  would add to the tail, which delivers records twice and frees slots that were never taken, i.e.
  the reuse race. Excluded in two ways, both without any run-time condition: inside one kernel the
  ring-to-thread map is fixed by launch constants (4.2), not by a value loaded from memory, so a
  growing `POOL_NEXT` cannot make two threads pick one ring; between kernels, all deliveries run
  under `run_mutex` on one stream, so a reader kernel starts after the previous one completed (P47).
  The free step (A5) and the "successive deliveries" row of 5.2 rest on this.

### 5.4 Wrap of every counter

| word | width | wrap |
|---|---|---|
| head, tail (halves of W) | 32 bits each | arithmetic mod 2^32; `K <= 2^20`; the CAS masks the head so it cannot carry into the tail; the reader's `n << 32` add drops its carry off the top |
| stamp sequence | 32 bits | compared only with the stamp of the same slot one lap earlier, K positions apart |
| `POOL_NEXT` | 64 bits | grows by at most one per first touch of a lane slot and per bind race |
| `DROP_FULL`, sharded counters, `UNROUTED`, `OPEN_STOPS`, `BIND_LOST`, `TAKEN` | 64 bits | cumulative; 2^64 adds are out of reach |
| `STG_CUR` | 64 bits | exchanged to 0 every delivery; at most rings x q per delivery |
| `prod`, `cons` (queue) | 64 bits | cumulative record counts |
| sequence in the tag, as the consumer sees it | 32 bits per ring | the consumer extends it; a ring would need 2^32 records between two polls to alias |

## 6 Accounting

### 6.1 The identity

For one map and one owner process:

```
attempts = DELIVERED + PENDING
         + DROP_FULL + DROP_NO_RING + DROP_CONTENDED + DROP_TOO_LARGE + DROP_UNROUTED
```

| term | where it is counted | how it reaches the reader |
|---|---|---|
| attempts | **no word of its own.** Every helper-25 call ends in exactly one of W0 (too large), W3 / W3d (no ring), W6 (full), W7 after four CAS (contended), W11 (reserved), or the trampoline branch (not routed): the identity holds by enumeration of the code paths. An attempt counter would be one more sharded `red` per call (0.010-0.015 ns on mul_mat_vec_q, `R/probe-cost-20261117/README.md:203`); it is offered as a build option, not the default. The identity is tested with the tool's own count of return codes, as round k1 did (`R/rec-current-20261128/README.md` section 1) | - |
| DELIVERED | the agent's 64-bit sum of n over deliveries (D8); cross-check: the sum of the rings' `TAKEN` words | status word |
| PENDING | kernel A, step A7: the sum over rings of positions reserved and not taken at this delivery (committed or not), plus the records of a delivery in flight | status word |
| DROP_FULL | `red` on the ring's own header word (W6) | summed by kernel A, status word |
| DROP_NO_RING, DROP_CONTENDED, DROP_TOO_LARGE | `red` on (SM, lane) shards (W3, W7, W0) | summed by kernel B, status words |
| DROP_UNROUTED | the trampoline branch's generic atomic add on one device word (section 10.4) | kernel B, status word |

The head is 32 bits, so successful reservations have no cumulative device word; they are DELIVERED
plus PENDING. Because a drop burns no position, the sequence numbers a consumer sees from one ring
are gapless: a gap in a ring's sequence can only mean records that went down with their process
(6.4), and a consumer can check that by itself.

"Full" covers two causes the writer cannot tell apart: the ring is too short for the burst, or the
delivery is held back by the consumer's queue. The delivery side separates them: `LIMITED_BY_QUEUE`
counts deliveries cut or skipped for lack of queue space, `LIMITED_BY_STAGING` deliveries that used
all of g.

### 6.2 Status words (64-bit, cumulative unless marked)

0 DELIVERIES, 1 EXIT_DELIVERY, 2 OWNER_PID, 3 SYNCS_COVERED, 4 SYNCS_AT_EXIT,
5 LAUNCHES_AFTER_LAST_SYNC (0-5 as 1531, `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:46-70`),
6 DELIVERED, 7 PENDING (current), 8 DROP_FULL, 9 DROP_NO_RING, 10 DROP_CONTENDED, 11 DROP_TOO_LARGE,
12 DROP_UNROUTED, 13 DROP_NOT_OWNER, 14 PENDING_AT_EXIT, 15 RINGS_BOUND (current),
16 LANE_SLOTS_REFUSED (current), 17 BIND_LOST, 18 OPEN_STOPS, 19 LIMITED_BY_QUEUE,
20 LIMITED_BY_STAGING, 21 DELIVERY_TIMEOUTS, 22 BROKEN (flag), 23 ATTACH_REFUSED (flag),
24 GEOMETRY (K, P, S packed), 25-31 spare.

The agent writes them with relaxed atomic stores before the release increment of DELIVERIES, the
pattern of `MM:689-709`. A later owner adds its own deltas to the cumulative words instead of
overwriting them (1531's second owner overwrites, `F/delivery.md` a7).

### 6.3 When the identity is exact

After the application's kernels have completed, the application has synchronized all the streams
it used (or the context), and one delivery has run that covers that synchronize (`SYNCS_COVERED`):
every counter word then holds its final value, by kernel end, stream completion and the enqueue edge
(P48, P50, P49). During a run each word is a true earlier value and the sum can lag by the attempts
in flight.

### 6.4 Process exit and kill

- **Exit.** The `atexit` delivery repeats deliveries until PENDING is 0, the queue is full, or its
  bound of about 1.7 s is reached (`MM:895-963`), then stores EXIT_DELIVERY and PENDING_AT_EXIT (the
  records still in rings: a counted drop reason, "the process ended with records pending"). It is
  best effort: CUDA calls after main are undefined. The documented content is that of the last
  in-process delivery, and SYNCS_COVERED against SYNCS_AT_EXIT says whether the last synchronize was
  covered.
- **Kill.** No handler runs. Lost with the process: the rings' contents, a delivery in flight, and
  the device counters' increments since the last delivery. This is the one class that has no count,
  and it cannot have one: nothing survives that could hold it. What the reader sees: the owner's
  claim (an open-file-description lock, as 1533's) is gone, which the consumer's poll reports as
  OWNER_GONE, and DELIVERIES / SYNCS_COVERED say up to where the published counts are exact. With
  deliveries in the synchronize call, the uncounted part is bounded to attempts after the last
  covered synchronize.
- **A delivery that never completes in a live process** (the stream is stuck). The tails of that
  batch have moved and its records are in staging; they are kept and counted as PENDING for as long
  as the process lives, and no further delivery runs, so the rings fill and writers count
  `DROP_FULL`. If the process then ends, that batch is lost like the rings' contents: at most g
  records, visible as BROKEN and DELIVERY_TIMEOUTS, included in PENDING_AT_EXIT when the exit
  handler runs.
- Records already in the queue survive their producer and can still be consumed.

### 6.5 A process that is not the owner, and no device memory at all

- **A second application process while an owner is alive** gets its own device block with P = 0
  (header, counters and bind table, 143,360 B). Every attempt there ends at W3a with `r >= P`: a
  counted `NO_RING` drop on that process's own counters, which its agent adds to the shared word
  DROP_NOT_OWNER. A counted refusal (1531's refusal is uncounted, `F/delivery.md` a7).
- **No device block** (the allocation failed, or the domain count is not 1): there is nothing on
  the device to count into, so the attach fails closed. The routing pass throws for a module whose
  probes call helper 25 while a record map of the process has no block, which leaves the module
  unprobed (the existing behaviour for a call block that is not plain, `RT:745-759`), and the agent
  sets ATTACH_REFUSED. No attempt is made, so none is lost.

## 7 CPU view

### 7.1 Consumer API

Stage one keeps the bespoke poll and adds a `bpf()` view of the status:

- `bpftime_syscall_server__poll_gpu_ringbuf_map(int mapfd, void *ctx, void (*fn)(const void *,
  uint64_t, void *))` (today's symbol, `P/runtime/syscall-server/syscall_server_main.cpp:744-758`)
  accepts the new type: acquire-load `prod`, call `fn(payload, record bytes, ctx)` for every queued
  record in queue order, release-store `cons` every 4,096 records and at the end, return the count.
  An existing loader changes nothing but the map type it looks for.
- A second symbol, `bpftime_syscall_server__poll_gpu_record_batch(int mapfd, void *ctx,
  void (*fn)(void *ctx, const void *slots, uint64_t count, uint64_t slot_bytes))`, hands over
  contiguous runs of queue slots (tag + payload), so a consumer gets the lane slot and the sequence
  of each record and can keep up at rates where a call per record cannot.
- `bpf_map_lookup_elem(fd, &i, value)` for i = 0..31 returns status word i in the first 8 bytes of
  the value; update and delete fail with EPERM. If the tool declares a companion ARRAY named after
  the map (`<name cut to 12 bytes>_st`, at least 32 entries of 8 bytes), the delivery copies the
  words there too, the 1533 rule (`P/runtime/src/bpf_map/gpu/README.md:44-47`).

An idle consumer reads `prod` and `cons`: two loads per poll, whatever the grid or the ring count.

Not in stage one: a standard libbpf consumer. `ring_buffer__add` accepts only type 27 and
`perf_buffer__new` only type 4, and both can be served only by a CPU feeder that re-emits records
one by one at 164-396 ns each, at most 2.5M-6.1M records per second per feeder thread
(`F/consumers.md` 1.6, 1.7). The queue of this design is the feeder's input; section 11 lists it as
a later stage for tools below those rates.

### 7.2 Loss channel

The status words of 6.2, by reason, cumulative, refreshed at every delivery; read through `bpf()`
on the map, through the companion array, or (batch symbol) as a status snapshot handed to the
callback's caller. Order of loss relative to records: a delivery publishes its status words before
it publishes `prod`, so a consumer that reads the status after a poll sees drop counts at least as
new as the records it just received.

### 7.3 Ordering promise

1. **Within one ring** (one lane slot): records arrive in reservation order, and the sequence in
   the tag increases by one per record, mod 2^32, with no gaps.
2. **One thread within one launch:** its records are in its program order whenever they are in one
   ring (P68 on its own CAS operations), which is whenever its hardware position did not change
   between two calls. The documents allow a change (P88, P89, G14); none was observed. The tag shows
   the lane slot, so a consumer can tell.
3. **Across rings:** none. Records of different rings are interleaved in the queue in an order
   that means nothing, also within one delivery.
4. **One thread index across launches:** none: 81.0% of consecutive launches moved a thread index
   to another (SM, warp slot) (`F/shardload.md` C.3).
5. **Completeness at a synchronize** is conditional, see A9.

A time order has to come from a field the tool puts in the record; `%globaltimer` is a label, not a
guarantee (P90).

### 7.4 Several processes

- One consumer per map (one `cons` word), as today.
- One owner per map among application processes in stage one, claimed with an open-file-description
  lock as 1533 does, so that the queue has one producer and D2's free-space rule holds. Other
  application processes are counted refusals (6.5). When the owner exits or dies the next agent that
  needs the map becomes the owner with a fresh device block and continues the same queue.

### 7.5 An absent or slow consumer

The queue fills to Q records and stays there; deliveries then move nothing (`LIMITED_BY_QUEUE`),
the rings fill, and every further attempt is a `DROP_FULL` at the cost of the drop path (A2, A3).
Memory does not grow. The application's cost becomes the drop path plus one summary delivery per
200 ms. A consumer that starts late drains the queue's Q oldest records first.

## 8 The acceptance cases

All costs are [estimate] built from cited parts; none is a measurement of this design. The parts
are from empty kernels unless a real kernel is named, and they overlap with real work differently
there (`R/step0b-checks-20261116/README.md`, "What this means" item 8).

### A1, pp lane 0 (RoPE-K, 16,384 records per launch)

- **What happens.** The 384 lane-0 lane slots bind 384 rings during the first launch. Each launch
  puts 42.7 records per ring on average, at least 45 on some ring (`F/shardload.md` C.1c). The
  deliveries that follow take them all and free the rings before the next launch 9.4 ms later: the
  first one after an idle period moves 4,096 records and reports the rest as pending, the next one,
  2 ms later, runs at the full budget (q = 65,536 / 384 = 170 per ring).
- **Zero drops** needs K at or above the busiest ring's records between two deliveries. K = 64
  covers one launch with the readers' 1.50 allowance; whether a delivery falls into every 9.4 ms gap
  is not established (859 application synchronizes per item, about one per 1.4 ms on average
  [computed]; their spacing against the launches was not checked). K = 128 covers two launches.
- **Memory.** Section 2.4: 1.09 MiB device at the smallest setting, 2.4 MiB with margin, 20.0 MiB
  at the default budget.
- **Cost per record, 3-5 ns** [estimate]. Nearest measured composite: C4's `nosys` protocol (lane 0
  writes a 32-B record, releases at gpu scope, adds to a device counter), 3.22-4.51 ns per warp
  record (`R/step0b-checks-20261116/c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md:28-45`).
  Parts: a value-returning atomic by lane 0 on a per-warp word 1.57 ns per warp at one round, 0.634
  steady (`R/step0b-checks-20261116/c3-costparts/README.md:259-262`); a 32-B record by lane 0 and a
  gpu fence 2.58 ns per warp (C4 cost summary.md:16-20). Today: 87.7-92.0 ns.
- **Tokens/s, 2,410-2,438** [estimate], against 2,113-2,115 today and 2,509-2,521 base. Basis: the
  tool's zero point is 2,430-2,451 tokens/s [computed: 704 records per token = 2,162,688 / (6 x
  512), removed at 87.7 / 92.0 ns from 2,113.0 / 2,115.1], plus 704 x 3-5 ns per token. Deliveries in
  the default mode cost `lat` less than the +0.7 to +1.0 points of the in-call mode on pp512
  (`R/map-model-proto-20261116/README.md:38`); a record delivery's cost is unmeasured.

### A2, tg lane 0 (52M records per second on average, 77.8M at the 1 ms peak)

- **What happens.** 288 rings are bound (mul_mat_vec_q uses 288 warp slots). Loss is certain.
- **What is kept.** In each ring, the oldest records since space was last freed; new ones are
  dropped. Each delivery takes up to q = 227 records per ring (g = 65,536 over 288 rings).
- **What limits the delivered rate:** `min(consumer, g / period, 288 x K / period)`. With
  deliveries every 2 ms (about 12.7 application synchronizes per token [computed from 9,749 per
  item], and the 2 ms gap): g gives 32.8M/s; the consumer 19M/s loaded, 43.6M/s idle; the rings give
  9.2M/s at K = 64 and 36.9M/s at K = 256. **So a lane-0 tool at this rate needs K >= 256** (288 x
  256 x 24 B = 1.7 MiB of slots) for the consumer to be the limit; at K = 64 the rings are the limit
  and 82% is dropped [computed]. This is the factor-of-32 concession of section 1.2 item 5.
- **Where drops are counted.** `DROP_FULL` in the ring's header, summed into status word 8.
- **A dropped attempt costs 0.3-1.2 ns** [estimate]: two loads and one `red` by one lane of a warp.
  Part: a `red` by lane 0 on a per-warp device word 0.93 ns per warp at one round, 0.234 steady
  (`R/step0b-checks-20261116/c3-costparts/README.md:259-262`); the loads have no lane-0 figure.
  Today: 8.8-16.4 ns.
- **Tokens/s, about 42-43** [estimate], against 9.7 today and 45.9-46.7 for the probe alone.
  Basis: 765,952 attempts per token (`F/shardload.md` C.4), 37% reserved at 4 ns and 63% dropped at
  1 ns = 1.6 ms on 21.4-21.8 ms per token; the copy of 19M records per second is 0.43 MiB per ms,
  below the 1 MiB per ms that cost 0.6% on tg128 (`R/step0-checks-20261115/README.md:84`, a
  standalone copier); the reader kernels' own GPU time is unmeasured.

### A3, tg every thread (1,668M records per second, 15.7 billion attempts per process)

- **What happens.** 9,216 rings are bound (288 warp slots x 32 lanes). At most the delivered rate
  gets in (19M/s is 1.1% of the attempts); everything else takes the drop path: bind word, W, one
  `red` on the ring's own header.
- **The drop path costs 0.057-0.065 ns per attempt** [estimate], from three figures measured on
  this kernel: a strong load with its test 0.034-0.037, a second dependent load 0.013
  (`R/hash-round1-20261126/README.md:43-52`), a `red` on an uncontended shard 0.010-0.015
  (`R/probe-cost-20261117/README.md:203`). If the pre-check is not inlined, a call adds 0.016 (same
  hash-round1 table).
- **Tokens/s, about 42-44** [estimate], against 0.80-0.84 today and 46.7-47.0 for the probe alone.
  Basis: 24,510,464 attempts per token x 0.057-0.065 ns = 1.40-1.59 ms on 21.3-21.4 ms per token,
  43.5-44.1 tokens/s; reservations at about 1 ns for 19M per second are another 1.5-1.9%. Cross-check
  of the conversion: 0.061-0.069 ns per thread took this kernel from 60.5-60.9 to 55.2-55.6
  tokens/s (`R/probe-cost-20261117/README.md:196-222`).
- **Accounting.** attempts = DELIVERED + PENDING + DROP_FULL, each a 64-bit word.
- **What is kept.** Up to q = 7 records per ring per delivery, spread over all 9,216 lane slots in
  use; within a ring the oldest. K = 8 would hold that (2.0 MiB for 9,216 rings); a larger K only
  keeps older records waiting.

### A4, p32 every thread (rms_norm, 705,536 attempts per timed run)

- **What happens.** All 12,288 lane slots bind. A launch puts 1 or 2 records in each ring
  (`F/shardload.md` C.1a); at llama.cpp's own pace the busiest ring gets 4 per ms and 38 per 10 ms
  [estimate, C.1d].
- **Cost per record, 0.5-0.9 ns if the stores coalesce** [estimate]: the reservation and commit
  are the two operations C3 measured as `slot_cx`, 0.417 ns per thread (every lane, own word, empty
  kernel; `.../c3-costparts/real-run/run-20261116-001331/summary.md:212`); two 8-byte payload words
  between 0.06 (two coalesced 8-B stores) and 0.37 (half a 32-B record per thread)
  (`R/step0-checks-20261115/README.md:64-73`); two loads 0.03-0.05. One store instruction of a warp
  goes to 32 rings; the position-major layout makes those 32 slots adjacent when the lanes'
  positions are equal, otherwise they are scattered, and **scattered device stores from a helper
  have never been measured** (today's 54 ns and 238 ns are registered memory with inferred causes).
  First check 1 decides; its rule can retire the lane-slot key.
- **Tokens/s, 1,315-1,333** [estimate] at 0.5-0.9 ns (22,048 attempts per token on 738.8-740.4 us),
  about 1,240 if a record cost 3 ns; against 513-519 today and 1,350.6-1,353.6 with the record
  built and not sent.
- **Delivery.** At that speed the run produces about 30M records per second [computed: 705,536 in
  32 / 1,352 s], inside the range of the consumer (19M-43.6M/s) and of the default g (32.8M/s at
  2 ms): whether every record is delivered is then set by G, Q and the consumer (A7), and drops
  are counted `DROP_FULL`. The rings alone hold 786,432 records at K = 64, more than one timed run.

### A5, two streams through one shard at once

Today's collisions come from two kernels sharing thread indices. Here two kernels' threads sit on
different lane slots at any one time, so in practice they write different rings and nothing is
dropped while K suffices [inference from residency; not documented]. If two writers do meet on one
ring, the CAS gives them different positions (I4): nothing is torn, nothing is lost with a success
return, and a writer that loses four CAS in a row is a counted `CONTENDED` drop.

Cost [estimate]: the same path as A4 (every thread, 0.5-0.9 ns per record) or A1 (lane 0, 3-5 ns),
because a second stream changes nothing on the path; one more CAS (part of C3's 0.417 ns pair,
`.../c3-costparts/real-run/run-20261116-001331/summary.md:212`) only for a writer that actually
meets another on its ring. Today: 19.1% / 48.0% counted drops.

### A6, no silent class

| class | outcome |
|---|---|
| thread index | not used anywhere; no class |
| record size | larger than S or not a multiple of 8: `DROP_TOO_LARGE`, -7; smaller: delivered with its size in the tag |
| map size, rings full | `DROP_FULL`, -28 |
| pool empty | `DROP_NO_RING`, -12 (lane slots refused are also shown as a number) |
| slow or absent consumer | `DROP_FULL`, with `LIMITED_BY_QUEUE` naming the cause |
| a call the pass could not route | `DROP_UNROUTED`, -95 |
| a second application process | `DROP_NOT_OWNER` |
| no device block | no probe is attached; ATTACH_REFUSED |
| the process exits | delivered by the exit delivery, or PENDING_AT_EXIT |
| the process is killed | **not countable**: OWNER_GONE plus the last exact counts (6.4) |

### A7, the consumer is the limit

First-class parameters and their defaults: K (the declaration's `max_entries`), the ring budget
(32 MiB, giving P), G = 65,536 records per delivery, Q = 262,144 records, the cadence (2 ms after a
synchronize or while records move, 20 ms, 200 ms). Delivered rate =
`min(consumer, g / period, rings in use x K / period)`. An idle consumer's poll is two loads; an
idle delivery walks the bound rings on the GPU (one load each) and copies 96 KiB (the floor of g).

### A8, memory

`device = 143,360 + P x (32 + K x (S + 8)) + G x (S + 8) + 128` with P at most 12,288 by the
hardware and at most the ring budget; the bind table and counters are fixed by the hardware. Nothing
depends on the grid. For kernelretsnoop's declaration (56-B records, 16 entries): 12,288 x (32 + 16
x 64) = 12.4 MiB of rings, against 8,268 MiB today at RoPE-K's grid.

### A9, end of run

- **Delivered for certain** (documented route): every record that was committed before a
  delivery's reader kernel started and that has no open reservation before it in its ring, up to g
  records per delivery; with `BPFTIME_GPU_DELIVERY_AT_SYNC` that delivery runs inside the
  application's synchronize call, otherwise within 2 ms of it while the process lives.
- **The condition.** After a synchronize of the context, or of every stream in use (llama.cpp's
  three probed kernels ran on one stream, `F/shardload.md` gap 7), no reservation is open, so only
  the budget g stands between the rings and the queue: `ceil(PENDING / g)` deliveries empty them.
  After a synchronize of one stream while another stream's kernel still runs, records behind that
  kernel's open reservations wait for it (I5).
- **Best effort only:** the exit delivery (PENDING_AT_EXIT says what it left), and anything
  attempted after the last covered synchronize when the process is killed.

## 9 Position on the eleven open axes

1. **Where the payload lives: device memory**, in the rings. A reader kernel compacts it into a
   device staging buffer, a stream-ordered `cuMemcpyDtoHAsync` moves that to pinned host memory, and
   the agent copies it into the queue in the shared segment. Evidence: control words must be in
   device memory anyway (82-106 ns per atomic in registered memory); uncoalesced per-thread records
   cost 2.99 ns in registered against 0.748 ns in device memory
   (`R/step0-checks-20261115/README.md:64-73`); a copy ordered after its writer is documented and a
   reader in another process reading GPU-written memory during a run is not (`BRIEF.md` section 3).
2. **Shard key: the lane slot, as a hint,** through a bind table to rings handed out on first use.
   A1's lane-0 records bind 384 rings, not 12,288, and load them exactly as an (SM, warp slot) key
   would. When all 32 lanes of a warp write at once they touch 32 different words; the only shared
   word is the pool cursor, once per lane slot per process.
3. **Reservation and commit:** a relaxed pre-check and one acquire CAS on the packed head/tail
   word, plain payload stores, one release store of a per-slot stamp that names its lap. The reader
   stops at a reserved, uncommitted slot and comes back at the next delivery. Argument: section 5.
4. **One ring with head and tail per lane slot,** freed by the GPU reader's release add; no
   switching. A drop is detected before any reservation, burns no position, and is counted by a
   `red` on the ring's own word (full) or on (SM, lane) shards (other reasons).
5. **Delivery:** the agent's thread, after application synchronizes (2 ms gap) and on a timer
   (2 / 20 / 200 ms), optionally inside the synchronize call; budget `min(G, free queue space)`
   records; effect on the application and time per delivery unmeasured for records (A2-A4 give
   estimates); latency one period plus the delivery (0.1-0.7 ms for `lat`).
6. **Policy when full: keep the oldest, drop the new,** per ring; not the tool's choice. Overwriting
   the oldest would need a writer to free a slot the reader may be loading, for which there is no
   documented edge, and it would lose the exact counts.
7. **Loss channel:** cumulative counters by reason, published as status words readable with
   `bpf_map_lookup_elem` on the map and in a companion array (1533's rule).
8. **Ordering promise:** per ring, in reservation order, with a gapless sequence in the tag; none
   across rings; completeness at a synchronize conditional on no open reservation (7.3, A9).
9. **Consumer API:** today's dlsym'd poll, unchanged in signature, plus a batch symbol; the status
   through standard `bpf()`. A standard perf-buffer or ring-buffer consumer is a later stage through
   a CPU feeder and only for streams below 2.5M-6.1M records per second.
10. **Record size:** fixed slots of `value_size`; a record may be any multiple of 8 bytes up to it
    and its size travels in the tag.
11. **A new declared type** (1534 is the next free number of the series [inference,
    `F/delivery.md` c1]); 1527 stays as it is, for comparison and for existing loaders. `max_entries`
    changes meaning from "records per thread index" to "records per lane position", which is why the
    number should change too.

## 10 Fit with bpftime

### 10.1 Files

| file | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-156` | `BPF_MAP_TYPE_GPU_RECORD_RING_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 32` |
| `MH`, the ten switch sites of `F/delivery.md` c3 | one case each; `check_map_attr`: key 4, value a multiple of 8 up to 1,024, `max_entries` up to 2^20; `get_gpu_map_max_thread_count` returns P; `get_gpu_map_extra_buffer` returns the cached block address |
| new `P/runtime/src/bpf_map/gpu/nv_gpu_record_ring_map.{hpp,cpp}` | the shared-segment object: queue, `prod`, `cons`, status words, poll, lookup. No CUDA call in the server |
| `MM` | a third registered kind; kernels A and B as PTX strings at sm_70 in their own module with a warm-up launch and a `broken` flag; steps D1-D10; the exit loop; the block's allocation, zeroing and pinned staging |
| `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp` | allocation in the pre-pass before the binding guard, as `prepare_device_hash_copies` (`:635-737`), so the block exists before any module is patched; the owner claim; `map_info` |
| new `P/attach/nv_attach_impl/trampoline/gpu_rec_layout.h` | the only definition of the block's offsets, for the host, the device function, the pass and the kernels |
| new `P/attach/nv_attach_impl/rec/rec.cu`, `Makefile`, generated `rec_ptx.h` | `__bpftime_rec_emit` built at sm_70 and shipped as text without a module header (the devhash pattern, `P/attach/nv_attach_impl/devhash/Makefile:15, 31-38`) |
| `RT`, its header, `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055` | a descriptor list for the new type; the pass runs when such a map exists; helper id 25 is no longer skipped (`RT:1324-1328`) |
| `TR:529-585`, regenerated `trampoline_ptx.h` | the branch of 10.4 before the 1527 test |
| `P/runtime/src/bpftime_shm_internal.cpp:1775-1794`, `syscall_server_main.cpp`, `syscall-server.version` | the poll accepts the new type; the batch symbol |
| `P/runtime/unit-test/cuda/`, `P/attach/nv_attach_impl/test/` | child-process GPU cases with a consumer; routing cases with ptxas on the assembled module |

### 10.2 Routing pass or trampoline

The routing pass, for every call in the form all seven tools produce. New pass code: read the
constant map from `param1` (the `p1` pattern exists, `RT:1278-1279`), the constant size from
`param4`, the data pointer from `param3` through `stack_slot` (`RT:375-400`); never take the zero
register that `ctx` and `flags` share for the map. It emits W1-W6 inline with the geometry as
immediates and a call of `__bpftime_rec_emit(header address, ring index, w, data pointer, packed
constants)` for the rest, and inserts the function's text once before the module's first function
(`RT:1834-1853`, the S7 rule). The inline part uses only explicit `.global` forms, which
`guard_generic_atomics` leaves alone (`RT:589-594`). A call block that is not plain, or a map or
size that is not constant, is left to the trampoline; it does not throw (for 1533 a throw leaves the
module unprobed; here that would be an uncounted loss of every attempt).

### 10.3 `map_info`

`enabled`, `key_size` 4, `value_size` = S, `max_entries` = the declared ring length (K is its
power-of-two round-up, computed by the layout header), `map_type` 1534, `extra_buffer` = the device
block's address, `max_thread_count` = P. Everything else follows from (K, S, P). No constant memory
beyond the existing 40 bytes per map is used (24,568 B stay free).

### 10.4 The sm_61-legal fallback

```
if (map_info.map_type == BPF_MAP_TYPE_GPU_RECORD_RING_MAP) {
    atomic add of 1 on the 64-bit word at map_info.extra_buffer + 64;   // generic atom.add
    return -95;
}
```

A generic `atom.add.u64` is legal in the trampoline's sm_61 source and is a relaxed gpu-scope
atomic in a module compiled for sm_87 (P76, P77; `ATOM.E.ADD.64.STRONG.GPU`,
`F/delivery.md` e2), so it is morally strong with kernel B's `ld.relaxed`. The branch does not write
a record: the write needs the acquire CAS and the release store, and their sm_61-legal stand-ins
(`membar.gl` before a relaxed or volatile store) are a release pattern only under the `fence.sc`
reading (`F/basis.md` step 3). A block address of 0 cannot reach the branch (6.5).

### 10.5 Registers

The inline part declares, in its own braces as `sum_lookup` does (`RT:761-804`), 2 predicates, 3
32-bit and 3 64-bit registers; the rest is a call, and the routed 1533 update (a call with six
arguments) left mul_mat_vec_q at 56 registers and 36 warps per SM
(`R/hash-build-20261127/s0/S0.2-result.md:20-24`). What a helper-25 probe does to the four kernels
(32 / 255 / 56 / 32 registers, 48 / 8 / 36 / 48 warps per SM,
`R/map-model-proto-20261116/ptx/ptxas_check-final.txt:2-9`) is not recorded; mul_mat_q is at the
limit with 60 spills. First check 5.

## 11 Stage one, and later

**Stage one** (the smallest thing that meets A1-A9 as stated in section 8): the new type; the
device block with bind table and fixed pool; the routed writer and the counting fallback; kernels A
and B; staging in device memory with the stream-ordered copy and a `memcpy` into the queue; today's
poll symbol and the status through `bpf()`; one owner with counted refusal of others; the exit
delivery; fail-closed attach without a device block. Policy drop-new, per-ring order.

**Later, in the order I would take them:**
1. The batch poll symbol and a status snapshot with each batch.
2. The copy straight into the queue's free region in the registered shared segment (no pinned
   staging, no `memcpy`): the driver's copy writes host memory of this process and the consumer
   reads it only after `prod` moved; measured first.
3. **Rings that follow use:** the pool allocated in tiers when the delivery sees it running out,
   and ring lengths rebalanced within a fixed total. The packed word makes the second one safe: a
   ring is provably empty and quiet when one CAS sees `head == tail`, so the reader can swap a
   lane slot to a ring of another length with that CAS and a release, at empty points only. This is
   the repair for the factor of 32 (section 1.2 item 5).
4. Marks that let the reader deliver committed records behind an open reservation without freeing
   them, if `OPEN_STOPS` is ever seen outside a constructed test.
5. Several application processes, each with its own queue in the map object.
6. A standard perf-buffer presentation: a feeder thread that re-emits queue records with
   `bpftime_perf_event_output` and feeds the drop counts to `lost_cb`, for low-rate tools.
7. Threads that emit several records per launch: stage them in the 1530 area and write them with
   one reservation of n positions and one release at the thread's end (section 1.2 item 6).
8. Unrouted calls through the device function instead of a counted drop; helper 130.

**Not planned:** overwrite-oldest (axis 6); blocking when full; a warp-level reservation.

## 12 Risks, and what would falsify the design

1. **The ring length cannot follow lane usage.** One K per map must serve whatever lanes write; a
   lane-0 tool at tg rates needs K = 256 where an every-thread tool needs 8 (A2, A3), and a small
   ring budget is safe only when someone knows the tool is a lane-0 tool. With a budget below the
   lane slots in use, the first arrivals take the rings and the others are refused for the life of
   the process (counted). Falsifier: tool authors cannot be asked to choose K by lane usage; then
   stage one needs item 3 of "later" before it is usable, or a coarser key.
2. **Every cost in section 8 is an estimate from parts.** The write is 1527's geometry (one store
   instruction, 32 rings) in a memory where only coalesced stores were ever timed. Falsifier:
   first check 1's thresholds.
3. **A3's margin is thin.** 0.057-0.065 ns per dropped attempt is 6.5-7.5% of the probe-alone token
   time; an acquire or a load that costs more on the real kernel than in its proxy takes the case
   out of "near".
4. **The in-order reader rests on one resident per lane slot in practice.** If the Orin does share
   or move lane slots in ordinary runs, rings stall behind open reservations and the end-of-run
   promise weakens (I5). Falsifier: `OPEN_STOPS` above zero in single-stream llama.cpp runs.
5. **Capacity per period.** Delivered rate is capped by rings in use x K / period, and the period
   is bounded below by a delivery floor of 0.1-0.7 ms that was measured for fixed-size snapshots
   only. If a 2 ms cadence costs tg128 more than a few points, K has to grow instead.
6. **Kill leaves an uncounted class** (6.4). Bounded by the delivery cadence, not removable.
7. **Readings this design inherits:** that the driver's `cuStreamQuery` carries the documented
   edge (D9); the CPU hop to the consumer (no NVIDIA text); one memory synchronization domain
   (checked at start-up). It adds none of its own: no `fence.sc` reading, no acquire-fence reading,
   no alias assumption, no copy against a running writer.
8. **Inherited limits of the delivery machinery:** `cudaDeviceReset` or a destroyed context frees
   the block under the delivery; a module loaded before the block exists is not covered on the late
   path (`F/delivery.md` gaps); routed code carries the block's address as immediates.
9. **Tools whose map or size is not a constant get counted drops only** in stage one.
10. **Other hardware.** More than 8 SMs or 64 warp slots fold onto the table by the masks: still
    correct (the CAS arbitrates), slower, and the in-order reader then really has several residents
    per ring. The design is sized for this board.

## 13 First checks, with decision rules written now

None needs a bpftime build: PTX override directories (`F/delivery.md` c9) and standalone CUDA
harnesses in the style of step 0b. Every timed check follows the rec-current rules (two passes,
zero point `none`, resolution stated).

1. **The write and the drop path in device memory, on real kernels.** Override helper 25's body on
   rms_norm p32 (every thread, 16-B record) with three forms over a hand-built block: (a) this
   design, position-major slots; (b) the same, ring-major slots (a warp's stores scattered); (c) a
   comparator: one ring per (SM, warp slot), every lane reserves with a value-returning `atom.add` on
   the warp slot's cursor and commits with the same release store. Then the three drop paths on
   mul_mat_vec_q tg128 every thread with rings pre-filled.
   - (a) at or below 2 ns per record over `none`: the key and the layout stand.
   - (a) above 2 ns and (c) at least 25% cheaper: the lane-slot key is retired for every-thread
     tools. This design's protocol does not move to the coarser key (a CAS shared by 32 lanes
     retries), so that outcome hands the case to a fetch-add design.
   - (b) minus (a) below 0.2 ns: the position-major layout is dropped as unnecessary.
   - drop path of (a) at or below 0.09 ns per attempt over the probe alone (10% of a 21.3 ms
     token over 24.5M attempts): A3 stands. Between 0.09 and 0.15: move W into the bind table's
     entry (one load instead of two, 288 KiB more) and measure again. Above 0.15: A3 is not met with
     this key; report before building.
2. **The protocol under stress** (standalone, a child process per case): writers on two streams, a
   second process forcing 2.5 ms gaps, a reader kernel looping on a third stream; K = 4 to 16 so
   that full rings, reuse and the 2^32 wrap (rings started near it) all occur; records carry thread
   index, a per-thread sequence and a check word. Pass: over 10^8 records, every reserved record
   delivered exactly once, none torn, every ring's sequence gapless, and the tool-side counts of
   return codes equal to the status words. Controls expected to fail: relaxed CAS with a relaxed
   stamp store, freeing before copying, no stamp compare. Rule: one violation by the protocol proper
   stops the build until the hole in section 5 or in the code is found. A control that does not fail
   is noted and changes nothing (measured agreement moves no class).
3. **The acquire and release forms on a real kernel:** `atom.acquire.cas` against `atom.relaxed.cas`;
   `st.release.gpu` against `st.relaxed.gpu` and against `fence.acq_rel.gpu; st.relaxed.gpu` (an
   equally literal release pattern, P31), every lane, both kernels. Rule: a documented pair stays
   whatever it costs; the cheaper of the two release forms is used if they differ by more than the
   resolution; a pair above 1 ns per record on a real kernel is reported before building (A4's
   estimate is then off by a factor of two).
4. **A delivery that moves records,** inside llama-bench pp512 and tg128: idle; 16,384 records in
   384 rings; 65,536 in 9,216 rings; periods of 1, 2 and 20 ms; staging in device memory with the
   ordered copy against kernel A storing straight into pinned memory. Rules: 65,536 records in at
   most 1 ms per delivery and the 2 ms period within 2 points on tg128: the defaults stand;
   otherwise the default period becomes the shortest one within 2 points and section 8's K values
   are restated for it. The staging variant with the lower cost to the application is taken if they
   differ by more than the resolution; otherwise device staging with the copy (fewer readings).
5. **Occupancy:** ptxas on the four routed llama.cpp modules. Rule: registers and warps per SM as
   in `ptxas_check-final.txt`: the inline pre-check stays. A kernel that loses an occupancy step
   gets the call-only form; if mul_mat_q does not compile with the inline part, call-only
   everywhere and A3's estimate rises by 0.016 ns.
6. **The burst per ring and the delivery gap on RoPE-K lane 0:** one raw record run with today's
   path (2,162,688 records, 34.6 MB, `F/shardload.md` F.9) with the synchronize times logged. Rule:
   per-launch maximum per (SM, warp slot) at most 64: K = 64 holds a launch; 65-128: K = 128. If any
   gap between two RoPE-K launches holds no application synchronize: A1's zero-drop setting is K for
   two launches.
7. **Start-up facts, read once on the board:** the memory synchronization domain count (not 1: the
   map is refused); whether untouched `cuMemAlloc` memory is committed (if it is, the default ring
   budget should be a few hundred rings with tiers, not 12,288); whether llama.cpp ever uses a
   second stream with probed kernels (if it does, I5 is live and `OPEN_STOPS` must be watched).

## 14 Decisions that are the user's

1. A new declared type (1534) or a changed 1527. This design assumes a new type because
   `max_entries` changes meaning.
2. Policy when full: this design offers drop-new only. If overwrite-oldest is wanted, this design
   is the wrong one.
3. The loss channel: status words on the map itself, the companion array, a stats symbol, or all.
4. The ordering promise as stated (per ring, gapless sequence, nothing across rings, conditional
   completeness at a synchronize), or the stronger completeness at the price of "later" item 4.
5. The consumer API: keep today's poll symbol as the stage-one interface and add the batch symbol,
   or wait for a standard presentation.
6. Return codes: negative errno (as 1533) or today's positive 0-3.
7. Defaults that trade memory for drops: the ring budget (32 MiB, i.e. all 12,288 rings where they
   fit, against a few hundred), what `max_entries` means, G, Q, the 2 ms cadence, and whether
   deliveries run inside the application's synchronize by default.
8. Whether an attempt counter (one more `red` per call) is on by default, so that the identity can
   be read without a tool-side count.
9. Whether "no device block: the probe is not attached" is acceptable as the fail-closed rule.
10. Whether calls the pass cannot route may be counted drops in stage one.
11. Whether the uncounted class at a kill, bounded by the delivery cadence, is acceptable as
    declared.
12. A second application process: counted refusal in stage one, or its own queue first.
