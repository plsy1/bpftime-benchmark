# Switched append buffers in device memory: a record stream bounded by the hardware

Design for `../BRIEF.md` (2026-11-29). Design only: nothing was built, nothing was run on the GPU,
no git ref was touched. Starting point given to this designer: switched append buffers in device
memory.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`P` = `/home/jetson/src/bpftime-proto-70f7` (tip 004216068), `F` = `W/proto/recdesign/facts`.
`MM` = `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`,
`RT` = `P/attach/nv_attach_impl/nv_thread_local_routing.cpp`,
`TR` = `P/attach/nv_attach_impl/trampoline/default_trampoline.cu`.

Quote references: `basis P46` means quote P46 in `F/basis.md` section 1 (PTX ISA 9.5, machine-checked
there against its line); `G..` the programming guide, `D..` the driver API, same file.
Tags: [reading] = the text supports the step but does not say it in so many words; [inferred] = my
derivation from quoted text; [computed] = arithmetic on cited figures; [estimate] = a figure nobody
measured.

Words used here: *shard* = one cursor word with its two buffers; *lap* = the time a buffer is the
active one between two reader operations; *seal* = the reader's exchange on the cursor word that
ends a lap; *pass* = one run of the reader (two kernels on the agent's stream); *attempt* = one
helper-25 call.

---

## 1 Summary

- **One cursor word per shard does everything a writer needs.** The word holds a `closed` bit, the
  index of the active buffer and the position. A writer's single value-returning
  `atom.acquire.gpu.add` on it returns all three, so choosing the buffer and reserving the slot are
  one read-modify-write. There is no separate "active buffer" word, so no writer can read a stale
  selection and land in a retired buffer, and there is no overshoot into a retired buffer to handle.
- **The seal is the reader's `atom.acq_rel.gpu.exch` on the same word.** It installs the other
  buffer at position 0 and returns the old word; the old position is the exact number of attempts of
  the lap that just ended (reserved = min(position, capacity), dropped = the rest).
- **Each lane commits its own slot** with `st.release.gpu` on the slot's first word; the reader
  takes a slot only after `ld.acquire.gpu` of that word returned the commit tag. A slot that is
  reserved and not committed is skipped and remembered in a bitmap; the reader never waits on it.
- **A buffer is reused only when every slot reserved in its last lap was committed and gathered.**
  The chain old writer's release -> reader's acquire -> (stream order of the reader's kernels) ->
  reader's exchange (a release) -> new writer's acquiring add -> new store is made of documented
  edges only (section 5.3). A buffer with a stuck slot stays retired; its shard goes on with the
  other buffer in a close, gather, reopen cycle, and every attempt that meets a closed or full
  cursor is a counted drop.
- **A dropped attempt costs one strong load and one `red`** on a counter sharded by (SM, lane): the
  writer looks at the cursor first and does not touch it when it is full or closed.
- **The reader** is two kernels on the agent's existing delivery stream (a switch kernel, one thread
  per shard; a gather kernel, one thread per 64 slots), triggered by the application's synchronize
  calls and a timer. All reader decisions are taken on the device from reader-owned words in stream
  order, so a pass that the CPU side gave up on cannot be repeated or half-applied.
- **Hand-over**: gather kernel -> pinned staging -> agent thread (after a successful query of its
  own stream) -> a single-producer single-consumer byte queue in the shared segment -> the tool. The
  agent seals a shard only if the queue has room for a whole buffer, so nothing is ever dropped on
  the CPU side; a slow or absent consumer turns into counted `full` drops on the device at the price
  of a dropped attempt.
- **Shard key**: (SM) x L lane groups, L in {1..32} from the declaration, default L = 1 (8 shards on
  the Orin). The key only spreads load; exclusivity comes from the atomic.
- **Memory** for A1 (16-B records, burst budget 16,384, headroom 2): device 1.53 MiB, pinned staging
  0.77 MiB, queue 2.0 MiB; nothing depends on the grid (formula in 2.8).
- **Not claimed**: zero drops on A1 is a first check with a rule (13, K5), not a result; the writer's
  cost on a real kernel and the reader's cost to the application are estimates until K1 and K6 ran.

---

## 2 Layout

### 2.1 Declaration and derived geometry

A tool declares a new map type (position on axis 11; the number is the user's decision):

```c
struct { __uint(type, 1534);            /* GPU record stream */
         __uint(key_size, 4);
         __type(value, struct rec);     /* V = value_size: slot payload, a multiple of 8, 8..4096 */
         __uint(max_entries, 16384);    /* N = burst budget: records one burst may hold, whole device */
         __uint(map_flags, 0);          /* bits 0-2: log2 of L (lane groups per SM), default 0 */
} rb SEC(".maps");
```

| symbol | meaning | rule | Orin, A1 |
|---|---|---|---|
| M | SM shards | smallest power of two >= SM count (as 1531, `MM:1400-1415`) | 8 |
| L | lane groups per SM | 1 << (map_flags & 7), at most 32 | 1 |
| S | shards | M x L | 8 |
| H | headroom factor | env `BPFTIME_GPU_REC_HEADROOM`, default 2 | 2 |
| C | capacity of one buffer, slots | smallest power of two >= max(64, H x N / S) | 4,096 |
| K | buffers per shard | 2 (the cursor has room for 8) | 2 |
| V | payload bytes per slot | value_size | 16 |
| T | slot stride | 8 + V | 24 |
| Q | queue bytes | env `BPFTIME_GPU_REC_QUEUE_BYTES`, default smallest power of two >= 2 x S x C x (8 + V) (two passes' worst case, 4.2), at least 256 KiB | 2,097,152 |

`max_entries` is a budget in records, not a per-thread count: nothing in the geometry reads the
launch grid. `map_flags` reaches the handler today (`attr.flags`, `P/runtime/include/bpftime_shm.hpp:33`,
`P/runtime/syscall-server/syscall_context.cpp:905`).

### 2.2 The device block (one `cuMemAlloc`, zeroed before its address is published)

All offsets are multiples of 8; every word is 64 bits. "Writers" = GPU programs in application
kernels; "reader" = the two reader kernels.

| part | size | who writes | who reads | access form |
|---|---|---|---|---|
| header | 64 B | agent, before publication (`cuMemcpyHtoD` on a private stream, synchronized) | fallback branch, reader | plain loads |
| `cur[s]`, s < S | S x 64 B (8 B used, one line each) | writers (`atom.acquire.gpu.add`), reader (`atom.acq_rel.gpu.exch`) | writers (`ld.relaxed.gpu` hint), reader (`ld.relaxed.gpu` peek) | every access strong, .gpu, 64-bit, one address |
| `ctr[c][j]`, c < M x 32, j < 8 | M x 32 x 64 B = 16,384 B | writers (`red.relaxed.gpu.add`; the fallback's generic `atom`) | reader (`ld.relaxed.gpu`) | strong, .gpu |
| `rs[s]` reader state | S x (192 B + K x C/64 x 8 B) | reader only | reader only | plain; ordered by stream order (5.2 R5) |
| slots | S x K x C x T | word 0: writer (`st.release.gpu`), reader (`st.relaxed.gpu` clear); payload: writer (plain `st`) | word 0: reader (`ld.acquire.gpu`); payload: reader (plain `ld`) | see 5.2 |

Counter columns j (per (SM, lane) line): 0 `fast_full`, 1 `fast_closed`, 2 `size`, 3 `unrouted`,
4 `not_owner`, 5-7 spare. The counter shard is always c = (%smid & (M-1)) x 32 + %laneid, whatever L
is (the 1531 form, `TR:265-277`).

Header words: magic and layout version, M, L, C, K, V, a `counters_only` flag (2.7), the block size.

### 2.3 The cursor word

```
bit 63      CLOSED   1 = the shard has no active buffer
bits 62-60  BUF      index of the active buffer (stage one uses 0 and 1)
bits 59-0   POS      attempts that reached the cursor in the current lap (grows past C: overshoot)
```

- Zero (the allocation's state) means: open, buffer 0, position 0.
- A writer adds 1. The carry out of POS into BUF needs 2^60 = 1.15 x 10^18 adds on one shard
  between two reader exchanges; at A3's whole-device peak of 2,490M attempts/s
  (`R/rec-current-20261128/README.md` section 7) aimed at one shard that is 14.6 years [computed].
  The reader also takes the overshoot out on every pass (4.3, CLAMP), and the fast drop path keeps
  writers off a full cursor, but the bound does not rest on either.
- There is no lap number in the word. Laps are told apart by the reuse rule (4.7), not by a tag; the
  reader keeps a 64-bit lap count per shard (`rs.epoch`) for the consumer's ordering.

### 2.4 A slot

```
word 0   commit word: 0 = not committed in this lap;
         tag = 1<<63 | size<<48 | (pos & 0xFFFFFFFFFFFF)   (size in bytes, pos = the slot's index)
word 1.. payload, V bytes, 8-byte words
```

Slot address: `slots + (((s x K + b) << log2 C) + pos) x T` for shard s, buffer b.

### 2.5 Reader state `rs[s]` (device memory, touched by reader kernels only)

`epoch` (laps started on this shard), `closed`, `act` (active buffer index), `hold` (passes held
with the other buffer pending), `heldq` (a pass refused this shard queue room since its last seal);
per buffer b: `st[b]` (FREE / ACTIVE / RETIRED), `ep[b]` (the lap it holds), `n[b]` (reserved
slots, at most C), `gath[b]` (its gather ran), `pend[b]` (uncommitted slots left);
the **gather job** `job_pass`, `job_buf` (a buffer index or NONE), `job_ep`, `job_n`: written by the
switch thread in every pass and only read by the gather kernel; `gatherdone` (the pass number of the
last job the gather kernel executed for this shard: written by one gather thread, read only by the
switch thread of a later pass);
cumulative counts `reserved`, `full_burst`, `full_queue`, `closed_cur`, `late`, `tag_mismatch`,
`exit_lost`; and `todo[b][C/64]`, one bit per slot that was reserved and not yet gathered.

### 2.6 Pinned staging (host memory from `cuMemAllocHost`, written by reader kernels through its device pointer, as `MM:1297-1304`)

Per shard: a 256-B header (pass number, the gather job's lap and `n` or none, late count, the row
of 4.3 that was taken, the shard's state
and cumulative counts, the shard's share of the `ctr` sums, a peek of the open cursor); `stag[C]`
(the commit tags of the gathered slots, 0 where not gathered); `spay[C x V]` (payloads at the slot's
own index); a late area of 64 entries x (16 + V) B. Staging holds one buffer per shard because a pass
has at most one gather job per shard (4.3).

### 2.7 Shared-segment objects (the tool's process and the application's process both map them)

- **Record queue**: Q bytes, single producer (the owning agent's delivery thread), single consumer
  (the tool). `tail` and `head` are 64-bit byte counts, each release-stored by its one writer and
  acquire-loaded by the other side. Entries are *batches*; a batch never wraps (a PAD entry fills the
  end, the rule of bpftime's CPU ring buffer, `P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:352-373`).
- **Batch**: 40-B header `{u32 kind (RECORDS, POSITIONED, COUNTS, PAD); u16 shard; u16 flags; u32
  count; u32 rec_size; u64 epoch; u64 first_pos; u64 dropped_after}`. RECORDS: `count x rec_size`
  bytes, the records at positions first_pos, first_pos + 1, ... (a buffer gathered without a hole).
  POSITIONED: `count x (8 + rec_size)` bytes, each record behind its own position (a buffer with
  holes, and late records, flag LATE). A COUNTS entry carries the cumulative status words 6-16 below
  as of that pass.
- **Status words** (64-bit, in the map object; read with `bpf_map_lookup_elem(fd, key = max_entries + i)`
  as 1531/1532 do, `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:16`, and copied into a companion
  ARRAY named `<name cut to 12>_st` when the tool declares one, as 1533 does,
  `P/runtime/src/bpf_map/gpu/README.md:44-71`):

  | i | word | kind |
  |---:|---|---|
  | 0-5 | DELIVERIES, EXIT_DELIVERY, OWNER_PID, SYNCS_COVERED, SYNCS_AT_EXIT, LAUNCHES_AFTER_LAST_SYNC | as 1531 (`nv_gpu_model_maps.hpp:46-70`) |
  | 6 | RESERVED | cumulative: slots reserved in sealed laps |
  | 7 | GATHERED | cumulative: records placed in the queue |
  | 8 | DROP_FULL_BURST | cumulative |
  | 9 | DROP_FULL_QUEUE | cumulative: full while the queue had no room for this shard |
  | 10 | DROP_CLOSED | cumulative |
  | 11 | DROP_SIZE | cumulative |
  | 12 | DROP_UNROUTED | cumulative |
  | 13 | DROP_NOT_OWNER | cumulative, added by every non-owning process (CPU `fetch_add`) |
  | 14 | DROP_EXIT | cumulative: on the device at the exit delivery and not placed |
  | 15 | PENDING | gauge: reserved in sealed laps, not yet gathered |
  | 16 | OPEN_POS | gauge: sum of the open cursors' positions as peeked by the last pass |
  | 17 | CONSUMED | cumulative, written by the consumer |
  | 18-25 | QUEUE_BYTES, SHARDS_CLOSED, STUCK_SLOTS, PASSES, PASSES_NO_ROOM, PASS_TIMEOUTS, READER_STATE, LAST_PASS_NS | gauges and events |
  | 26-27 | TAG_MISMATCH, REFUSED_PROCESSES | must stay 0 / count |
  | 28 | GEOMETRY | M, L, C, K, V packed |
  | 29 | INCOMPLETE_PASSES | passes that did not advance SYNCS_COVERED (4.5) |

- A process that does not own the map allocates a **counters-only block** (header + `ctr`, 16,448 B)
  and no ring (4.9).

### 2.8 Total memory

```
device  = 64 + 64 S + 2,048 M + S (192 + K C / 8) + S K C (8 + V)
staging = S (256 + 8 C + C V + 64 (16 + V))
queue   = Q
```

A1 (M = 8, L = 1, S = 8, C = 4,096, K = 2, V = 16):

| part | bytes [computed] |
|---|---:|
| slots 8 x 2 x 4,096 x 24 | 1,572,864 |
| header 64 + cursors 512 + counters 16,384 + reader state 8 x (192 + 1,024) = 9,728 | 26,688 |
| **device** | **1,599,552 (1.53 MiB)** |
| staging 8 x (256 + 32,768 + 65,536 + 2,048) | 804,864 (0.77 MiB) |
| queue | 2,097,152 (2.00 MiB) |
| **all** | **4,501,568 (4.29 MiB)** |

For comparison: the A1 run today reserved 204.0 MiB (524,288 rings of 408 B,
`R/rec-current-20261128/README.md` section 5 table); `F/shardload.md` C.4m gives 1,024 KiB of payload
for (SM) at a power-of-two capacity, doubled; the 1,536 KiB of slots here are that figure times 24/16
for the commit word. With H = 4 (one missed pass tolerated, section 8 A1) the device part is
3.03 MiB [computed].

---

## 3 Writer path

### 3.1 What reaches the device function

The routing pass rewrites a helper-25 call block whose map (param1), size (param4) and data address
(param3, `%SP` + constant) are constant at patch time (the form of all seven surveyed tools,
`F/consumers.md` 3.1, 3.2) into a call of one device function, text at sm_70 inserted before the
module's first function (`RT:1834-1853`):

```
call (ret), __bpftime_rec_out, (base, geom, data)      // base, geom: 64-bit immediates; data: the stack address
```

`geom` packs log2 M, log2 L, log2 C, T and size/8. The size is checked at patch time: size > V or
size not a multiple of 8 is rewritten into `call (ret), __bpftime_rec_count, (base, 2)` (counter
column `size`, return -E2BIG). ctx and flags are ignored (never read today, `F/consumers.md` 1.5).

### 3.2 `__bpftime_rec_out`, step by step

| step | PTX-level operation | semantics and scope |
|---|---|---|
| W0 | `mov.u32 %sm, %smid; mov.u32 %ln, %laneid;` s = ((sm & (M-1)) << log2 L) \| (ln & (L-1)); `cur` = base + 64 + (s << 6) | ids are a hint for spreading (basis P88, P89, G14); any value gives a valid shard |
| W1 | `ld.relaxed.gpu.global.u64 %h, [cur]` | strong load, a hint only. If CLOSED(h): go F2. If POS(h) >= C: go F1 |
| W2 | `atom.acquire.gpu.global.add.u64 %v, [cur], 1` | select and reserve in one RMW; an acquire operation (basis P8, P36). If CLOSED(v): return -EAGAIN (the cursor counted it). p = POS(v); if p >= C: return -ENOSPC (the cursor counted it). b = BUF(v) |
| W3 | slot = slots + ((((s << 1) + b) << log2 C) + p) x T; for each 8-byte word w of the record: `ld.u64 %t, [data + 8w]` (the probe's own stack), `st.global.u64 [slot + 8 + 8w], %t` | weak stores into a slot only this thread holds in this lap |
| W4 | `st.release.gpu.global.u64 [slot], tag` with tag = 1<<63 \| size<<48 \| p | the commit: a release operation on the slot's word 0 (basis P29, P30); covers W3 because W3 is earlier in this thread's program order (basis P33) |
| | return 0 | |
| F1 | `red.relaxed.gpu.global.add.u64 [ctr + c x 64 + 0], 1`; return -ENOSPC | counted `fast_full`; the cursor is not touched |
| F2 | `red.relaxed.gpu.global.add.u64 [ctr + c x 64 + 8], 1`; return -EAGAIN | counted `fast_closed` |

The function has no loop except the word copy and no wait: it is wait-free per lane. It uses no warp
collective, so it is correct for any set of active lanes (the per-lane baseline, BRIEF section 3).

### 3.3 Returns

| return | meaning | where it is counted |
|---|---|---|
| 0 | record stored and committed | cursor (POS < C in its lap) |
| -ENOSPC (-28) | buffer full | cursor overshoot, or `ctr.fast_full` |
| -EAGAIN (-11) | shard closed (a gather of its only usable buffer is under way, or exit) | cursor while closed, or `ctr.fast_closed` |
| -E2BIG (-7) | record larger than V or not a multiple of 8 | `ctr.size` |
| -EOPNOTSUPP (-95) | the call form could not be routed (3.4) | `ctr.unrouted` |
| -EBUSY (-16) | another process owns the stream | `ctr.not_owner` in this process's counters-only block |

Negative errno values follow the uapi text ("0 on success, or a negative error", `F/consumers.md`
1.5) and 1533's precedent; 1527 keeps its 0/1/2/3. Whether to change what tools observe is the user's
decision (14).

### 3.4 The sm_61-legal fallback in the trampoline

`_bpf_helper_ext_0025` (`TR:529-585`) gets one more branch before the 1527 test: for type 1534 it
loads `map_info[map].extra_buffer`; if it is non-zero it does one generic `atomicAdd` (compiles to
`ATOM.E.ADD.64.STRONG.GPU`, `R/step0-checks-20261115/README.md:98`) on `ctr[c].unrouted` and returns
-EOPNOTSUPP. It never reserves and never stores: the reuse argument needs an acquire on the
reservation, and `.acquire` is not sm_61-legal (`P/CLAUDE.md:2487-2490`); `membar.gl` after a relaxed
atomic would be an acquire pattern only under two readings (basis step 3 and step 4), so the fallback
is a counted refusal instead. A zero `extra_buffer` cannot occur for an attached program (4.9, fail
closed); the branch returns -ENODEV there and a test asserts it is unreachable.

### 3.5 Expected cost of the writer (all [estimate] until check K1; parts and their sources)

| part | per lane-0 record (one writer per warp) | per every-thread record | source of the part |
|---|---|---|---|
| W1 strong load, compare | <= 1 ns | 0.034-0.037 ns | a strong header load on mul_mat_vec_q, `R/hash-round1-20261126/README.md:43-52` |
| W2 on an (SM) word (L = 1) | 1.78 (large) to 5.57 (full) ns per warp | 0.3-1.0 ns: proxies 0.275-0.465 (32 lanes on a per-warp word), 0.26-0.27 (`red`, one word per SM), 1.04 per lane on one chunk counter | `F/basis.md` 4.1; none is this operation on a real kernel |
| W2 with L = 32 | same as L = 1 | 0.057-0.195 ns (own word per lane, result used) | `R/step0-checks-20261115/README.md:68-69` |
| W3, 16 B | <= 1.50 ns per warp (32 B by lane 0) | <= 0.748 ns (32 B per thread) | `F/basis.md` 4.4 |
| W4 | 0.9 ns per warp (gpu fence part after lane 0's store) | 0.98 ns per warp = 0.03 ns per thread | `F/basis.md` 4.3 |
| **kept record** | **3-9 ns** | **0.7-1.8 ns (L = 1), 0.5-1.0 ns (L = 32)** | nearest whole mechanisms: C4 `nosys` 3.2-4.5 ns per warp record, `comp_rec` 2.61 (`F/basis.md` 4.5, 4.6) |
| **dropped attempt** (W0, W1, F1) | 0.3-1.5 ns | 0.044-0.052 ns [computed: 0.010-0.015 `red.global` into (SM, lane) shards, `R/probe-cost-20261117/README.md:203`, plus the load above] | today 8.8-16.4 ns (`R/rec-current-20261128/README.md` section 3) |

---

## 4 Reader and delivery path

### 4.1 Who runs it and when

The agent's delivery machinery (`F/delivery.md` (a)): one thread, one non-blocking stream, relaxed
capture mode, never a synchronize of the stream or the context, waiting by `cuStreamQuery`
(`MM:493-507`). The stream map adds a third registered kind with its own module (two kernels as PTX
text at sm_70) and its own `broken` flag (the 1533 pattern, `MM:433-437`).

Triggers (per map, read at registration):

| trigger | default | env |
|---|---|---|
| after an application synchronize that no pass covered yet (the five hooked calls, `P/attach/nv_attach_impl/nv_attach_impl.cpp:527-543`) | at most one pass per 1 ms | `BPFTIME_GPU_REC_SYNC_GAP_MS` |
| timer while the last pass moved records or counters | 2 ms | `BPFTIME_GPU_REC_PERIOD_MS` |
| timer otherwise | 200 ms | `BPFTIME_GPU_REC_IDLE_MS` |
| inside the application's synchronize call, on its thread | off; on with `BPFTIME_GPU_DELIVERY_AT_SYNC` (`MM:468-488`) | |
| at exit (`atexit`, best effort, `MM:895-963`) | one closing pass and one counting pass | |

The ring has its own period because 1531's 20 ms would put two or three RoPE-K bursts (launches
9.4 ms apart, `F/shardload.md` C.4) into one buffer. Launches and graph replays trigger nothing
(`F/delivery.md` a3); the timer covers them. No pass can be promised inside a launch (basis G1, G3).

### 4.2 The pass protocol on the CPU side (with `run_mutex` held, `MM:424`)

1. **One pass at a time.** If a pass is marked in flight: `cuStreamQuery`. Not ready: the timer
   path counts PASS_TIMEOUTS and returns; the in-call path and the exit path keep polling up to
   their deadline (1 s, `MM:977`, `MM:943`) and return if it is still not ready. No new pass is
   ever enqueued behind an unfinished one, staging is not read, SYNCS_COVERED does not move.
   Ready -> consume it (4.5), clear the mark, go on.
2. **Queue room first.** free = Q - (tail - head). Reserve 8 KiB for counts and padding, then per
   shard the late area (40 + 64 x (8 + V)). With what is left, grant shards a *seal*: each grant
   needs `40 + C x (8 + V)` bytes (a whole buffer in the POSITIONED form, its worst case). Grants
   go round-robin from a start index that moves each pass. No room for the fixed part -> a counter-only pass (`late_ok` = 0, no grants). Only the
   consumer frees room, so room seen now is still there when the pass is consumed.
3. Read the application's synchronize count (the ordering rule of `MM:612-619`), then enqueue the
   switch kernel and the gather kernel back to back on the delivery stream, parameters by value:
   pass number, grant bitmap (4 x 64 bits), `late_ok`, `final`. No CPU wait between the two.
4. Mark the pass in flight; `wait_stream` with the caller's deadline. Success -> consume. Deadline
   (`MM:493-507` returns NOT_READY) -> leave the mark; a later call finishes it (step 1). A launch
   error on the switch kernel: nothing happened on the device, retry later. A launch error on the
   gather kernel after the switch kernel was enqueued: the CPU side notes that this pass has no
   gather (it will read the headers and late areas, never `stag`), and the device issues the same
   job again in the next pass (4.3 step 1, row R). A failed query (not NOT_READY) sets READER_STATE =
   failed: writers keep counting on the device, nothing more is delivered, and the reader of the
   status words sees why.

### 4.3 The switch kernel (S threads; thread s owns shard s and `rs[s]`)

1. **The last job.** If `job_buf` is a buffer and `gatherdone` = `job_pass`, the gather kernel of
   that pass ran: `gath[job_buf]` = 1 and `pend[job_buf]` = the number of set bits in its `todo`
   words (C/64 plain loads); `pend` = 0 -> `st` = FREE. If `gatherdone` != `job_pass`, it did not
   run: the buffer is *sealed, ungathered* (`gath` = 0).
2. **Late recheck** (if `late_ok`): for each set `todo` bit of a RETIRED buffer with `gath` = 1, at
   most 64 per pass:
   `ld.acquire.gpu` the slot's commit word; if it holds the slot's tag: copy tag, lap and payload to
   the late area, clear the commit word with `st.relaxed.gpu`, clear the bit, `pend[b]`--.
   `pend[b]` = 0 -> `st[b]` = FREE.
3. **Decide and act** (A = active buffer, O = the other; peek = `ld.relaxed.gpu` of the cursor;
   the first matching row in the order X, R, then the rest):

| row | cursor | O | grant | action | new cursor (one `atom.acq_rel.gpu.exch`) | bookkeeping from the old word |
|---|---|---|---|---|---|---|
| S | open | FREE | yes, and POS(peek) > 0 (else nothing to do) | SWITCH | open, BUF = O, POS = 0 | `n[A]` = min(POS, C); overshoot POS - `n[A]` -> `full_burst` or, if `heldq`, `full_queue`; A -> RETIRED, `gath[A]` = 0, `ep[A]` = `epoch`; O -> ACTIVE; `epoch`++; `hold` = 0; `heldq` = 0 |
| H1 | open | FREE | no | HOLD; `heldq` = 1; CLAMP if POS(peek) > C | CLAMP: open, BUF = A, POS = C | overshoot POS - C -> `full_queue` |
| H2 | open | RETIRED, `pend` > 0 | yes | if POS(peek) < C and `hold` < HOLD_MAX (2): HOLD, `hold`++; else CLOSE | CLOSE: closed, BUF = A, POS = 0 | as SWITCH for A; `closed` = 1 (no buffer becomes active) |
| H3 | open | RETIRED, `pend` > 0 | no | HOLD; `heldq` = 1; CLAMP as H1 | | |
| R | any | any buffer sealed, ungathered | any | no seal this pass; that buffer is this pass's job again | | |
| O1 | closed | some buffer FREE | any | REOPEN on it | open, BUF = that buffer, POS = 0 | POS -> `closed_cur`; buffer -> ACTIVE; `epoch`++; `closed` = 0 |
| O2 | closed | none FREE | any | STAY; if POS(peek) > 0 harvest | closed, BUF unchanged, POS = 0 | POS -> `closed_cur` |
| X | open | any | `final` (exit) | CLOSE as H2, with or without a grant; with one, A is the job; without one `n[A]` -> `exit_lost`. A buffer that is sealed and ungathered at this point is not gathered either: its `n` -> `exit_lost` | closed | never reopened |

   CLAMP is safe because the reader is the only thread that lowers POS and it writes C only after a
   peek above C: every add before the exchange is in the returned word, every add after lands on
   C or above, and the reserved slots stay exactly [0, C).
4. **Publish.** Write the job words: `job_pass` = this pass; `job_buf`, `job_ep`, `job_n` = the
   buffer sealed in this pass (rows S, H2 with CLOSE, X with a grant), or the buffer of row R, or
   NONE. Sum the shard's share of the `ctr` lines with `ld.relaxed.gpu` (thread s takes the lanes
   with lane mod L = its group, on its SM). Write the staging header: pass number; the job (lap and
   `n`, or none); the row taken; late count; cumulative counts; state; peek of the cursor.

A pass has at most one gather job per shard, and nothing is sealed while an earlier job is still
ungathered (row R): that is why staging holds one buffer per shard.

### 4.4 The gather kernel (S x C/64 threads in blocks of 256; thread (s, r) owns slots [64r, 64r + 64) of shard s)

It reads the job words of `rs[s]` (written by the switch kernel earlier in the same stream; no
gather thread writes them). `job_buf` = NONE: return. Otherwise, for each slot p of its range below
`job_n` in buffer b = `job_buf`:

```
v = ld.acquire.gpu.global.u64 [slot]                         // the commit word
if v == 1<<63 | size<<48 | p   (any size <= V):
      for each payload word: ld.global.u64 from the slot, st.global.u64 into spay[s][p]   // plain
      stag[s][p] = v                                         // plain store, pinned staging
      st.relaxed.gpu.global.u64 [slot], 0                    // clear: a strong store
elif v == 0:   stag[s][p] = 0;  set todo bit                 // reserved, not committed: skip, never wait
else:          stag[s][p] = 0;  set todo bit;  count a tag mismatch (in the thread's staging word)
```

then it stores its `todo[b][r]` word (0 for a range above `job_n`). Thread (s, 0) also stores
`gatherdone` = `job_pass`, a word no gather thread reads. The decision what to gather therefore
never depends on a word the gather kernel writes. The CPU side reads `stag` only when this pass's
gather kernel was enqueued, and only below the `n` of the job named in this pass's header, so stale
staging is never taken for data and a gathered buffer is never left unread.

### 4.5 What the agent thread does with a finished pass

After a successful query of its stream, for every shard: check the pass number in the header
(expected last + 1; anything else is counted and the shard is skipped); append late entries as one
POSITIONED batch with the LATE flag; if the header names a job and this pass's gather kernel was
enqueued, scan `stag[0..n)`: if every slot is committed, one RECORDS
batch `{shard, epoch, first_pos = 0, count = n}` copied from `spay` with one `memcpy`; otherwise one
POSITIONED batch of the committed slots. The batch carries `dropped_after` = the lap's cursor
overshoot. Append one COUNTS entry if any cumulative word changed; release-store `tail`; write the
status words; DELIVERIES++ with a release increment (`MM:689-709`). Room for all of it was reserved
in 4.2 step 2, so nothing is dropped here.

SYNCS_COVERED becomes the count read in 4.2 step 3 only if the pass was **complete**: every shard
either showed an empty open cursor (POS(peek) = 0) or was sealed and gathered in this pass with no
slot missing, and no shard is closed, was held or refused a grant, or keeps a retired buffer with
pending slots. Otherwise SYNCS_COVERED stays where it was and INCOMPLETE_PASSES is incremented, so a
tool that waits for SYNCS_COVERED never takes a partial stream for a complete one.

### 4.6 Reserved, uncommitted slots

- The reader **skips** them (a `todo` bit) and delivers everything else of the buffer at once:
  commits are unordered, as in LTTng (`F/external.md` section 4), so a stalled lane holds back only
  its own record.
- The buffer stays RETIRED until the bit clears. The late recheck looks again on every pass; the
  record arrives in a LATE batch with its lap and position.
- Meanwhile the shard runs on its other buffer: row H2's CLOSE, the gather, then row O1's REOPEN on
  the same buffer in the next pass. In that mode the shard is closed for one pass period out of
  every two to four (HOLD_MAX = 2) [computed from rows H2 and O1]; every attempt that meets the
  closed cursor is counted (`fast_closed`, `closed_cur`). Two stuck slots, one in each buffer,
  close the shard until one commits (SHARDS_CLOSED, STUCK_SLOTS).
- **No slot is ever declared dead while the process lives.** The only documented proof that a
  writer is done is its commit word or the end of its kernel, and the agent cannot tie a slot to a
  kernel: a hooked stream synchronize covers one stream, graph launches are not noted
  (`F/delivery.md` a3), and only a context synchronize covers all streams (basis P51). A slot still
  uncommitted after a hooked `cuCtxSynchronize` with no launch noted since is reported in
  STUCK_SLOTS (it means an aborted kernel or a bug) and still not reused. Abandoning a slot safely
  needs a commit by compare-and-swap and a per-slot quarantine; that is later work (11).

### 4.7 How storage is reused

A buffer goes RETIRED -> FREE only when `pend` = 0, i.e. the reader acquired the commit word of every
slot below `n`, copied it and cleared the word. Only a FREE buffer is installed by SWITCH or REOPEN.
So when a lap starts, every commit word of its buffer is 0 and every earlier access to its slots is
causally before the exchange that starts the lap (5.3). Nothing is reset under live writers, and no
plain store ever touches a cursor.

### 4.8 The budget (A7)

Two first-class parameters with defaults: the **queue size Q** (how much the consumer may fall
behind) and the **pass period** (with C, how fast records can leave the device: at most S x C per
pass, 32,768 records per 2 ms = 16.4M records/s in the A1 geometry [computed]). A third, optional:
`BPFTIME_GPU_REC_GRANTS_PER_PASS` caps the shards sealed per pass. What does not fit stays on the
device and turns into `full` drops there; the application pays the dropped-attempt price, never a
wait. One pass costs the agent two launches and one stream wait: 113-196 us with the GPU free,
565-682 us behind application kernels for today's one-kernel deliveries
(`R/map-model-proto-20261116/meas/out/p2-20261116-232528/run-pp-lat/client.log:345`,
`.../p6-20261117-011958/run-tg-lat+sync/client.log:108-110`); the cost to the application of a
record-moving pass is unmeasured (K6).

### 4.9 Ownership, a process without a ring, exit

- **One owner per map** (the 1533 claim by open-file-description lock, `F/delivery.md` a7). The
  owner allocates the ring in a pre-pass before any CUDA link exists
  (`P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737`), so routed immediates and `map_info` always
  agree.
- **Another live process** allocates a counters-only block; its routed calls become
  `__bpftime_rec_count(base, 4)` (`not_owner`, -EBUSY). Its own delivery thread sums the column with
  a one-kernel pass every idle period and at exit and adds the difference to status word 13 with a
  CPU `fetch_add`, which several processes can do to one word.
- **No block at all** (allocation failed): fail closed. The agent does not attach, in that process,
  any GPU program whose instructions reference the map, increments REFUSED_PROCESSES and logs. There
  are then no attempts, so nothing is uncounted.
- **Exit**: section 6.3.

---

## 5 Memory-model argument

### 5.1 Conditions every control word meets (`F/basis.md` section 2)

Cursor, commit words and counters live in one `cuMemAlloc` block reached through one device
address; every access to them is a strong 64-bit operation with `.gpu` scope written out; no CPU
thread touches the block while kernels run; all forms need sm_70 (basis P1, P80) and the device text
is compiled for sm_87. One memory synchronization domain is documented below compute capability 9.0
(basis G9); the count is checked at registration and a count other than 1 fails closed (K8).

### 5.2 Step by step

| step | guarantee used | status |
|---|---|---|
| W1 hint load | basis P63: "Conflicting morally strong operations are performed with single-copy atomicity." The load returns a whole word some operation wrote (P2). Nothing rests on its freshness. | documented |
| W2 reserve | basis P75: "Atomically loads the original value at location a into destination register d, performs a reduction operation ... and stores the result"; P78 / P27: two atomics are atomic to each other when each scope includes the other; P14: `.gpu` "also includes other kernel grids invoked by the host program on the same compute device". So adds from any kernel on any stream, and the reader's exchange, are totally ordered on the word; each add returns a distinct (BUF, POS) within its lap. | documented; distinctness of the returned values is [inferred] from P64-P66 as in `F/basis.md` step 1 |
| W2 as acquire | basis P35/P36: "An acquire operation on M ... atom.acquire [M]". It pairs with the reader's last exchange (5.3). | documented |
| W3 payload | basis P81: a weak store's effects "become visible to other threads only when synchronization is established by other means": W4 and R1 are the means. One writer per slot per lap from W2. 8-byte words on both sides, so no mixed-size access (P26). | documented |
| W4 commit | basis P29/P30: `st.release` is "a release operation on M"; P33: it covers "operations occurring in program order before" it, i.e. this lane's W3. No warp scope is assumed (P16). | documented, no reading |
| R1 gather: acquire | basis P35/P36 `ld.acquire`; P46: "A release pattern X synchronizes with an acquire pattern Y, if a write operation in X precedes a read operation in Y in observation order, and the first operation in X and the last operation in Y are morally strong." The reader takes the payload only when the load returned the tag, i.e. read from W4. Then W3 -> W4 -> R1 -> payload loads is a causality path and the loads cannot return an older write (P70). | documented (the 1533 snapshot's form, `MM:207-209, 275`) |
| R2 clear | `st.relaxed.gpu`: strong, so it is morally strong with every commit and acquire on the word (P21); ordered after R1 by program order. | documented |
| R3 seal | basis P79 (`exch`), P78: atomic against the adds; "FINAL STATE: x == 2" litmus (`F/basis.md` step 1): no add is lost or counted twice, so the returned POS is the lap's attempt count. With `.acq_rel` it is a release operation (P9). | count: [inferred] as `F/basis.md` step 5; release: documented |
| R4 counters | `red` and generic `atom` adds against `ld.relaxed.gpu` loads: the 1531 snapshot's argument (`MM:143-147`). Values are cumulative; a load returns the sum of some prefix of the adds. | documented |
| R5 reader state, switch -> gather -> next pass | plain accesses ordered by basis P48 ("End of all threads in a kernel synchronize with end of the kernel", "Start of a CUDA kernel synchronizes with start of all threads in the kernel") and P47 ("Completion of a task enqueued in a CUDA stream synchronizes with the start of the following task in the same stream"); streams are in-order (G2). Inside the switch kernel only thread s touches `rs[s]`. Inside the gather kernel the job words are only read, and each `todo` word, each staging word and `gatherdone` has one writer and no reader. | documented |
| R6 staging -> agent | P48, then P52: "Returning cudaSuccess from an API to query a CUDA handle ... behaves the same as return from the matching synchronization API", P50, and proxy-preserved order P53. The agent is in relaxed capture mode and never synchronizes the context (D3, G15). | documented for the synchronizing thread; that the driver's `cuStreamQuery` carries the edge the text states for the runtime call is a [reading] (`F/basis.md` step 6); whether staging's device pointer equals its host pointer is unrecorded (K8) |
| R7 agent -> queue -> tool | release store of `tail`, acquire load in the other process: CPU shared memory, no NVIDIA text (`F/basis.md` step 7; C5 claim 8). The tool never touches memory the GPU writes. | CPU memory model |

### 5.3 The reuse chain (why a new lap may store into slots an old lap used)

For a slot of buffer b used in lap i (writer X) and again in a later lap j (writer Y):

```
X: payload stores  ->(program order, P54)->  X: st.release commit
   ->(synchronizes, P46: the reader read the tag X wrote)->  reader: ld.acquire in gather or late recheck
   ->(program order)->  reader: payload loads, st.relaxed clear, todo/pend bookkeeping
   ->(P48 end of kernel, P47 stream order, P48 start of threads; any number of passes)->
   reader (switch thread): atom.acq_rel.exch that installs b for lap j          [a release operation]
   ->(synchronizes, P46)->  Y: atom.acquire.add on the cursor                   [an acquire operation]
   ->(program order)->  Y: payload stores, Y: st.release commit
```

- The middle link holds because the switch thread installs b only when `pend[b]` = 0, and `pend`
  reaches 0 only through acquires that returned the tag of every slot below `n[b]` (4.7). Slots at or
  above `n[b]` were reserved by nobody in lap i: every add of lap i is before the sealing exchange in
  the word's total order, and that exchange returned POS (P64-P66).
- The last synchronizes link: Y's add reads either the value the exchange wrote or the result of
  other writers' adds after it; observation order runs "through an optional sequence of atomic
  read-modify-write operations" (basis P43, P45), so the exchange precedes Y's read in observation
  order, both ends are morally strong, and P46 applies. This is the argument of round two's hash
  precheck (`R/hash-round2-20261127/README.md:9-28`) with the roles of reader and writer exchanged.
- Consequences: X's and Y's stores to the slot are related in causality order, hence in coherence
  order (P61), so they are not a data race; the old reader's loads precede Y's stores, so they
  cannot have read them (P69); the reader of lap j, having acquired Y's commit, cannot read X's
  payload (P70). The commit word is 0 when lap j starts (the clear is before the exchange in
  causality order and the word has no other writer), so a tag read in lap j was written in lap j: no
  lap number is needed in the tag.
- First use: the zeroing `cuMemsetD8Async` and its synchronize return precede every launch that can
  reach the block (P50, P49), as for 1531 (`MM:1419-1437`).

### 5.4 Interleavings considered

"Stall" = the thread stands still for 2.5 ms or any other time (`R/step0-checks-20261115/README.md:39`;
no bound is documented, G12).

| # | interleaving | outcome |
|---|---|---|
| 1 | writer stalls between W1 and W2; the reader seals, even several times, even back to the same buffer | W2's result is the only authority: the writer gets a slot of whatever lap is current, or -ENOSPC / -EAGAIN counted by the cursor. The stale hint is never used again |
| 2 | writer's W1 shows full or closed just after a switch opened a fresh buffer | a counted `fast_full` / `fast_closed` drop that a fresher view would have avoided; counted, not silent |
| 3 | writer stalls between W2 and W3, inside W3, or between W3 and W4; the reader seals and gathers | the slot is below `n`; its commit word is 0; the gather sets its `todo` bit and reads no payload. The buffer stays RETIRED; other slots are delivered. When the writer resumes it stores and commits; the next pass delivers it LATE. The slot is not reused in between (4.7) |
| 4 | as 3, and the writer never resumes | the buffer stays RETIRED for good; the shard runs on the other buffer (4.6); STUCK_SLOTS shows it |
| 5 | the reader's exchange lands between two writers' adds | the earlier add is in the sealed count and its slot in the retired buffer; the later add gets position 0 of the new buffer. RMW atomicity (P27) |
| 6 | two kernels on two streams write through one shard at once | all adds are on one word in `.gpu` scope (P14): distinct slots; each lane commits its own slot. No busy word, no collision drops, nothing torn (A5) |
| 7 | gather reads a commit word while the writer is in W4 | the acquire returns 0 or the tag whole (P63). 0 -> `todo`, picked up later. Tag -> synchronized |
| 8 | gather runs while later application kernels write | they write the other buffer (or get drops); the retired buffer receives only W3/W4 of slots reserved before the seal |
| 9 | the reader thread itself stalls between any two of its steps | only reader threads change reader state and only one switch thread handles a shard; writers see either the old or the new cursor word |
| 10 | CPU side gives up waiting for a pass (deadline) | the pass stays marked in flight; no new pass is enqueued; staging is read once, when a later query succeeds. If it never completes, writers end in counted `full` drops and PASS_TIMEOUTS grows |
| 11 | switch kernel enqueued, gather kernel not (launch error) | the CPU side reads no `stag` for that pass; the next pass's switch thread finds `gatherdone` != `job_pass`, seals nothing (row R) and issues the same job; that pass's gather kernel gathers it and that pass's header names it |
| 12 | two passes at once (timer thread and an in-call delivery) | `run_mutex`, the in-flight mark, and one in-order stream (G2): reader kernels of two passes cannot interleave on the device |
| 13 | reader kernel does not run concurrently with application kernels, or waits behind a long one (G1, G3) | no seal during that time; buffers fill; counted `full` drops. Nothing depends on the reader's timing for correctness |
| 14 | a committed slot is not yet visible to the acquire (no bound on visibility, `F/basis.md` flag 8) | read as 0 -> `todo` -> delivered LATE. Completeness for kernels a synchronize covered comes from the API edge: P48 -> P50 -> the hook's count -> P49, so the switch thread's peek and exchange are causally after their adds and the gather's acquire is causally after W4 and must return the tag (P70) |
| 15 | `%smid` changes between W0 and later steps (P89) | the shard was chosen once; every later address comes from W2's result |
| 16 | application thread launches while a pass runs; graph replays | no interaction with the pass; replays are not triggers, the timer covers them |
| 17 | consumer stops, or was never started | queue fills; grants stop (H1, H3); cursors stay full; attempts take the fast drop path; counts still delivered |
| 18 | owner is killed between gather and the queue copy | records in staging and on the device are lost with the process (6.3) |
| 19 | fork | the child does not own the delivery state (`MM:459-463`); its programs are those of a non-owner |
| 20 | a second process time-slices the GPU | both writers and reader kernels of this context may stand still; covered by 3, 9, 13 |

### 5.5 Wrap of every counter

| counter | width | wraps after | consequence |
|---|---|---|---|
| cursor POS | 60 bits | 2^60 adds on one shard without any reader exchange: 14.6 years at 2,490M/s on one shard [computed] | would carry into BUF: outside the design's envelope |
| cursor BUF | 3 bits | never incremented; written only by the reader | - |
| `rs.epoch`, pass number, status words, `ctr` words | 64 bits | 2^64 events | - |
| queue `head`, `tail` | 64-bit byte counts | 2^64 bytes | - |
| tag's pos field | 48 bits | C <= 2^32 | - |
| tag's size field | 15 bits | V <= 4,096 | - |

### 5.6 What is not from a document

- Readings: the driver's query carrying the runtime call's edge (R6). Nothing else in the GPU-side
  protocol uses a reading: no `membar` as a release, no fence as an acquire (basis P85).
- Inferences: distinct reservation values and exact counts from RMW atomicity (W2, R3); the chain of
  5.3 as a composition of quoted clauses.
- Measured-only behaviour, used for performance only: ids spreading load; reader kernels running
  beside application kernels; ptxas possibly folding a warp's 32 adds into one (basis flag 14);
  stalls being rare.
- Not covered by any text: two processes (each process has its own block; the only meeting point is
  CPU shared memory); a killed process.

---

## 6 Accounting

### 6.1 The identity

Every attempt executes exactly one counting operation, each atomic:

| the attempt ends in | counted by | status word |
|---|---|---|
| W2 with POS < C, open | the cursor (part of `n` at the seal) | RESERVED |
| W2 with POS >= C, open | the cursor (overshoot at the seal or a CLAMP) | DROP_FULL_BURST or DROP_FULL_QUEUE |
| W2 while closed | the cursor (harvested at REOPEN or STAY) | DROP_CLOSED |
| F1 | `ctr.fast_full` | DROP_FULL_BURST (or _QUEUE while `heldq`) |
| F2 | `ctr.fast_closed` | DROP_CLOSED |
| size check | `ctr.size` | DROP_SIZE |
| trampoline fallback | `ctr.unrouted` | DROP_UNROUTED |
| a non-owner's call | that process's `ctr.not_owner` | DROP_NOT_OWNER |

```
attempts = RESERVED + DROP_FULL_BURST + DROP_FULL_QUEUE + DROP_CLOSED
         + DROP_SIZE + DROP_UNROUTED + DROP_NOT_OWNER  (+ what open laps hold: OPEN_POS)
RESERVED = GATHERED + PENDING + DROP_EXIT
GATHERED = CONSUMED + records in the queue
```

- RESERVED, the cursor drops and PENDING are kept by the switch threads in `rs`, the `ctr` sums are
  read by them, GATHERED by the agent thread; all reach the status words and a COUNTS entry in the
  queue once per pass. Each RECORDS batch also says how many attempts its lap dropped after it
  (`dropped_after`), so cursor drops have an exact place in the shard's stream; fast-path drops are
  placed at pass granularity.
- The identity is exact at any quiescent point (no application kernel running and one pass after
  it: e.g. inside a synchronize call with in-call delivery, where OPEN_POS is the true content of
  the open laps), and after an exit delivery (OPEN_POS = 0, PENDING = 0). Between such points the
  words are each a true count of a slightly different instant.
- "Delivered" means GATHERED: in the queue. A record the tool has not read yet is in the queue, not
  lost; the queue outlives the application.

### 6.2 How the reader of the stream sees it

Three ways, all carrying the same words: status keys on the map fd; the companion array (plain
`bpf()` lookups, the route `W/proto/tools/pt_loader.c:52-67` already uses for 1533); COUNTS and
`dropped_after` in band through the poll callback (7).

### 6.3 Exit and kill

- **Exit handler ran** (best effort: CUDA after `main` is undefined, `MM:889-894`): a closing pass
  (row X: every shard closed, gathered if the queue has room) and a counting pass (fold, harvest the
  closed cursors). What was on the device and could not be placed (no room, sealed and ungathered,
  or still uncommitted) is DROP_EXIT. EXIT_DELIVERY = 1 is written only when both passes completed;
  then the identity closes exactly. If either did not complete, the words stay those of the last
  completed pass and the tool sees the next case.
- **No exit delivery** (kill, `_exit`, crash): the status words are those of the last pass. The tool
  sees EXIT_DELIVERY = 0 and a dead OWNER_PID (or the released claim), and the poll reports
  `owner gone, accounting as of pass <PASSES> at <LAST_PASS_NS>`. Unknown and stated as such: the
  attempts after that pass. Bounded: the records lost are at most S x K x C on the device plus
  S x (C + 64) in staging (98,816 in the A1 geometry [computed]). No in-process design can count
  after a kill; in-call delivery shrinks the window to "since the last synchronize".
- The queue's content stays readable after the owner is gone.

---

## 7 CPU view

- **Consumer API** (position; the choice is the user's). Stage one keeps the bespoke route and adds
  one symbol:
  - the existing `bpftime_syscall_server__poll_gpu_ringbuf_map(int mapfd, void *ctx, void (*fn)(const
    void *, uint64_t, void *))` (`P/runtime/syscall-server/syscall_server_main.cpp:744-758`) also
    accepts a 1534 map: one call of `fn` per record with the record's own size; loaders that take the
    fd from the skeleton need no change;
  - new: `bpftime_syscall_server__poll_gpu_record_stream(int mapfd, void *ctx, on_batch, on_counts)`:
    `on_batch(ctx, shard, epoch, first_pos, flags, recs, count, rec_size, dropped_after)`,
    `on_counts(ctx, const uint64_t words[11])`.
  A poll is two atomic loads when the queue is empty: its cost does not depend on the grid (today
  90 us at 16,384 threads and 10.75 ms at 720,896, `R/rec-current-20261128/README.md` section 5).
  A standard libbpf consumer needs a feeder into a type-4 or type-27 map (`F/consumers.md` 1.6) and
  is limited to 2.5M-6.1M records/s per feeder thread [computed there]: later work, with the perf
  form the only one whose loss channel (`lost_cb`) is standard.
- **Loss channel**: section 6.2. Reasons are separate words; every one is cumulative, so a missed
  COUNTS entry loses nothing.
- **Ordering promise**: within one RECORDS batch, records are in reservation order of their shard
  (slot order = the order of the cursor's adds). Batches of one shard arrive in lap order. A LATE
  record carries its (epoch, pos), so (shard, epoch, pos) is a total order of each shard's
  reservations that a consumer can rebuild. Nothing is promised across shards, and nothing per GPU
  thread: a thread's shard may change at any time (basis P88, P89). Time order across shards needs a
  timestamp the tool puts in the record, which is a label, not a guarantee (basis P90).
- **Several processes**: one owning application process and one consuming process per map in stage
  one. Further application processes: counted `not_owner` (4.9). A second consumer gets EBUSY from a
  claim word with a liveness check. A consumer that dies inside a callback leaves `head` unmoved; its
  successor sees that batch again (at-least-once for one batch after a consumer crash, exactly once
  otherwise).
- **Absent or slow consumer**: the queue holds Q bytes and then stops taking; passes become
  counter-only for the shards without a grant; the device cursors stay full; attempts cost the fast
  drop path. The application's cost therefore falls, not rises, when the consumer falls behind. The
  agent's idle pass (two small kernels every 200 ms) is the same for any grid.

---

## 8 Acceptance cases

Costs are [estimate] built from 3.5 unless marked; each must be replaced by K1/K6 results.

- **A1, pp lane 0.** Geometry of 2.8 (N = 16,384). A launch puts about 2,048 records on each of 8
  shards (even spread [estimate]; some launch gave one SM at least 2,057, `F/shardload.md` C.1c);
  C = 4,096 holds one launch if the busiest SM stays below 2.0 times the even spread (p32 showed
  1.50; RoPE-K's own maximum per launch is unmeasured). Only one of the two buffers takes records
  between two seals, which is why the memory is `F/shardload.md`'s doubled column. Zero drops needs also a seal between
  consecutive launches (9.4 ms apart): passes are due every 2 ms and after synchronize calls, but no
  document promises that one completes in a given gap, and how many synchronize calls fall into each
  gap is unmeasured (`F/delivery.md` gap 2). So: zero drops expected, checked by K5, and if a pass is
  missed the excess is counted `full_burst`, never silent. H = 4 (device 3.03 MiB) tolerates one
  missed pass. Memory: 1.53 MiB device, 4.29 MiB in all (today 204.0 MiB). Writer: 3-9 ns per record
  x 360,448 records per run [computed: 2,162,688 / 6] = 1.1-3.2 ms on a run of about 209-211 ms at
  the probe's zero point [computed: today's 2,113-2,115 tokens/s less 87.7-92.0 ns per record], i.e.
  about 2,393-2,438 tokens/s against 2,113-2,115 today.
- **A2, tg lane 0.** Loss is certain. Kept: the first C records of each shard after each seal (keep
  the oldest), at most S x C = 32,768 per pass: 16.4M/s at the 2 ms period, more with
  synchronize-triggered passes until the consumer's about 19M/s under load binds [computed from
  `R/rec-current-20261128/README.md` section 7]. Against about 35M attempts/s at the probe's own speed
  [computed: 46.3 tokens/s x 765,952] that is roughly half. Where counted: cursor overshoot and `ctr.fast_full`, reported per lap
  (`dropped_after`) and per pass. A dropped attempt: 0.3-1.5 ns (today 8.8-16.4). Per token
  (765,952 attempts, `F/shardload.md` C.4): 1.3-4.0 ms on 21.4-21.8 ms, i.e. about 39-44 tokens/s
  against 9.7 today (probe alone 45.9-46.7). A larger N raises the kept share up to the consumer's
  limit and no further.
- **A3, tg every thread.** Kept: at most the same 16.4M/s of 1,668M/s. Nearly every attempt takes
  the fast drop path: 0.044-0.052 ns x 24,510,464 attempts per token = 1.1-1.3 ms on 21.3-21.4 ms
  [computed], plus the kept records and the adds that overshoot right after each seal (at most the
  lanes in flight per shard): about 42-44 tokens/s against 0.80-0.84 today (probe alone 46.7-47.0).
  Every attempt is in exactly one of the cursor or two `ctr` columns.
- **A4, p32 every thread.** Writer 0.7-1.8 ns per record with L = 1 (0.5-1.0 with L = 32):
  705,536 x that = 0.5-1.3 ms on 23.6-23.7 ms, about 1,282-1,326 tokens/s against 513-519 today
  (1,350.6-1,353.6 without the call). Delivery of all records needs C above the busiest SM's records
  between two seals: 3,072 per launch measured, 5,632 per 1 ms and about 11,000 per 2 ms at
  llama.cpp's own pace [estimate from `F/shardload.md` C.1d]: with N = 16,384 about half is delivered
  and the rest counted; with N = 65,536 (C = 16,384, device 6.05 MiB [computed]) all of it, if the
  consumer keeps up with 29.8M records/s [computed: 705,536 per 23.7 ms].
- **A5, two streams through one shard.** Interleaving 6: every attempt gets its own slot or a counted
  drop; nothing torn, no busy-word class (today 19.1% / 48.0% counted, or 27.9% lost and 1.2% torn
  without the busy word). Cost: the two kernels' adds serialize on the shard's word.
- **A6, no silent class.** Thread indices: no such class (no per-thread ring). Record size: checked
  at patch time, counted `size`. Map size: C and Q are derived and reported in GEOMETRY. Full ring:
  `full_burst`. Slow or absent consumer: `full_queue`. Unroutable call: `unrouted`. Another process:
  `not_owner`, or not attached with REFUSED_PROCESSES. Stuck writer: PENDING, STUCK_SLOTS, `closed`.
  Exit: DROP_EXIT. Kill: visible, bounded, not counted (6.3): the one class that is not a count.
- **A7, the consumer is the limit.** Q and the pass period are parameters with defaults (4.8). The
  delivered share is min(consumer, S x C per pass); the application's cost goes down as the share
  goes down. Idle consumer: two loads per poll.
- **A8, memory.** 2.8: S <= 256 shards from the hardware, C from the declared budget; no term with
  the grid.
- **A9, end of run.** With in-call delivery the synchronize call first finishes a pass in flight
  (up to its 1 s deadline), then runs its own. If that pass was complete (4.5), SYNCS_COVERED
  reaches the synchronize count and every record of the kernels the call waited for is in the queue
  when it returns (documented chain, interleaving 14; one pass moves a whole buffer per shard and a
  shard holds at most one unsealed buffer). It is not complete when the queue lacked room for a
  shard's buffer, when a shard was closed or held behind a stuck slot, or when the earlier pass did
  not finish in time; SYNCS_COVERED then stays behind, which is how the tool knows. Default mode:
  the same condition, reached within about one sync gap plus one pass if the process lives that
  long. Afterwards: the exit handler, best effort, with DROP_EXIT and EXIT_DELIVERY; then 6.3.

---

## 9 Positions on the eleven open axes

1. **Payload**: device memory; a gather kernel copies it to pinned staging, the agent thread copies
   it to a queue in the shared segment. No registered memory on the write path, no copy against a
   running writer.
2. **Shard key**: (SM) x L lane groups, default L = 1. A1's lane-0 records then use all shards (8 of
   8) and all memory; with (SM, lane) they would use 8 of 256 and need 32 times the memory. With
   L = 1 an every-thread probe puts a warp's 32 adds on one word (the unmeasured cost, K1; rule
   there moves the default). Counters are always (SM, lane).
3. **Reservation and commit**: one `atom.acquire.gpu.add` on the shard's cursor; per-lane
   `st.release.gpu` on a per-slot word; the reader skips a reserved, uncommitted slot, records it in
   a bitmap and looks again each pass; it never waits and never declares it dead.
4. **Ring or switched buffers**: two switched buffers per shard; a drop is a position at or past C
   (it burns a position, which is the count) or a fast-path counter; no head/tail ring.
5. **Delivery**: the agent's thread, triggered by synchronize hooks (1 ms gap) and a timer (2 ms
   busy, 200 ms idle), optionally in the synchronize call; budget = queue size and pass period;
   latency about one period plus one pass; effect on the application unmeasured (K6).
6. **Policy when full**: keep the oldest, drop new, in stage one. Overwriting the oldest buffer
   needs writers to advance the buffer themselves (11) and would be the tool's choice by a flag.
7. **Loss channel**: reason-split cumulative words through status keys, a companion array and
   in-band COUNTS / `dropped_after`.
8. **Ordering**: per shard, by (epoch, pos); nothing across shards or per thread.
9. **Consumer API**: the existing dlsym'd poll plus one batch symbol in stage one; a perf-buffer
   presentation through a feeder later. Requirement 5's `bpf()` view is met for the counts (plain
   lookups), not yet for the records.
10. **Record size**: fixed slots of `value_size`; a record may be shorter (its size travels in the
    commit tag); multiples of 8 only.
11. **Type**: a new declared type (1534); 1527 untouched.

---

## 10 Fit with bpftime

| file (line references at 004216068, from `F/delivery.md` (c)) | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-156` | `BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 32` (1534) |
| `P/attach/nv_attach_impl/trampoline/gpu_rec_layout.h` (new) | the only definition of the block, the cursor word, the tag, staging and the batch, for host, device function and routing pass (as `gpu_devhash_layout.h`) |
| `P/runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.{hpp,cpp}` (new) | the shared-segment object: queue, status words, consumer drain, claim |
| `P/runtime/src/handler/map_handler.cpp` | one case per switch: `:100-107, 327-342, 673-688, 861-876, 1071-1086, 1161-1186` (key 4, V multiple of 8, N <= 2^24), `1647-1678, 1824-1835, 1918-1934, 1983-2014` |
| `MM` | third registered kind and module (two kernels, own `broken` flag); the pass of 4.2; counters-only pass |
| `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737` | pre-pass allocation (ring or counters-only block), claim, companion binding by name (`:536-633`), the fail-closed check of 4.9 |
| `P/attach/nv_attach_impl/recstream/recstream.cu`, `Makefile`, `recstream_ptx.h` (new) | `__bpftime_rec_out`, `__bpftime_rec_count` at sm_70, shipped as text (as `devhash/Makefile:15, 31-38`) |
| `RT`, `nv_thread_local_routing.hpp:147-153` | accept helper id 25 (`RT:1324-1328`); read the constant map from param1 (not the zero register of param0/param2), the constant size from param4, the stack address from param3 (`stack_slot`, `RT:375-400`); emit the call; insert the text before the first function (`RT:1834-1853`) |
| `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055` | descriptor list for 1534; run the pass when only a 1534 map exists |
| `TR:71-95, 529-585`, regenerate `trampoline_ptx.h` | type constant; the counted-refusal branch (3.4) |
| `P/runtime/syscall-server/syscall_server_main.cpp:744-758`, `syscall-server.version:2` | old symbol accepts 1534; new batch symbol |

- **Routing pass, not trampoline**: the write path needs `.acquire`, `.release` and `.relaxed`
  forms, which only device text compiled for the device's architecture may use.
- **`map_info`** (40 B per fd, `F/delivery.md` c5): `extra_buffer` = block address (ring or
  counters-only), `max_thread_count` = packed geometry, `value_size` = V, `max_entries` = N. Only the
  fallback reads it; routed code has immediates.
- **Registers**: a call with three 64-bit arguments, no inline body, to leave the callers alone
  (mul_mat_q is at 255 registers with 60 spills, `R/map-model-proto-20261116/ptx/ptxas_check-final.txt:2-9`).
  Whether ptxas inlines the function and what that does to 32 / 255 / 56 / 32 registers is K4.
- **Tests**: the child-process harness (`P/runtime/unit-test/cuda/test_gpu_devhash_device.cpp:2946-3027`)
  plus a consuming child; routing tests on PTX text with ptxas; fault variants of the device text
  (plain commit store, reuse without the FREE test) that must fail.

---

## 11 Stage one against later

**Stage one**: type 1534; K = 2 with reader-driven switching; L from the declaration; routed call
to the device function; counted-refusal fallback; switch and gather kernels on the delivery thread;
the queue; old poll symbol and the batch symbol; status keys, companion, in-band counts; one owner,
one consumer, counted `not_owner`; keep-oldest; exit passes.

**Later, each with its trigger**:
- a third reader kernel that reopens a closed shard in the same pass (if K7 shows the closed mode
  is entered at all in normal runs), and a one-buffer mode (K = 1) for half the memory;
- abandoning a stuck slot (commit by compare-and-swap, slot quarantine);
- writers advancing the buffer themselves over K > 2 small buffers: more of the memory usable
  between two passes (K-1 of K instead of 1 of 2) and overwrite-oldest as a policy;
- private lane buffers in front of the SM buffer, or a warp-level reservation with a constructed
  mask, if K1 shows the (SM) cursor too dear for every-thread probes;
- an inline fast path instead of the call, if K1 prices the call above its 0.2-0.9 ns
  (`R/rec-current-20261128/README.md` section 2);
- gathering straight into the CUDA-registered segment (no second copy), after its own guarantee
  check;
- several owning processes (a queue per producer); a perf-buffer presentation with `lost_cb`.

---

## 12 Risks, and what would falsify the design

1. **The acquiring add is dear on a real kernel** (its SASS adds a cache invalidate to the atomic,
   `F/basis.md` 4.3; never timed there). Falsifier: K1 form (d). Way out inside the model: a
   per-slot acquire of the cleared commit word before W3, with the reader's clear as a release.
2. **32 lanes on one (SM) word.** Falsifier: K1 (a) against (b). Way out: L = 32 by default, then
   the later items of 11 for lane-0 memory.
3. **Reader kernels starve or hurt the application.** If passes complete far less often than the
   period, A1's zero drops and A2's kept share fall; if they cost the application more than the
   writer saves, the budget defaults are wrong. Falsifier: K6.
4. **Pending slots are common**, so shards spend time closed. Falsifier: K7.
5. **RoPE-K's per-SM burst exceeds 2 x the even spread.** Falsifier: K5.
6. **ptxas inlines the device function and pushes a kernel over an occupancy step.** Falsifier: K4.
7. **The chain of 5.3 is rejected on review**: its two non-trivial links are observation order
   through other writers' adds (P43, P45) and stream order between reader kernels (P47, P48). If
   either is judged a reading, reuse must wait for a kernel-end edge and K = 2 is not enough.
8. **A failed reader** (broken module, a query error) stops the accounting while writers go on:
   visible (READER_STATE), not repairable in the process.
9. **The exit path** is best effort by the guide's own words; DROP_EXIT exists only when it ran.
10. **One owner**: llama.cpp runs with several server processes would count all but one as
    `not_owner`.

---

## 13 First checks, with decision rules written now

No bpftime build is needed for K1-K5: K1 and K2 are PTX overrides of the dumped rec modules
(`BPFTIME_CUDA_PTX_OVERRIDE_DIR`, `W/proto/rec/make_ovr.py`), each confined to the body of
`_bpf_helper_ext_0025`, using as raw device memory the device copy of a 1531 map the tool also
declares (its address is `map_info[fd].extra_buffer`, `TR:265-277`); K3 is a standalone CUDA program.

- **K1, the writer on a real kernel** (rms_norm p32, every thread, 705,536 attempts per timed run,
  zero point `none`, resolution about 1 ns, two passes as on 11-28). Forms: (a) W0-W4 with L = 1;
  (b) with L = 32; (c) (a) without W1; (d) (a) with `atom.relaxed` in W2 (the price of the acquire;
  a control, never shipped); (e) cursor pre-filled so every attempt takes F1; and (e) again on tg128
  mul_mat_vec_q every thread.
  - (a) <= 3.0 ns per record: L = 1 stays the default.
  - (a) > 3.0 ns and (a) - (b) > 1.0 ns: the default becomes L = 32 and lane-0 tools declare L = 1.
  - (a) > 10 ns: the cost claims of section 8 are false; stop before building.
  - (a) - (d) > 1.0 ns: read the SASS; evaluate the per-slot acquire (risk 1) before building.
  - (e) on tg128 below 0.90 x the probe alone (42.0 of 46.7 tokens/s): the drop path is too dear;
    the hint must move off the shared cursor (a per-(SM, lane) full flag) before building.
- **K2, lane-0 writer** on RoPE-K pp512 and mul_mat_vec_q tg128 (form (a), L = 1): <= 10 ns per
  kept record: go; > 20 ns: find the part by overrides first.
- **K3, protocol correctness** (two streams, reader passes at random phases, a writer variant with
  `nanosleep` between W2 and W4, a second process forcing time slices; records carry a unique id
  and a check word): over >= 10^8 attempts the identity must be exact at every quiescent point, with
  0 duplicates, 0 torn records, 0 tag mismatches. Controls that must fail: reuse without the FREE
  test; commit by plain store with a relaxed gather load; per-buffer cursors with a separate
  selector word and no seal. Any violation in the protocol: the design is wrong, stop. A control
  that passes: the harness cannot see that fault; fix it before trusting a zero.
- **K4, SASS and registers**: the compiled forms of W2 and R1; whether ptxas folds a warp's adds on
  the (SM) word into one atomic; register count, frame and warps per SM of the four llama.cpp
  kernels with the routed call. Rule: any kernel losing warps per SM (48 / 8 / 36 / 48 today):
  shrink the call (geometry from the header, one argument less) and repeat before building.
- **K5, A1's burst**: one raw record run on RoPE-K lane 0 with today's path (34.6 MB,
  `F/shardload.md` F.9) for the per-launch maximum per SM, and the hooked synchronize calls per gap
  between RoPE-K launches. Maximum <= 3,072: H = 2. 3,072 < maximum <= 4,096, or any gap of 9.4 ms
  with no pass opportunity at a 2 ms period: default H = 4. Maximum > 4,096: an (SM) key cannot
  promise zero drops at twice the even spread; restate A1's memory from the measured maximum.
- **K6, the pass's cost to the application**: the two reader kernels as a standalone `LD_PRELOAD`
  reader inside llama-bench (the form of step 0's copier, `R/step0-checks-20261115/e3-copyout/README.md`),
  full buffers every 2 ms. Loss <= 1.0% (pp512) and <= 2.0% (tg128): defaults stay. Above: lengthen
  the period until met and restate A2's kept share with it.
- **K7, pending slots**: in K3 and K6, the share of seals that leave a `todo` bit, with and without
  a second process. Below 10^-4 without a second process: stage one as written. Above: the third
  reader kernel moves into stage one.
- **K8, board facts** (two attribute reads and one pointer compare): the sync-domain count (must be
  1, else the type fails closed); whether `cuMemAllocHost` staging has host pointer = device pointer
  (if not, R6 rests on P53 and the guide's example, as 1531's staging does today).

---

## 14 Decisions that are the user's

1. A new declared type (1534) or a changed 1527.
2. What `max_entries` means (here: a burst budget in records for the whole device) and whether L
   comes from `map_flags`.
3. Policy when full: keep the oldest (stage one) or overwrite the oldest buffer (needs the later
   writer-driven advance).
4. Loss channel: status keys, companion array, in-band counts (all three here), or `lost_cb`
   through a perf presentation.
5. Ordering promise: per shard by (epoch, pos), nothing across shards or per thread.
6. Consumer API: the existing poll symbol plus a batch symbol now; a standard libbpf presentation
   later, or first.
7. Return codes: negative errno on the new type (changes what a tool that returns the helper's
   result observes).
8. A stuck writer: close the shard half the time and count (here), or hold and delay the other
   buffer's records.
9. A second application process: counted `not_owner` (here), not attached, or several owners.
10. Defaults: pass period 2 ms, sync gap 1 ms, queue two passes' worth, headroom 2; and whether
    in-call delivery becomes the default for end-of-run completeness.
11. The fallback for unroutable calls: a counted refusal (here) or a second, weaker write path.
