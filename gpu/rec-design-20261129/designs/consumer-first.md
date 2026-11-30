# Record stream designed from the consumer backwards: one queue per producer process, fed by epoch-switched device buffers under consumer credit

Design for `proto/recdesign/BRIEF.md` (2026-11-29), starting point "the reader". Design only: nothing
was built, run on the GPU, or changed in git. Written 2026-11-30.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`P` = `/home/jetson/src/bpftime-proto-70f7` (tip 004216068), `F` = `W/proto/recdesign/facts`.
Quote numbers (P1-P91, G1-G18, D1-D9, X1-X2) are those of `F/basis.md` section 1.
Tags: [computed] = arithmetic on cited figures; [estimate] = my projection from cited proxies, not
measured; [reading] = a step the text supports but does not state; [inferred] = derived from quoted
text or cited code.

Names used here (all plain, defined once):
- *stream map*: the new declared map type (number 1534, the next free of the 1530 series,
  `F/delivery.md` c1 [inferred]).
- *producer*: one application process with an agent; it owns one *device block* (device memory) and
  one *producer queue* (CPU memory in the shared segment).
- *shard*: one reservation word with two record buffers in the device block. Shard count `NSH` is 1
  or the SM count (8).
- *epoch*: the number in the upper half of a shard's reservation word; it selects which of the two
  buffers is open.
- *delivery*: two kernels on the agent's stream (*switch*, then *scan*), a read of pinned staging, a
  copy into the producer queue.
- *credit*: free bytes in the producer queue, read by the agent before a delivery.
- *held*: a shard whose switch was withheld because the credit could not take a full buffer.

---

## 1. Summary

**What the consumer gets.** One byte queue per producer process in the shared segment (CPU memory,
written only by that process's agent thread, read only by the one consumer). The queue carries frames:
record frames (a run of fixed-size records of one shard and one epoch, in reservation order), loss
frames (cumulative drop counts by reason) and state frames (producer exited, died, replaced). The
consumer reads it three ways, all over the same queue:
1. counters and state through plain `bpf_map_lookup_elem` on the stream map's fd (always, at any rate);
2. a batch poll, `bpftime_syscall_server__poll_gpu_stream` (new symbol; the old
   `bpftime_syscall_server__poll_gpu_ringbuf_map` keeps working on the new type as a per-record shim);
3. later stage: an unmodified libbpf `perf_buffer` consumer, served by an adapter that runs in the
   consumer's own interposed `epoll_wait`, where bpftime's perf path already copies producer shards
   into the buffer libbpf mapped (`P/runtime/src/handler/perf_event_handler.cpp:740-766, 800-804`,
   called from `P/runtime/src/bpftime_shm.cpp:495-535`).

**What the rates allow (decides the API).** A1 averages 1.74M records/s (16,384 per 9.4 ms, `F/shardload.md`
C.4 [computed]); A2 is 52M/s and A3 1,668M/s (`R/rec-current-20261128/README.md:251-252`). Measured
consumers: today's callback 43.6M/s idle and about 19M/s loaded (`README.md:210, 250-251`), `bpf()`
lookups about 7M/s (`R/step0-checks-20261115/e6-drain/README.md:28-42`), the existing per-record
producer entry points 2.5M/s (perf) and 5.8-6.1M/s (ring buffer) per feeder thread [computed from
396 and 164-173 ns, `/home/jetson/src/results/uprobe/remeasure-20261108/README.md:27-35`]. So a
standard libbpf consumer can carry A1-class streams and nothing above; A2 and A3 are loss cases for
every consumer, and the design's job there is to make the loss cheap, counted and attributed.

**Back-pressure.** The consumer position exists only in CPU memory. Before each delivery the agent
reads the credit; a shard is switched only if the queue can take a whole buffer of it. A shard that is
not switched stays as it is (its oldest records are kept), and writers that find it full take the drop
path: one strong load, one `red` on a sharded counter. So a slow or absent consumer turns into drops
at the cheapest place, counted on the device, and nothing is ever copied out of device memory only to
be thrown away.

**GPU side, as simple as the documents allow.** Per shard: one 64-bit word `W = epoch << 32 | count`
and two buffers of `CAP` slots; a slot is an 8-byte commit stamp plus the record. A writer reserves
and selects the buffer with one `atom.acq_rel.gpu.add` on `W` (P75, P78, P14), stores the record in
8-byte words (weak stores, P81), and commits with `st.release.gpu` on its own stamp (P29, P33). The
switch kernel retires the open buffer with one `atom.acq_rel.gpu.exch` on `W` (P79), only when the
other buffer is proven quiet (every reserved slot of its last epoch was acquired as committed by an
earlier scan). The scan kernel acquires each stamp (`ld.acquire.gpu`, P35), copies committed records to
pinned staging, marks them taken, and skips uncommitted slots without waiting; such a buffer is scanned
again at every later delivery and is not reopened until it is quiet. The agent reads staging after a
successful `cuStreamQuery` (P48, P47, P50, P52; driver call = [reading], D9) and copies into the queue.

**Accounting.** Every attempt ends in exactly one of: a reserved slot (counted exactly by the
exchange's old value) or one `red` add on a drop counter with a reason. Reserved slots end as enqueued,
or as one of two counted end-of-run reasons. One class cannot be counted and is declared: attempts made
after the last delivery of a process that is killed (section 6).

**Positions in one line each.** New declared type (1534), not a changed 1527. Payload in device memory,
moved by a reader kernel into pinned staging and by the agent into the queue. Shard key: none by
default (one shard per producer: total reservation order, burst known from the grid), (SM) as the
measured fallback. Fixed slots of `value_size`. Keep oldest, drop new. Loss channel: status keys on the
map itself plus in-band loss frames; `lost_cb` in the later perf presentation. Order: reservation order
per (producer, shard), late commits flagged. Negative errno return codes.

**Expected cost (all [estimate], bases in section 8).** Accepted record: 4.3-5.7 ns for one record per
warp leader, 1.0-1.4 ns per record for every-thread records (today 54-124 ns). Dropped attempt:
0.044-0.052 ns per attempt for every-thread records, 1.4-1.7 ns for a warp-leader record (today
8.8-16.4 ns). A3: about 43-44 tokens/s against 46.7-47.0 probe-alone (today 0.80-0.84), with about 1.8%
of attempts delivered and the rest counted. Memory for A1: 2.64 MiB in all at the minimum, 10.52 MiB
at the proposed default (section 2.5).

**Weakest points.** The drop path is the hot path of A3 and its cost is a sum of two figures measured
separately; a value-returning `atom` on one shared word was never timed on a real kernel; no delivery
that moves records was ever timed; the driver-call edges and the staging alias are readings; a killed
process leaves an unknown term.

---

## 2. Layout

### 2.1 Declaration (tool side)

```c
struct { __uint(type, 1534);                 /* GPU record stream */
         __uint(max_entries, 65536);          /* records per device buffer, all shards together, per producer */
         __type(key, u32);                    /* status key, section 7.2 */
         __type(value, struct my_record);     /* slot payload: sizeof must be a multiple of 8, 8..1024 */
         /* optional: __uint(map_extra, ...) queue KiB | producers << 32 | shards << 40 */
} events SEC(".maps");
/* probe, unchanged call form (F/consumers.md 3.1): */
bpf_perf_event_output(NULL, &events, 0, &rec, sizeof(rec));
```

`map_extra` already reaches the handler (`P/runtime/include/bpftime_shm.hpp:39`,
`P/runtime/syscall-server/syscall_context.cpp:911`). Derived geometry (one shared header,
`gpu_recstream_layout.h`, as `gpu_devhash_layout.h` does for 1533):

| name | meaning | default |
|---|---|---|
| `S` | payload bytes = `value_size` | from the declaration |
| `SLOT` | `8 + S` (stamp + payload) | |
| `NSH` | shards per producer, 1 or 8 | 1 (decided by first check T2) |
| `CAP` | slots per buffer per shard = `max_entries / NSH` | |
| `Q` | producer queue bytes, a multiple of 8 | `4 * max_entries * (S + 8)`: four buffers in the worst-case frame form; at least 256 KiB |
| `NP` | producer slots (application processes that can write at once) | 1 (user's decision) |
| `R` | drop reasons counted on the device | 4 |

### 2.2 Device block (device memory, `cuMemAlloc`, one per stream map and producer process)

Zeroed on a private stream and synchronized before its address is published, as 1531 does
(`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp:1419-1437`). All offsets are compile-time functions
of (`S`, `NSH`, `CAP`).

| part | offset | size | written by | read by | access form |
|---|---|---|---|---|---|
| header | 0 | 128 B | CPU once, before publication | scan kernel (self-check only) | plain |
| reservation words `W[s]` | 128 + 128 s | 8 B each, 128 B apart | writers (`atom.add`), switch kernel (`atom.exch`) | writers (pre-check), switch kernel | strong, 64-bit, `.gpu`, one address |
| reader state `RET_EPOCH[s]`, `RET_N[s]`, `DONE[s]`, `SCAN[s]` | after `W` | 64 B per shard | switch kernel (stores), scan kernel (`red` on `DONE`) | switch and scan kernels | strong `.gpu` |
| `MISMATCH` | after the state | 8 B | scan kernel (`red`) | scan kernel sum | strong `.gpu` |
| drop counters `C[r][sm * 32 + lane]` | after that | `R * 256 * 8` = 8,192 B | writers (`red.add`), trampoline fallback (generic `atom.add`) | scan kernel (`ld.relaxed.gpu`) | strong `.gpu` |
| buffers `BUF[s][b]`, b in {0, 1} | after the counters | `NSH * 2 * CAP * SLOT` | writers (payload weak, stamp `st.release.gpu`), scan kernel (stamp `st.relaxed.gpu`) | scan kernel (stamp `ld.acquire.gpu`, payload weak) | as listed |

Word formats:
- `W[s]` = `epoch << 32 | count`. `count` counts reservations made in the open epoch, including the
  ones past `CAP`. The open buffer is `BUF[s][epoch & 1]`.
- stamp of slot i, committed in epoch e: `Cst(e, i) = e << 32 | (i + 1)`; taken by the scan:
  `Tst(e, i) = Cst(e, i) | 0x80000000`. A zeroed or older stamp means "not committed in this epoch".
  `CAP <= 2^24`, so `i + 1` never reaches bit 31.
- drop reasons r: 0 `FULL` (no slot in the open buffer), 1 `SIZE` (call size differs from `S`),
  2 `UNROUTED` (the call reached the trampoline branch), 3 `NORING` (this process has counters but no
  buffers).

### 2.3 Pinned staging (host memory, `cuMemAllocHost`, one per stream map and producer process)

Written only by the two delivery kernels through the device pointer, read by the agent thread after a
successful stream query, as for 1531-1533 (`nv_gpu_model_maps.cpp:1296-1304`).

| part | size |
|---|---|
| per-shard header: action, epoch, raw count, n, open epoch, open count | 64 B * `NSH` |
| counter sums by (reason, SM) and `MISMATCH` | `R * 8 * 8 + 8` = 264 B |
| tags, one 8-B word per slot of one buffer per shard | `NSH * CAP * 8` |
| payload, one buffer per shard | `NSH * CAP * S` |

### 2.4 Shared segment (CPU memory, created by the syscall server at map creation; no CUDA call)

| part | size | written by |
|---|---|---|
| map header: geometry, consumer claim (pid), map-level totals (64 words) | 4,096 B | server at creation; consumer; agents at slot retirement |
| per producer slot: claim (pid, generation; open-file-description lock as 1533's claim, `P/runtime/src/bpf_map/gpu/README.md:16-17`), `prod_pos`, `cons_pos` (each on its own cache line), 64 status words | 4,096 B | owner's agent thread; `cons_pos` and `CONSUMED` by the consumer |
| per producer slot: the queue | `Q` | owner's agent thread only |

Frames in the queue are 8-byte aligned and never wrap (a `PAD` frame fills the end, the rule bpftime's
ring buffer already follows, `P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:352-373`):

```c
struct frame { u32 len;      /* bytes with this header, multiple of 8 */
               u16 kind;     /* 1 DENSE, 2 SPARSE, 3 LOSS, 4 STATE, 5 PAD */
               u16 flags;    /* 1 LATE, 2 AT_EXIT */
               u32 shard;  u32 count;       /* records, or words for LOSS/STATE */
               u64 seq;      /* delivery number of this producer, 64-bit */
               u32 epoch;  u32 first_idx; };  /* 32 B */
/* DENSE:  count records of S bytes, indices first_idx .. first_idx+count-1 of that epoch
   SPARSE: count times { u64 stamp (epoch, index); S bytes }   (used when a buffer has holes, and for late records)
   LOSS:   cumulative counters by reason (section 6), u64 each
   STATE:  { new state, pid, generation, final counters } */
```

### 2.5 Total memory

```
M_device  = 128 + NSH*128 + NSH*64 + 8 + R*256*8 + NSH*2*CAP*(8+S)
M_staging = NSH*64 + 264 + NSH*CAP*(8+S)
M_shared  = 4096 + NP*(4096 + Q)
```

A1 (16-B records, `S` = 16, `SLOT` = 24; one launch = 16,384 records; `NSH` = 1; `NP` = 1) [computed]:

| setting | `max_entries` | `M_device` | `M_staging` | `M_shared` | total |
|---|---:|---:|---:|---:|---:|
| minimum: one launch per buffer (`Q` = 1,572,864 B by the rule) | 16,384 | 794,952 B (786,432 buffers + 8,520) | 393,544 B | 1,581,056 B | 2,769,552 B = 2.64 MiB |
| proposed default: four launches per buffer (`Q` = 6,291,456 B by the rule) | 65,536 | 3,154,248 B | 1,573,192 B | 6,299,648 B | 11,027,088 B = 10.52 MiB |
| `NSH` = 8 with 1.5 times the even spread per SM (`CAP` = 3,072; allowance of `F/shardload.md` C.4m, not a bound) | 24,576 | 1,189,512 B | 590,600 B | 2,367,488 B (`Q` = 2,359,296 B) | 4,147,600 B = 3.96 MiB |

For comparison: today's map for the same item is 204 MiB (524,288 rings of 408 B,
`R/rec-current-20261128/README.md:194`), kernelretsnoop's layout at 524,288 threads 8,268 MiB
(`README.md:217`). None of the three parts depends on the grid; the idle consumer touches `NP` slot
headers.

---

## 3. Writer path (helper 25, device function `__bpftime_recstream_emit`)

The routing pass replaces a constant-fd helper-25 call block by a call of this function (section 10).
`BASE`, `NSH`, `CAP`, `S` are immediates at the call; the record is read from the probe's local depot
through the generic pointer the tool passed in param3 (`%SP` + constant,
`W/proto/rec/dump/rec/e91931f9...ptx:2592, 2818`). The function text is sm_70 PTX inserted before the
module's first function (`P/attach/nv_attach_impl/nv_thread_local_routing.cpp:1834-1853`).

```
; a0 = BASE (u64 immediate), a1 = geometry (CAP | NSH << 32 | S << 40), a2 = generic pointer to the record
; all control-word addresses pass through cvta.to.global, as 1531's adds do (nv_gpu_model_maps.cpp:141-147)

W0  mov.u32  %sm, %smid;  and.b32 %sh, %sm, NSH-1          ; shard hint only (P87-P89, G14); 0 when NSH = 1
    wa = BASE + 128 + 128*sh
W1  ld.relaxed.gpu.global.u64   %v, [wa]                   ; pre-check: strong load
    and.b64 %c, %v, 0xffffffff;  setp.ge.u64 %p, %c, CAP;  @%p bra FULL
W2  atom.acq_rel.gpu.global.add.u64  %old, [wa], 1          ; reserve AND select the buffer, one RMW
    and.b64 %i, %old, 0xffffffff;  shr.u64 %e, %old, 32
    setp.ge.u64 %p, %i, CAP;  @%p bra FULL                  ; overshoot: this attempt has no slot
    slot = BASE + OFF_BUF + ((2*sh + (e & 1))*CAP + i) * (8+S)
W3  for k = 0 .. S/8-1:   ld.u64 %w, [a2 + 8k];   st.global.u64 [slot + 8 + 8k], %w     ; weak, 8-byte words
W4  st.release.gpu.global.u64  [slot], (e << 32 | (i+1))   ; commit: this lane's own release
    return 0
FULL:
W5  ca = BASE + OFF_CNT + (0*256 + ((%smid & 7) << 5 | %laneid)) * 8
    red.relaxed.gpu.global.add.u64  [ca], 1                ; reason FULL, (SM, lane) shard as 1531
    return -28                                              ; -ENOSPC, the uapi's code for a full perf buffer
```

Returns and what each means:
- `0`: the record is reserved and committed. It is *not* a promise of delivery: the reader side is
  authoritative (section 6); a record committed after the last scan of a dying process is counted as
  `LOST_PENDING_AT_EXIT`.
- `-28` (`-ENOSPC`): no slot in the open buffer; counted in `C[FULL]` by this thread. The kernel's
  perf buffer returns the same code (`F/external.md` section 2).
- `-7` (`-E2BIG`): the call's constant size differs from `S`. The routing pass knows both at patch time
  and emits, instead of the call above, only `red.relaxed.gpu.global.add.u64 [C[SIZE] shard], 1` and the
  constant result: no run-time size test, no silent class.
- `-95` (`-EOPNOTSUPP`): the call reached the trampoline's branch (non-constant fd or a block the pass
  kept); counted in `C[UNROUTED]` with a generic `atom.add` (section 10.4).
- `-105` (`-ENOBUFS`): this process has counters but no buffers (no free producer slot, or the buffer
  allocation failed); the routed code is then only the `red` add on `C[NORING]`.

Properties used later:
- One attempt executes exactly one of {W2 with `i < CAP`} or {one counter add}. W1 only steers.
- Selection and reservation are the same RMW (the lesson of LTTng's offset word and NVBit's sealed
  head, `F/external.md` 11.2 item 4): there is no moment at which a thread holds a buffer choice
  without a reservation in it.
- The address of `W` is warp-uniform (an immediate when `NSH` = 1), so ptxas may turn W2 into one
  atomic per warp plus a shuffle (`R/hash-round1-20261126/c3/forms.sass:71-111`). That is the
  compiler's choice and only a cost expectation (`F/basis.md` section 6 item 14); the per-thread
  semantics above do not change.
- No loop, no retry, no wait: the path is wait-free per lane.
- Constant sizes in all seven surveyed tools are multiples of 8 (`F/consumers.md` 3.1), so 8-byte words
  on both sides: no mixed-size access (P26).

---

## 4. Reader and delivery path

### 4.1 Who runs it and when

The existing agent delivery thread: one thread, one non-blocking stream, relaxed capture mode, waits
with `cuStreamQuery`, never synchronizes (`nv_gpu_model_maps.cpp:493-507, 520-521, 828-845`; G15, D3).
A stream map is a third registered kind beside arrays and hash maps, with its own module and its own
`broken` flag (the 1533 pattern, `nv_gpu_model_maps.cpp:433-437`).

Triggers (all existing; nothing new is hooked):
- an application synchronize that no delivery has covered yet: due `SYNC_GAP` after the previous
  delivery (default 2 ms, `BPFTIME_GPU_STREAM_SYNC_GAP_MS`);
- a timer: `BUSY` 20 ms while the last delivery moved records or counters changed, `IDLE` 200 ms
  otherwise;
- while any shard is held and a consumer is attached, the thread wakes every `SYNC_GAP` and reads
  `cons_pos` (a CPU load, no GPU work); a delivery is due as soon as the credit covers one buffer;
- at exit (best effort, section 6.4); in the application's synchronize call when
  `BPFTIME_GPU_DELIVERY_AT_SYNC` is set (the documented route to completeness, section 8 A9).

Nothing is promised inside a launch (G3: "Higher-priority tasks do not preempt already running
lower-priority tasks."; G1), and no latency bound is promised for the two kernels.

### 4.2 One delivery, step by step

```
D0  syncs = app_sync_count()                          (CPU; before the enqueue, nv_gpu_model_maps.cpp:646)
D1  credit = Q - (prod_pos - acquire_load(cons_pos)) - LOSS_RESERVE - LATE_RESERVE     (CPU; LOSS_RESERVE = 512 B)
    LATE_RESERVE = sum over retired buffers that are not quiet of (64 + PENDING[s]*(S+8))
    grant  = bit mask of shards s, taken round-robin from a rotating start, while
             credit >= 64 + CAP*(S+8) for each granted shard     (worst case: every record in a SPARSE frame)
D2  enqueue kernel SWITCH(BASE, geometry, grant, force, staging)   - one GPU thread
D3  enqueue kernel SCAN  (BASE, geometry, staging)                  - grid of min(ceil(NSH*CAP/256), 1024) x 256, strided
D4  wait: cuStreamQuery every 50 us until CUDA_SUCCESS or the deadline; on the deadline the delivery stays
    OUTSTANDING (see below) and D5 is not run now
D5  read staging; build frames; copy into the queue; release-store prod_pos; update status words;
    release-increment DELIVERIES; wake the consumer's futex if it waits
```

**SWITCH kernel** (one thread, loops over the shards; every access a strong `.gpu` operation):

```
for s in 0 .. NSH-1:
  v  = ld.relaxed.gpu W[s];   rn = ld.relaxed.gpu RET_N[s];   dn = ld.relaxed.gpu DONE[s]
  staging.hdr[s].open = v
  if rn != dn:                          ; the retired buffer still has uncommitted reservations
        st.relaxed.gpu DONE[s] = 0;  st.relaxed.gpu SCAN[s] = 1;  hdr.action = BLOCKED;  continue
  if (v & 0xffffffff) == 0:             ; nothing reserved in the open epoch
        st.relaxed.gpu SCAN[s] = 0;  hdr.action = EMPTY;  continue
  if !(grant bit s) and !force:
        st.relaxed.gpu SCAN[s] = 0;  hdr.action = HELD;   continue
  old = atom.acq_rel.gpu.global.exch.u64 W[s], ((v >> 32) + 1) << 32     ; retire and open in one RMW
  n   = min(old & 0xffffffff, CAP)
  st.relaxed.gpu RET_EPOCH[s] = old >> 32;  RET_N[s] = n;  DONE[s] = 0;  SCAN[s] = 1
  hdr = { action = SWITCHED, epoch = old >> 32, raw = old & 0xffffffff, n }
```

Only this kernel changes an epoch, and deliveries are serialized on one stream, so the epoch read in
`v` is the epoch the exchange replaces.

**An outstanding delivery.** From D2 until D5 has read its staging, a delivery is outstanding, and
no further SWITCH or SCAN is enqueued for that map: a SCAN that ran after the deadline has marked
slots taken and its staging is the only copy of them. The next wake (timer, synchronize, in-call or
exit path) first queries the stream again; once the query succeeds, D5 runs on the untouched staging
and only then may a new delivery start. If the stream never completes, nothing more is enqueued, the
map's `broken` flag and `STATE` = 4 are set, and the records of that delivery and everything after
it fall under the declared unknown term of section 6.4.

**SCAN kernel** (thread t handles the slots g = t, t + T, ... with g = s * CAP + i; T = thread count):

```
if ld.relaxed.gpu SCAN[s] == 0 or i >= RET_N[s]:  skip
e  = RET_EPOCH[s];   sa = address of the stamp of BUF[s][e & 1] slot i
x  = ld.acquire.gpu.global.u64 [sa]
if x == Cst(e, i):                                   ; committed, not yet taken
      copy S/8 words: ld.global.u64 -> st.u64 staging.payload[g]         ; weak loads, plain stores to staging
      st.u64 staging.tag[g] = 1
      st.relaxed.gpu.global.u64 [sa] = Tst(e, i)                          ; taken
      red.relaxed.gpu.global.add.u64 DONE[s], 1
elif x == Tst(e, i):                                 ; taken by an earlier scan of this buffer
      st.u64 staging.tag[g] = 2;   red.relaxed.gpu.global.add.u64 DONE[s], 1
else:                                                ; reserved, not committed: do not wait
      st.u64 staging.tag[g] = 0
      if (x >> 32) == e:  red.relaxed.gpu.global.add.u64 MISMATCH, 1     ; this epoch, wrong index: must stay 0
also, threads 0 .. R*8-1: sum the 32 lane words of one (reason, SM) with ld.relaxed.gpu -> staging
```

**What happens to a reserved, uncommitted slot.** The scan leaves it (tag 0) and does not wait. The
buffer then has `DONE < RET_N`, so the next SWITCH does not reopen it (action `BLOCKED`) and the next
SCAN looks at all its slots again: slots now committed are copied and arrive in a `SPARSE` frame with
the `LATE` flag; taken slots are only recounted. Meanwhile the shard keeps writing into its other
buffer; if that one fills before the retired one is quiet, further attempts are `FULL` drops
(attributed as `DROP_FULL_PENDING`, section 6.2). No reader ever spins on another kernel's thread
(G12; the 2.5 ms stalls of `R/step0-checks-20261115/README.md:39`).

**How storage is reused.** A buffer is reopened only by a SWITCH that found `RET_N == DONE` for it,
that is, after an earlier SCAN kernel acquired every one of its reserved slots as committed and marked
it taken. There is no head or tail in device memory, no per-record freeing, no reset store under live
writers. Stale stamps need no clearing: a taken stamp has bit 31 set and an older epoch, and can never
equal `Cst` of a later epoch (also not after the 32-bit epoch wraps).

**Agent step D5** (CPU): for each shard with action `SWITCHED` or `BLOCKED`, walk the tags of slots
0 .. n-1. A leading run of tag 1 becomes one `DENSE` frame (one `memcpy`); any tag-1 slot after the
first hole goes into one `SPARSE` frame. `ENQUEUED += ` number of tag-1 slots; for `SWITCHED`,
`RESERVED += n`. The frames always fit: the grant in D1 reserved the worst case for all n slots of a
switched buffer; the part of it that belongs to slots still pending stays charged as `LATE_RESERVE`
until the buffer is quiet, so no other shard's delivery can use the room of a late record; and the
consumer can only free space. Counter sums are compared with the previous delivery's and the differences added to
the status words (section 6.2). If any counter changed, a `LOSS` frame with the cumulative values goes
in front of the data frames. Then `prod_pos` is release-stored once for the whole delivery.

### 4.3 Budget

- **Per delivery, records:** at most `max_entries` (one buffer per shard). That is the device-side
  budget and the staging size.
- **Per delivery, bytes on the CPU:** at most `NSH * (64 + CAP*(S+8))`, bounded by the credit.
- **Per second:** at most `max_entries / SYNC_GAP` = 32.8M records/s at the defaults (65,536 per
  2 ms) [computed], and never more than the consumer frees.
- **Time per delivery** [estimate]: 0.4-1.0 ms for 65,536 16-B records = one snapshot-style delivery
  (0.30-0.65 ms measured for `lat` including the wait behind application kernels,
  `R/map-model-proto-20261116/README.md:218-219`) plus a second launch (8-80 us,
  `F/delivery.md` b5) plus a 1 MiB `memcpy` (about 0.2 ms at the 5.2-5.9 GB/s of the existing word
  loop, `F/delivery.md` b5 [computed]). Never measured for records: first check T3.
- **A delivery that would move nothing** (all shards `HELD` or `EMPTY`) is known only after SWITCH
  ran; its cost is two short launches. While every shard is held the thread falls back to the `BUSY`
  timer for counter refreshes.

---

## 5. Memory-model argument

Shared conditions for every control word (`W`, stamps, reader state, counters), from `F/basis.md`
section 2: every access is a strong 64-bit operation (P11), `.gpu` scope written out or by default
(P77), through the one device address of a `cuMemAlloc` block (P22), on sm_87 (P1, P80), one memory
synchronization domain (G9: "CUDA will report a count of 1 on devices prior to compute capability
9.0"; checked at start-up, section 13 T6). No CPU thread ever touches the device block while kernels
run: the CPU reads only staging and the queue.

| step | operation | documented basis | what is a reading or an inference |
|---|---|---|---|
| W1 pre-check | `ld.relaxed.gpu` of `W` | a strong read; with the atomics on `W` it is morally strong (P21-P23), so it returns one whole committed value (P63) | none needed for correctness: the value only chooses between W2 and W5; either choice ends in a counted outcome |
| W2 reserve | `atom.acq_rel.gpu.add` on `W` | P75 (returns the old value atomically), P78 and P64-P67 (atomic against every other `atom` on `W`), P14 (`.gpu` "also includes other kernel grids invoked by the host program on the same compute device": two kernels on two streams are covered), P27 | that the returned values are the running sums, hence disjoint (epoch, index) pairs: [inferred] in `F/basis.md` step 1 from P61, P64-P66 |
| W3 payload | weak `st.global.u64` | P81: visible "only when synchronization is established by other means" (W4 and R3 supply it) | one writer per slot per epoch follows from W2 [inferred] |
| W4 commit | `st.release.gpu` on the slot's stamp | P29, P30 (a release operation), P33 (covers the same thread's earlier stores: its own payload) | none; each lane releases for itself because "the warp is not a scope" (P16) |
| W5 drop | `red.relaxed.gpu.add` on a counter | P78, P64-P67: no add is lost | none |
| R2 switch | `atom.acq_rel.gpu.exch` on `W` | P79 (`exch` is an `atom` operation), P78: every reservation is entirely before or entirely after the exchange, so the old value is the final count of the retired epoch and no later `atom.add` can return that epoch | exactness of the count: [inferred], `F/basis.md` step 5 |
| R3 scan | `ld.acquire.gpu` on the stamp, then weak payload loads | P35, P36 (an acquire operation); P46: the writer's release synchronizes with it when the acquire reads the value the release wrote; P54-P57 then order the payload stores before the loads; P70 excludes older values | none; this is the 1533 snapshot's form (`nv_gpu_model_maps.cpp:207-209, 275`) |
| R4 staging | kernel stores to pinned memory, agent reads after `cuStreamQuery` returned success | P48 (end of threads -> end of kernel), P47 (SWITCH before SCAN on one stream), P50, P52 (a successful query behaves as the synchronize), P53 (proxy-preserved) | the driver's `cuStreamQuery` carrying the edge the text states for the runtime call (D9); whether the staging pointer is an alias on this board (D5 against D6): both [reading], both shared with 1531-1533 |
| R5 queue | agent copies, release-stores `prod_pos`; consumer acquire-loads it | CPU shared memory only: no NVIDIA text (C5 claim 8); X1, X2 as recommended practice | the whole hop rests on the CPU's memory model; the consumer never maps memory the GPU writes, so the alias assumption of today's 1527 poll is not used |

**Reuse of a slot (the chain the model asks for, `F/basis.md` step 2).** Let A write slot i in epoch e
and B write the same slot in epoch e+2:
A's payload stores -> (program order, P54) A's `st.release` of `Cst(e,i)` -> (synchronizes, P46)
the SCAN thread's `ld.acquire` that read `Cst(e,i)` -> (program order) its `st.relaxed` of `Tst(e,i)`
and its `red` on `DONE` -> (P48: end of the SCAN kernel's threads synchronizes with the end of the
kernel; P47: completion of a task synchronizes with the start of the following task in the same
stream, repeated up to the SWITCH that reopens the buffer; P48: start of that kernel synchronizes with
the start of its thread) -> that thread's `atom.acq_rel.exch` on `W`, a release operation (P9) ->
(synchronizes, P46, through observation order: P43-P45 let the write of the exchange reach B's read
"through an optional sequence of atomic read-modify-write operations", the other writers' adds) B's
`atom.acq_rel.add` on `W`, an acquire operation (P8) -> (program order) B's payload stores and B's
stamp store. So A's and B's stores to the slot are related in causality order, hence in coherence order
(P61): no data race (P25), and a reader that acquired B's stamp cannot be given A's payload (P70).
The same chain orders the scan's `Tst(e,i)` store before B's `Cst(e+2,i)` store, and puts both before
the epoch-(e+2) scan's acquire, which therefore cannot return `Cst(e,i)` (P70): an uncommitted slot of
a reused buffer always reads as "not committed".

**Why the retired buffer is quiet when reopened.** The set of threads allowed to write into
`BUF[s][e & 1]` in epoch e is exactly the set whose `atom.add` returned (e, i < CAP). The exchange
closes that set (R2). Each member writes only its own slot, and its last operation there is the stamp
release. A SCAN that acquired `Cst(e,i)` is causally after all of that member's stores. `DONE == RET_N`
means every member was acquired. Nothing here uses an application synchronize: with two streams (A5) a
stream synchronize says nothing about the other stream, so the proof rests on the seal and the
per-slot acquires only.

**Interleavings considered.**

1. *Writer stalls 2.5 ms between W1 and W2.* It then reserves in whatever epoch is open at W2 (the
   epoch comes from W2's result, not from W1). A stale "full" at W1 costs a counted drop that might
   have fitted; a stale "not full" leads to W2, which decides.
2. *Writer stalls between W2 and W3, inside W3, or between W3 and W4.* If a SWITCH retired its epoch
   meanwhile, the SCAN sees its slot as uncommitted (tag 0), the buffer stays retired and unopened,
   and nobody else can be given that slot. When the writer resumes it stores and commits; a later SCAN
   delivers the record as `LATE`. If the process ends first, the slot is counted as
   `LOST_PENDING_AT_EXIT`.
3. *Writer stalls after W4.* Nothing depends on it.
4. *SWITCH runs between two writers' W2.* The first is in the old epoch, the second in the new one;
   both selected their buffer by their own W2.
5. *SWITCH runs while 32 lanes of one warp are in W2.* Some lanes get the old epoch, some the new;
   each lane's (epoch, index) is its own.
6. *SCAN runs while a writer is in W3.* The stamp is not `Cst`, so the payload is not read: the reader
   never loads a payload word it has not acquired.
7. *SCAN reads a stamp just after W4 in wall-clock terms but does not see it.* Allowed (no clause
   bounds visibility in time, `F/basis.md` section 6 item 8); the slot is then pending and is taken by
   a later scan.
8. *Two kernels on two streams on one shard (A5).* All their W2 are pairwise atomic (P14, P78); slots
   are disjoint; each commits its own stamp. No busy word, no try-lock.
9. *Two SWITCH or SCAN kernels at once.* Excluded: one delivery thread, one stream, `run_mutex`
   (`nv_gpu_model_maps.cpp:424`); in-call and exit deliveries take the same mutex.
10. *A kernel of another process.* It has its own device block; no word is shared (the documents give
    two processes no common scope, `F/basis.md` step 4).
11. *The delivery thread stops (a stream-map `broken` flag after a timeout).* No more switches: the
    open buffers fill, every further attempt is a counted `FULL` drop on the device, and the status
    word `STATE` shows `STALLED`; the counts are in device memory and reach the reader only if a later
    delivery (the exit one) runs. This is the same exposure as the killed process of section 6.4.

**Wrap of every counter.**
- `W.count` (32 bits): grows by one per W2. W1 stops a thread from reaching W2 once the count is at
  `CAP`; by single-copy atomicity of morally strong operations (P63) a W1 that follows the `CAP`-th
  reservation in the word's order sees it [reading of P63], so the overshoot is bounded by the threads
  that were between W1 and W2 at that moment, at most the resident lane slots of the kernels running
  (12,288 per running kernel on this board [inferred, hardware fact, not a documented bound]). A carry
  into the epoch would need 2^32 - `CAP` such threads. Run-time check with a counted fallback: SWITCH
  reports the raw count; a raw count above 2^31 sets the fault state (`STATE` = 4), which tells the
  reader that this producer's counts can no longer be trusted. It is detection, not prevention.
- `W.epoch` (32 bits): 99 days at 500 switches per second [computed]; a wrap changes parity correctly
  (2^32 is even) and stamps cannot collide across the wrap (section 4.2).
- Drop counters, `DONE`, status words, `prod_pos`, `cons_pos`, `seq`: 64-bit. The largest rate, A3's
  1,668M drops per second on 256 words, needs centuries [computed].
- `DONE[s]` is reset to 0 by SWITCH before every scan of a buffer, so it never exceeds `CAP`.

---

## 6. Accounting

### 6.1 The identity

Per producer, cumulative, with every term where the reader can see it (status words, section 7.2):

```
attempts  =  RESERVED + OPEN + DROP_FULL + DROP_SIZE + DROP_UNROUTED + DROP_NORING
RESERVED  =  ENQUEUED + PENDING + DROP_EXIT_QUEUE_FULL + LOST_PENDING_AT_EXIT
ENQUEUED  =  CONSUMED + (records still in the queue)
DROP_FULL =  DROP_FULL_BURST + DROP_FULL_CONSUMER + DROP_FULL_PENDING
```

`attempts` is not counted separately: it is the sum of the right-hand side, each term of which is
exact (one RMW per attempt, section 3). `DROP_NORING` belongs to a process without a producer slot
and is kept in the map-level words. An independent count for tests comes from the tool's own
counter (a 1531 word per return code, as `W/proto/rec/pt_rec.bpf.c:133` does).

### 6.2 Where each term is counted and how it reaches the reader

| term | counted by | exactness | reaches the reader |
|---|---|---|---|
| `RESERVED` | SWITCH: `min(old count, CAP)` of each retired epoch | exact (R2) | status word at the delivery that switched |
| `OPEN` | reservations in the epoch that is still open; SWITCH copies `W` to staging | a gauge, exact at the read, moves on | status word `OPEN`; becomes `RESERVED` at the next switch |
| `ENQUEUED` | agent: tag-1 slots copied into the queue | exact | status word, and the frames themselves |
| `PENDING` | agent: `RET_N` minus slots taken so far, per retired buffer | exact gauge | status word; 0 when quiet |
| `DROP_FULL` | writers: `C[FULL]`, one `red` per attempt | exact, cumulative | sums in staging at every delivery |
| split of `DROP_FULL` | agent, per delivery: the difference since the previous delivery goes to `_CONSUMER` if the shard was `HELD` at the previous delivery, to `_PENDING` if it was `BLOCKED`, else to `_BURST` | the sum is exact; the split is by interval, so adds in flight at a delivery fall into the next interval | three status words, `LOSS` frames |
| `DROP_SIZE`, `DROP_UNROUTED`, `DROP_NORING` | device counters `C[1..3]` | exact | status words, `LOSS` frames |
| `DROP_EXIT_QUEUE_FULL` | agent, exit delivery only: records staged by a forced switch that the queue could not take | exact | status word, `STATE` frame |
| `LOST_PENDING_AT_EXIT` | agent, exit delivery only: `PENDING` when its deadline ends | exact | status word, `STATE` frame |
| `CONSUMED` | consumer: records handed to the callback | exact | status word written by the consumer |

With `NSH` = 8 the (SM, lane) drop counters give the per-shard split directly; with `NSH` = 1 there is
one shard.

### 6.3 What is kept under loss

Between two switches a shard keeps the first `CAP` reservations and drops the rest (keep oldest, drop
new). Under sustained overload (A2, A3) the kept records are therefore **not a uniform sample**: they
are the records reserved first after each switch, biased towards the kernels and blocks that run
right after a delivery. The loss frames say how many were dropped in each interval, not which.

### 6.4 Process exit, kill, and producers without buffers

- **Exit (atexit; best effort because CUDA calls after main are undefined,
  `nv_gpu_model_maps.cpp:889-894`).** The exit delivery runs SWITCH with `force` (no credit gate) and
  SCAN, repeated while `PENDING > 0` until the existing 1 s deadline. Staged records that fit go into
  the queue; the rest are counted `DROP_EXIT_QUEUE_FULL`; slots still pending are counted
  `LOST_PENDING_AT_EXIT`. A final `LOSS` frame and a `STATE` frame (`EXITED`, final counters) are
  written into the reserved 512 B, `EXIT_DELIVERY` is set, the slot's state becomes `EXITED`. The
  queue lives in the server's segment and stays readable after the application is gone.
- **Kill, or an exit path that skips atexit.** No handler runs. What the reader has: every status word
  as of the last delivery, the frames delivered so far, and `STATE = DIED`, set by the consumer's poll
  (or by the next agent that claims the slot) when the slot's claim lock is found released without
  `EXIT_DELIVERY` (1533's open-file-description lock, released by the kernel at exit, kill and exec,
  `P/runtime/src/bpf_map/gpu/README.md:111, 124-125`). **The identity is then not exact.** The unknown term
  is *attempts made after the last delivery*: stored but undelivered records, at most
  `2 * max_entries` (both buffers of every shard), plus drops since the last delivery, which have no
  bound (a full shard counts drops at the application's attempt rate). The reader sees that the term
  exists (`DIED`, `LAST_DELIVERY_NS`, `SYNCS_COVERED`) and cannot see its size. With
  `BPFTIME_GPU_DELIVERY_AT_SYNC` the term shrinks to the attempts of kernels launched after the last
  synchronize, at that mode's price (A9).
- **A second application process.** It claims the next free producer slot and gets its own device
  block, staging and queue; the two processes meet only in the segment. If no producer slot is free
  (default `NP` = 1), the agent allocates the 8.5 KiB head of the block only (words and counters, no
  buffers) and the routed code counts every attempt in `C[NORING]`; these counters are delivered into
  the map-level totals (CPU atomic adds, any number of processes), and `PRODUCERS_NORING` counts such
  processes.
- **A process in which even that allocation fails, or whose module would call helper 25 on a stream
  map with no device block.** The routing pass refuses the module (it throws, the module runs
  unprobed: the existing behaviour for a block the pass cannot handle,
  `P/runtime/src/bpf_map/gpu/README.md:133-134`), and the agent increments `PRODUCERS_REFUSED` in the
  map header. No attempt is made, so none is uncounted. The trampoline's branch for a base of 0 can
  then only be reached by a module patched before the block existed, which the pre-pass allocation
  rules out (section 10.3).
- **A slot claimed again after its owner died.** The new owner writes a `STATE` frame (`REPLACED`, new
  pid and generation), folds the old owner's final status words into the map-level totals, and
  continues the same queue: an unfinished batch of the dead owner lies beyond `prod_pos` and is simply
  overwritten, there is no busy record to recover.

---

## 7. CPU view

### 7.1 What the tool calls, and what each path can carry

| path | what the loader writes | loss channel | measured basis of its rate | share of A2 delivered (52M/s) | share of A3 (1,668M/s) |
|---|---|---|---|---:|---:|
| status lookups | `bpf_map_lookup_elem(fd, &key, buf)` | is the loss channel | not rate-bound: counters only | counts 100% | counts 100% |
| batch poll (stage one) | `dlsym` of `bpftime_syscall_server__poll_gpu_stream`, a loop | in-band `LOSS` and `STATE` batches with reasons, plus the status keys | today's per-record callback: 43.6M/s idle, about 19M/s under tg (`R/rec-current-20261128/README.md:210, 250-251`); the batch form is unmeasured (T4) | 37% loaded, 84% idle [computed] | 1.1% loaded, 2.6% idle [computed] |
| old poll symbol (shim) | unchanged loaders (`kernelretsnoop.c:89-111`, `pt_loader_rec.c:268-330`) | status keys only (the old callback has no room) | the same figures | as above | as above |
| libbpf `perf_buffer` (later stage) | unmodified `perf_buffer__new(fd, pages, sample_cb, lost_cb, ...)` and `perf_buffer__poll` | `lost_cb(ctx, cpu, cnt)`: one number, no reason | existing per-record entry point 396 ns through a uprobe helper = 2.5M/s [computed, `uprobe/remeasure-20261108/README.md:27`]; the adapter of 7.4 is unmeasured (T4) | 4.8% at 2.5M/s [computed] | 0.15% [computed] |
| libbpf `ring_buffer` (not planned) | `ring_buffer__new` | none in the API | 164-173 ns = 5.8-6.1M/s [computed, same file :31, :35] | 11-12% | 0.35-0.37% |
| records pulled through `bpf()` commands (not offered) | lookup or pop per record | | about 7M/s (`R/step0-checks-20261115/e6-drain/README.md:28-42`) | 13% | 0.42% |

The shares are against the attempt rate at llama.cpp's own speed; when the application runs slower
under the probe the attempt rate falls with it (section 8).

### 7.2 Status keys (standard `bpf()` API)

`bpf_map_lookup_elem(fd, &key, value)` on the stream map returns `value_size` bytes starting at status
word `w` (so a 16-B value returns two words; zero-padded at the end). `key = p * 64 + w` for producer
slot `p`; `key = 0xFFFF0000 + w` for the map-level words. Update, delete and next-key return `EPERM`
or `ENOTSUP` in stage one. The agent writes the words with relaxed atomic stores and release-increments
`DELIVERIES` last; a lookup acquire-loads `DELIVERIES` first (the 1531 rule,
`nv_gpu_model_maps.cpp:101-116, 689-709`). Words are independent counters, as 1533's companion words.

| w | producer word | w | producer word |
|---:|---|---:|---|
| 0 | `DELIVERIES` | 12 | `DROP_FULL_PENDING` |
| 1 | `EXIT_DELIVERY` | 13 | `DROP_SIZE` |
| 2 | `OWNER_PID` | 14 | `DROP_UNROUTED` |
| 3 | `SYNCS_COVERED` | 15 | `DROP_EXIT_QUEUE_FULL` |
| 4 | `SYNCS_AT_EXIT` | 16 | `LOST_PENDING_AT_EXIT` |
| 5 | `LAUNCHES_AFTER_LAST_SYNC` | 17 | `PENDING` (gauge) |
| 6 | `STATE`: 0 free, 1 live, 2 exited, 3 died, 4 stalled or fault | 18 | `LATE_RECORDS` |
| 7 | `RESERVED` | 19 | `HELD_SWITCHES` |
| 8 | `ENQUEUED` | 20 | `BLOCKED_SWITCHES` |
| 9 | `OPEN` (gauge) | 21 | `STAMP_MISMATCH` (must be 0) |
| 10 | `DROP_FULL_BURST` | 22 | `LAST_DELIVERY_NS`, 23 `SEQ`, 24 `QUEUE_USED`, 25 `CONSUMED`, 26 generation |
| 11 | `DROP_FULL_CONSUMER` | | |

Words 0-5 keep 1531's meaning (`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:46-70`). Map-level
words: geometry (`S`, `NSH`, `CAP`, `Q`, `NP`), `PRODUCERS_LIVE`, `PRODUCERS_NORING`,
`PRODUCERS_REFUSED`, `DROP_NORING`, the consumer's pid, and the sums of words 7-16 over retired owners.

### 7.3 Batch poll (new symbol, exported beside the old one in `syscall-server.version`)

```c
struct bpftime_gpu_stream_batch {
    uint32_t kind;        /* 1 records, 3 loss, 4 state */
    uint32_t flags;       /* 1 LATE, 2 AT_EXIT, 4 each record is prefixed by a u64 stamp (epoch << 32 | index + 1) */
    uint32_t producer, pid;
    uint32_t shard, epoch, first_idx, count;
    uint32_t rec_size, stride;       /* stride = rec_size, or rec_size + 8 with flag 4 */
    uint64_t seq;                     /* delivery number of that producer */
    const void *data;                 /* valid until the callback returns */
};
int bpftime_syscall_server__poll_gpu_stream(int mapfd, void *ctx,
        int (*fn)(void *ctx, const struct bpftime_gpu_stream_batch *b),
        uint64_t max_records, int timeout_ms);
/* returns records handed over; -1 with EBUSY (another live consumer holds the map), EINVAL (not a stream map) */
```

Per call: for each producer slot (rotating start), acquire-load `prod_pos`, walk frames from
`cons_pos`, one callback per frame, release-store `cons_pos` after each callback returns. A consumer
that dies inside a callback has not advanced `cons_pos`: the next consumer gets that frame again
(at-least-once for one frame, stated). With nothing to read and `timeout_ms > 0` it waits on the
segment's existing wake-up futex (`P/runtime/src/bpftime_shm_internal.hpp:61-73`); the agent wakes it
after `prod_pos` moved. Cost of an idle poll: `NP` slot headers and one futex wait, whatever the grid
(today 90 us at 16,384 threads, 10.75 ms at 720,896, `R/rec-current-20261128/README.md:191-195`).
On each call the poll also checks the claim lock of every `live` slot and turns a released one into
`DIED` with a synthesized state batch.

### 7.4 The libbpf perf presentation (later stage; specified now so that the queue does not change)

1. A stream map created with a presentation flag answers `BPF_OBJ_GET_INFO_BY_FD` with type 4 (the one
   line at `P/runtime/syscall-server/syscall_context.cpp:1212`), which `perf_buffer__new` requires
   (`P/third_party/libbpf/src/libbpf.c:13839-13860`).
2. `bpf_map_update_elem(fd, &i, &perf_fd)` on it binds perf event `i` as a sink; libbpf does this for
   keys 0-5 on this board (`F/consumers.md` 1.3).
3. In the consumer's interposed `epoll_wait`, before a bound perf event answers `has_data()`, an
   adapter moves frames from the queue into the buffer libbpf mapped: each record becomes a
   `perf_sample_raw`, each `LOSS` frame a `PERF_RECORD_LOST` with the *difference* of the summed drop
   counts. When the libbpf buffer is full the adapter stops; the records stay in the queue, the credit
   shrinks, shards are held: the same back-pressure as for the batch poll.
4. New: a `LOSS` frame with no record behind it is still turned into a lone `PERF_RECORD_LOST` (today
   bpftime publishes a lost count only together with the next sample that fits,
   `P/runtime/src/handler/perf_event_handler.cpp:479-527`), so a trailing loss is not silent.

What this view cannot say: `lost_cb` carries one number and no reason (reasons stay in the status
keys); its `cpu` argument is the map key (shard modulo the bound keys; always 0 with one shard) and
says nothing about the GPU; shard and thread identity must be inside the record; a standard
`PERF_EVENT_ARRAY` or `RINGBUF` *declaration* carries neither a record size nor a capacity
(`F/consumers.md` 1.6), so this presentation is of a declared stream map, not of a standard-typed map.

### 7.5 Ordering promise

- Within one (producer, shard): frames arrive in epoch order, records inside a frame in reservation
  order (the order of the atomics on `W`, a real total order of the reservation events). With the
  default of one shard this is one total order per producer process.
- Exception, flagged: a record whose commit was not visible at its epoch's first scan arrives later in
  a `LATE` frame that carries its (epoch, index); a consumer that needs the exact order sorts by it.
- Across shards (`NSH` = 8) and across producers: nothing. Per thread: nothing beyond the above (ids
  may change mid-kernel; with one shard a thread's records do stay in reservation order). Time order
  is the tool's affair: `%globaltimer` in a record is a label, not a promise (P90).

### 7.6 Several application processes, one consumer

Each process has its own producer slot, device block and queue (a device ring belongs to one process:
`F/basis.md` step 4; the Orin has no CUDA IPC). The consumer round-robins the slots; every batch
names its producer and pid. One consumer per map: the claim word holds its pid; a second live consumer
gets `EBUSY`; a dead consumer's claim is replaced.

### 7.7 Slow or absent consumer

The queue fills (the oldest `Q` bytes stay for a consumer that attaches late), the credit falls below
one buffer, shards are held, writers drop at W1/W5, the agent stops moving records and only refreshes
counters on the `BUSY` timer. Every such drop is in `DROP_FULL_CONSUMER`, readable with a plain lookup
even if no consumer ever polls. The application pays the drop path only (section 8, A2 and A3).

### 7.8 What requirement 5 can honestly mean for a stream

"A defined CPU-side view through the standard `bpf()` API, ideally per-CPU map semantics"
(`RESEARCH_DIRECTIONS.md` on origin/main, line 120):
1. **Accounting and state: yes, through `bpf()` itself, at any rate.** Plain lookups on the map's own
   fd, exact, independent of the grid and of whether a consumer runs.
2. **Records through a standard consumer: only for A1-class rates.** In Linux a perf stream is not read
   through `bpf()` either: `bpf()` only installs the perf fds; the records come through mmap and epoll.
   That contract can be offered (7.4), at single-digit millions of records per second per consumer
   thread [estimate; 2.5M/s is the only measured bound]; A1's 1.74M/s fits, A2 and A3 do not, and
   their excess reaches the tool as `lost_cb` counts.
3. **Above that: a bpftime batch poll.** No standard consumer exists for it; measured ceiling of the
   per-record form 19-43.6M/s.
4. **"Per-CPU semantics" does not transfer.** The key of a perf event array would be a delivery lane
   (6 by default here), not a hardware position; presenting 8 SM shards as "CPUs" would need a loader
   that names its keys, which is no longer the unmodified call (`F/consumers.md` section 5).

### 7.9 New declared type or changed 1527

A new type follows from the above: the declaration must carry a record size and a per-producer budget
(`max_entries` of 1527 means entries per thread ring: 16, 256, 44, 4 in the surveyed tools); lookups
on the map return status (1527 returns `ENOTSUP`); return codes become negative errno, which changes
what gpu_ext's tools return and what `pt_rec` counts (`F/consumers.md` 1.5, 3.1). 1527 stays as it is.
The old poll symbol serves both types, so a loader that only polls needs no change.

---

## 8. Acceptance cases

Common inputs. Records per token [computed from `F/shardload.md` C.4]: pp512 lane 0: 704 (22 launches
of 16,384 per 512 tokens); p32 every thread: 22,048; tg128 lane 0: 765,952; tg128 every thread:
24,510,464. Per-record costs of the writer path, all [estimate], none measured in this combination:

| path | cost | basis |
|---|---|---|
| accepted, one record per warp leader | 4.3-5.7 ns per record | C4 `nosys`: 32-B record by lane 0, gpu-scope release, value-returning `atom` on a device counter shared by 1 to 8,192 warps: 3.2-4.5 ns per warp record, empty kernels (`F/basis.md` 4.6; `R/step0b-checks-20261116/c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md:28-45`); plus the W1 load, 1.1-1.2 ns for a one-lane warp instruction [32 x the 0.034-0.037 ns per thread of `R/hash-round1-20261126/README.md:43-52`] |
| accepted, every thread | 1.0-1.4 ns per record | C4 `ar32`: every lane, own gpu fence, `atom` on one shared device counter, 8-B store: 33.2-33.6 ns per warp = 1.04 ns per lane from 384 warps per counter up (`.../cost/summary.md:94-96`); plus a second payload word 0.03-0.09 (`R/step0-checks-20261115/README.md:64-65`) and the W1 load 0.034-0.037 |
| dropped, every thread | 0.044-0.052 ns per attempt | a strong load with compare, 0.034-0.037, plus a `red.global` add into (SM, lane) shards, 0.010-0.015, both measured on tg128 mul_mat_vec_q (`R/hash-round1-20261126/README.md:43-52`; `R/probe-cost-20261117/README.md:203`); their sum was never measured |
| dropped, one per warp leader | 1.4-1.7 ns per attempt | 32 x the line above (one active lane pays the warp instruction) |

- **A1, pp lane 0.** A launch's 16,384 records go into the open buffer of the one shard; with
  `CAP >= 16,384` they fit whatever the placement on SMs and warp slots (the burst follows from the
  grid; no headroom factor is needed, `F/shardload.md` F.2). Zero drops needs, besides `CAP`: one
  switch between two launches when `CAP` is one launch (launches are 9.4 ms apart, the sync gap is
  2 ms, pp512 made 859 synchronizations per item = one per 1.4 ms on average [computed from
  `F/delivery.md` a3]; their spacing is unmeasured: T0), or `CAP` of four launches (the default:
  the 20 ms `BUSY` timer spans at most three launch starts [computed]); and a consumer that frees the
  queue (average 1.74M records/s). A switch never closes the shard: the exchange opens the other
  buffer in the same RMW, and it is withheld if that buffer is not quiet. Memory: 2.64 MiB minimum,
  10.52 MiB at the default (section 2.5). Cost: 704 x 4.3-5.7 ns = 3.0-4.0 us per 397-399 us token =
  0.8-1.0% below the same probe without the call [estimate]; today 87.7-92.0 ns per record,
  2,113-2,115 against 2,509-2,521 tokens/s.
- **A2, tg lane 0.** Loss is certain. Kept: per switch interval, the first `max_entries` reservations
  (section 6.3: not a uniform sample). Counted: `C[FULL]` on the device, shown as `DROP_FULL_BURST`
  (the buffer filled between two deliveries) or `DROP_FULL_CONSUMER` (the queue had no room, shard
  held). A dropped attempt costs 1.4-1.7 ns [estimate] (today 8.8-16.4). With a consumer taking 19M/s:
  about 60% of the attempts made at the new speed are accepted, 765,952 x (0.6 x 4.3-5.7 + 0.4 x
  1.4-1.7) ns = 2.4-3.1 ms per token on 21.4-21.8 ms: 40-42 tokens/s [estimate] against 45.9-46.7
  probe-alone and 9.7 today. With no consumer: 43.3-44.5 tokens/s [estimate].
- **A3, tg every thread.** 24.5M attempts per token; the drop path is the hot path. Drops:
  1.08-1.27 ms per token [computed from the estimate]; accepted records (at most the consumer's 19M/s,
  about 0.44M per token): 0.44-0.61 ms; together 21.3-21.4 + 1.5-1.9 ms: **42.9-43.9 tokens/s
  [estimate] against 46.7-47.0 probe-alone (6-9% below), today 0.80-0.84.** About 1.8% of attempts
  delivered, the rest counted. Each 0.01 ns on the drop path is 0.245 ms per token, 1.1% [computed]:
  "near probe-alone" stands or falls with T2's measurement of that path, and I concede now that it is
  not "at probe-alone". Had drops been counted by a burned fetch-add on one shared word (no pre-check),
  the proxy is about 1.0 ns per attempt (`F/basis.md` 4.1), 24.5 ms per token, half speed: that is why
  W1 and the sharded `red` exist.
- **A4, p32 every thread.** 22,048 x 1.0-1.4 ns = 22-31 us on 739-740 us per token: 1,297-1,315
  tokens/s [estimate] against 1,350.6-1,353.6 with the record built but not sent, 513-519 today. All
  705,536 records of a run are delivered only if (a) `max_entries` covers the records between two
  switches (three launches = 49,152 at the census pace of one launch per 718 us and a 2 ms gap
  [computed]) and (b) the queue absorbs what the consumer cannot take during a run: the run produces
  about 28.7M records/s for 24.6 ms [computed at 1,300 tokens/s], so with a 19M/s consumer
  the queue must hold about 239,000 records, 3.8 MB [computed]: the default queue of 6,291,456 B
  (393,216 records in dense frames) does. Otherwise the remainder is counted, not lost silently.
- **A5, two streams through one shard.** Both streams' reservations are atomics on the same `W`
  (P14, P78): disjoint slots, each committed by its own writer: nothing torn, and no collision class
  exists (today 19.1% / 48.0% counted, or 27.9% lost and 1.2% torn without the busy word). The only
  drops are `FULL`, counted. Expected cost: the single-stream figures [estimate]; checked in T2.
- **A6, no silent class.**

  | class | outcome |
  |---|---|
  | thread index | not used anywhere: no class |
  | record size differs from `S` | `DROP_SIZE`, decided at patch time, counted per attempt |
  | buffer full between deliveries | `DROP_FULL_BURST` |
  | slow or absent consumer | `DROP_FULL_CONSUMER`; the oldest `Q` bytes stay queued |
  | reserved slot not committed in time | delivered `LATE`; at exit `LOST_PENDING_AT_EXIT` |
  | non-constant fd, unparsed block | `DROP_UNROUTED` |
  | no producer slot, or no buffers | `DROP_NORING` |
  | no device block at all | module unprobed, `PRODUCERS_REFUSED` (no attempts exist) |
  | too large a declaration | map creation fails with an error to the loader; nothing is halved |
  | process exits | exit delivery; `DROP_EXIT_QUEUE_FULL`, `LOST_PENDING_AT_EXIT`, state `EXITED` |
  | process killed | state `DIED`; one unknown term, declared (section 6.4) |
  | second consumer | `EBUSY` to the second |

- **A7, the consumer is the limit.** Delivered records per second = min(attempt rate,
  `max_entries / SYNC_GAP`, what the consumer frees). Parameters with defaults: `max_entries` (65,536),
  `Q` (rule of section 2.1), `SYNC_GAP` 2 ms, `BUSY` 20 ms, `IDLE` 200 ms, the poll's `max_records`
  and timeout. A cheaper write raises the attempt rate and changes only the dropped share. Idle
  consumer: `NP` headers and a futex wait; idle agent: two one-shot launches per 200 ms.
- **A8, memory.** Section 2.5: set by `max_entries`, `S`, `NSH`, `Q`, `NP`; the only hardware-sized
  parts are the 256 (SM, lane) counter words per reason and `NSH <= 8`.
- **A9, end of run.** Delivered: every record of the kernels an application synchronize waited for,
  once a delivery whose SWITCH was enqueued after that synchronize has run (P48, P50, then D0 before
  D2; `SYNCS_COVERED` says which synchronize that is), subject to the credit. In the default mode
  that delivery runs up to `SYNC_GAP` plus its own duration after the synchronize, so a process that
  exits at once depends on the exit delivery, which is best effort; `SYNCS_COVERED == SYNCS_AT_EXIT`
  and `EXIT_DELIVERY` tell the reader which case it got. With `BPFTIME_GPU_DELIVERY_AT_SYNC` the
  delivery runs inside the synchronize call (documented completeness) at 0.4-1.0 ms per synchronize
  [estimate]; on tg128's 9,749 synchronizations that is 4-10 s per item of about 14 s [computed], so
  it is an opt-in, not the default. Records of launches after the last synchronize: best effort only.

---

## 9. Positions on the eleven open axes

1. **Payload:** device memory, in the slot behind its commit stamp. Moved by the SCAN kernel into
   pinned staging and by the agent's `memcpy` into the producer queue. Registered host memory is not
   used for anything the GPU writes concurrently with a reader.
2. **Shard key:** none (one shard per producer) by default; (SM) if T2 says the one word costs too
   much. A1's burst is then known from the grid and needs no unevenness allowance; lane-0 records and
   every-thread records load the same word. Contention with 32 lanes at once: the proxy is 1.04 ns per
   lane for a shared counter against 0.58 ns for one counter per warp (C4 `ar32`, chunk 1 against
   384 and more), about 0.5 ns per accepted record, about 2% on A4 [estimate]; lane-0 records showed
   no dependence on the number of warps per counter (C4 `nosys`, 3.2-4.5 ns from 1 to 8,192). Keys with
   the lane or the warp slot are rejected for A1's memory (lane-0 records reach 8 of 256 and 384 of
   12,288 shards, `F/shardload.md` F.3) and for their permanent headroom.
3. **Reservation and commit:** per lane; `atom.acq_rel.gpu.add` on `W`, weak payload stores,
   `st.release.gpu` on the slot's stamp; argument in section 5. A reserved, uncommitted slot is skipped
   by the reader, keeps its buffer retired, is looked at again at every delivery, and is delivered
   late or counted at exit.
4. **Ring or switched buffers:** two buffers per shard switched by one exchange on the reservation
   word; no head or tail in device memory. A drop is detected by the writer (W1 or the overshoot at
   W2) and counted by a `red` on a sharded counter. A drop found at W1 burns nothing; an overshoot at
   W2 burns a position in a buffer that is already full, which the reader clamps away.
5. **Delivery:** triggered by application synchronizations (2 ms gap), timers (20 / 200 ms) and
   returning credit; never promised inside a launch. Budget `max_entries` records per delivery, gated
   by the consumer's credit. Effect on the application: section 8; latency: gap plus delivery time,
   typically 2-3 ms after a synchronize, up to the 20 ms timer without one [estimate].
6. **Policy when full:** keep the oldest, drop the new, in stage one for every map. Overwrite-oldest
   is a later option and would be the tool's choice by a map flag.
7. **Loss channel:** status keys on the stream map (reasons split) and in-band `LOSS` frames with
   cumulative counts; `lost_cb` in the later perf presentation.
8. **Ordering promise:** section 7.5.
9. **Consumer API:** status lookups (standard), batch poll (new symbol) and the old symbol as a shim
   in stage one; unmodified `perf_buffer` later. Not planned: `ring_buffer` (no loss channel), record
   pulls through `bpf()`.
10. **Record size:** fixed slots of `value_size`; a call of another size is a counted drop decided at
    patch time. Variable sizes later.
11. **Type:** a new declared type, 1534; 1527 unchanged.

---

## 10. Fit with bpftime

### 10.1 Files that change (line numbers at 004216068)

| file | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-156` | `BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 32` (1534) |
| `P/attach/nv_attach_impl/trampoline/gpu_recstream_layout.h` (new) | the only definition of the device block, staging, stamps and reasons, for host, device text and pass (the `gpu_devhash_layout.h` rule) |
| `P/runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.{hpp,cpp}` (new) | the shared object (header, producer slots, queues), status lookup, the poll, slot claims |
| `P/runtime/src/handler/map_handler.cpp` | one case per switch: `:100-107, 327-342, 673-688, 861-876, 1071-1086, 1161-1186` (attributes: key 4, value a multiple of 8 in 8..1024, sizes that fit the segment, else an error), `1647-1678, 1824-1835, 1918-1934, 1983-2014` |
| `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp` | a third registered kind (`registered_stream`) with its own module (entries `bpftime_recstream_switch`, `bpftime_recstream_scan`, sm_70 PTX string) and `stream_broken` flag; a third loop in `deliver_locked` (`:620-725`); the exit path (`:895-963`); staging allocation at registration |
| `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737` | `prepare_device_stream_blocks` beside the 1533 pre-pass: claim a producer slot, `cuMemAlloc`, zero, register; never under `map_binding_mutex` |
| `P/attach/nv_attach_impl/recstream/` (new, as `devhash/`) | `__bpftime_recstream_emit` built at sm_70 and shipped as text without a module header |
| `P/attach/nv_attach_impl/nv_thread_local_routing.{cpp,hpp}` | section 10.2 |
| `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055` | a descriptor list for 1534; the pass also runs when only a stream map exists |
| `P/attach/nv_attach_impl/trampoline/default_trampoline.cu:71-95, 529-537` and the regenerated `trampoline_ptx.h` | the type number; the counted refusal of 10.4 |
| `P/runtime/syscall-server/syscall_server_main.cpp:744-758`, `syscall-server.version:2`, `syscall_context.cpp:1751-1758`, `P/runtime/src/bpftime_shm.cpp:842-850`, `bpftime_shm_internal.cpp:1775-1794` | the new poll symbol and its chain; the old symbol dispatches on the map type |
| tests | routing tests on PTX text with ptxas; a device test module with a stall control between W2 and W4; child-process cases with a consumer process (new in the harness) |

### 10.2 Routing pass or trampoline

The routing pass, because the commit and the acquire forms are sm_70 text the trampoline source may
not contain (`P/CLAUDE.md:2487-2490`). New pass work (`F/delivery.md` e3):
1. accept helper id 25 (`nv_thread_local_routing.cpp:1324-1328`, `:1099`);
2. read the map from **param1** (the `p1` regex exists at `:1278-1279`): only a register whose single
   definition is a `mov` of a decimal that is the fd of a stream map; the zero register that `ctx` and
   `flags` share is never taken for it;
3. read the size from param4 (single-definition `mov`); compare with `S` at patch time;
4. keep param3's register as the record pointer (no stack-slot forwarding in stage one);
5. replace the plain block by `call (retval0), __bpftime_recstream_emit, (BASE, GEOM, ptr)` (the
   `devhash_call` form, `:822-837`) or, for a size mismatch or a producer without buffers, by the
   single `red` add and the constant result; insert the text once before the module's first function
   (`:1834-1853`);
6. a block that is not plain throws and the module stays unprobed, as today (`:745-759`).

### 10.3 `map_info` fields and when the block exists

`map_type` 1534, `value_size` = `S`, `max_entries`, `extra_buffer` = `BASE` (0 if this process has no
block), `max_thread_count` = `CAP | NSH << 32 | has_buffers << 40`. No further constant memory is
used (24,568 B remain, `R/step0-checks-20261115/README.md:115`). Routed code carries `BASE` and the
geometry as immediates, so the block is made in the pre-pass, before any CUDA link of that init
exists (the 1533 rule, `P/runtime/src/bpf_map/gpu/README.md:144-146`). If a process has a stream map
without a block, the pass refuses every module that holds a helper-25 call it cannot resolve to a
constant fd of a map *with* a block; so no patched module can reach a stream map with `BASE` 0.

### 10.4 The sm_61-legal fallback

The trampoline's `_bpf_helper_ext_0025` gets one branch before the 1527 test: for type 1534 with a
non-zero `extra_buffer` it does a generic `atom.add` of 1 on `C[UNROUTED][(smid & 7) << 5 | laneid]`
and returns -95; nothing else. A generic `atom.add.u64` is legal at sm_61 and is
`ATOM.E.ADD.64.STRONG.GPU` on this board (`R/step0-checks-20261115/README.md:98`): relaxed and `.gpu`
by default (P76, P77), morally strong with the scan's `ld.relaxed.gpu.global` of the same address
(P21; state spaces do not matter, P19). The fallback cannot write a record: the reuse chain needs the
writer's acquire and the commit needs a release, and the forms the trampoline may use (`membar.gl`,
volatile stores) give a release only under the `fence.sc` reading (`F/basis.md` step 3). So it is a
counted refusal by construction. It is reached only by a non-constant fd, which none of the seven
surveyed tools has.

### 10.5 Registers

Known: 32 / 255 / 56 / 32 registers for rms_norm / mul_mat_q / mul_mat_vec_q / RoPE-K with the model,
48 / 8 / 36 / 48 warps per SM (`R/map-model-proto-20261116/ptx/ptxas_check-final.txt:2-9`); the
register count of a kernel with a helper-25 probe is not recorded (`F/delivery.md` gap 4). The routed
call passes three 64-bit values where today's call passes five; the function body needs about 12-16
registers [estimate] and ptxas may inline it. mul_mat_q is at the limit either way. Checked before
building (T1).

---

## 11. Stage one against later

**Stage one (built first).**
- The stream map type 1534 with fixed slots, `NSH` 1 or 8 by geometry (default from T2), `NP` >= 1.
- The device function, the routing of constant-fd helper-25 calls, the counted trampoline refusal,
  negative errno results.
- The two delivery kernels, staging, the producer queue with credit-gated switching, the exit path.
- Status keys through `bpf_map_lookup_elem`; the batch poll; the old poll symbol as a shim.
- Tests: accounting identity with stalled writers, two streams, a second process time-slicing the
  GPU, a slow and an absent consumer, exit, kill, a second producer process.

**Later, each with what would trigger it.**
- The libbpf `perf_buffer` presentation of 7.4 (if T4 shows it carries A1-class rates).
- A stream bound to a standard-typed map (`PERF_EVENT_ARRAY` declared as CPU tools do, slot size from
  the call's constant size, budget from a default): needs a rule for geometry the declaration does not
  carry.
- Forwarding the record's words from the probe's stack stores into the call (the pass's `stack_slot`
  matcher), if W3's loads show in T2.
- Storing from the SCAN kernel straight into the queue in the CUDA-registered segment (saves the
  `memcpy`): rests on a reading (another process reads GPU-written pages after an API edge it did not
  take itself), so only as a checked performance path.
- A held bit inside `W`, so that writers choose the drop counter by reason themselves (exact split
  instead of the split by interval).
- Overwrite-oldest as a map flag; variable record sizes; a reservation per warp with a constructed
  mask; helper 130; a consumer-to-agent wake-up for lower latency.

**Out of scope.** Changing 1527; draining inside a launch; anything that samples or thins records in
the tool; multi-GPU; `cudaDeviceReset` or a destroyed context under the delivery (not handled, as for
1531, `R/map-model-proto-20261116/README.md:128, 261`).

---

## 12. Risks, and what would falsify the design

1. **The drop path costs more than the sum of its two measured parts.** Then A3 moves by 1.1% per
   0.01 ns. Falsifier: T2 above 0.10 ns per attempt on tg128 every thread.
2. **One shared reservation word costs much more on a real kernel than C4's empty-kernel proxies.**
   Then the default becomes (SM) shards and the total order is given up. Falsifier: T2's key rule.
3. **Commits are often not visible at the first scan.** Then buffers stay retired, switches are
   blocked and `DROP_FULL_PENDING` grows under load that the budget should have carried. Falsifier:
   in T2's stress run `BLOCKED_SWITCHES` above 1% of deliveries without an injected stall.
4. **Deliveries cost the application more than a fixed-size snapshot did.** Two launches and a
   megabyte-sized copy every 2 ms were never measured. Falsifier: T3 above 2% on tg128 at every tried
   budget and gap.
5. **Readings.** The driver's `cuStreamQuery` edge (D9) and the staging pointer (D5 against D6) are
   readings shared with 1531-1533; a document that contradicted either would affect all three maps.
6. **The overshoot bound of `W.count`** rests on a reading of P63 and on a hardware fact; it is watched
   at run time (raw count above 2^31 sets the fault state), not proven from the text.
7. **The reader kernels' concurrency with application kernels is not promised** (G1). If they run only
   between application kernels, latency and `DROP_FULL_BURST` grow; nothing becomes incorrect.
8. **Credit granularity.** A shard is held while the queue has less than one worst-case buffer free;
   with `Q` close to one buffer the stream stalls behind a consumer that is only a little slow. `Q`
   of at least four buffers is the stated minimum for the defaults.
9. **A killed process leaves an unknown term** (section 6.4). The design names it; it does not remove
   it. If the user needs exactness under kill, only the in-call delivery bounds it.
10. **Register pressure** could cost a kernel an occupancy step (T1).
11. **The kept records are a biased sample** (section 6.3); a tool that assumes uniform loss will be
    wrong. The alternative policy is a later stage.
12. **One consumer, one delivery thread per process.** A long stream delivery delays the same
    process's 1531 and 1533 deliveries (one stream, one mutex, `F/delivery.md` a4).

---

## 13. First checks, each with its decision rule (written before any run)

None was run for this document. T0 and T4 need no GPU; T1 needs only ptxas; T2, T3, T6 run on the GPU
without building bpftime (dump and override directories, `nv_attach_fatbin_record.cpp:110-140`, and
standalone harnesses as in step 0 and step 0b).

- **T0, records between two delivery opportunities (existing data, CPU only).** From the census
  databases (`W/llama/census/*-graph.sqlite`) and the synchronization hooks' counts: for pp512, p32 and
  tg128, the largest number of probed launches and records between two consecutive application
  synchronizations, and within any 2 ms and 20 ms window.
  *Rule:* A1's `max_entries` = 16,384 x (the largest number of RoPE-K launch starts between two
  delivery opportunities at a 2 ms gap, plus one); if that is above 4, lower the stream's `BUSY` timer
  to 5 ms and price it in T3. The same count for rms_norm sets A4's `max_entries`; if it is above
  131,072, A4 is reported as a counted-loss case at the default.
- **T1, forms and registers (ptxas only).** Compile the device function and the two kernels for sm_87;
  read the SASS; compile the four probed kernels with the routed call.
  *Rules:* (a) every form is accepted; if `atom.acq_rel.gpu.global.add` were refused, the writer adds
  one `ld.acquire.gpu` of `W` after W2 and checks that its epoch is still the reserved one, which is an
  acquire of the same release. (b) Whether W2 is aggregated per warp is recorded; it changes no
  decision. (c) Warps per SM stay 48 / 8 / 36 / 48; if a kernel loses a step, first try one pointer
  argument instead of three values, then report the kernel and the loss before anything is built.
- **T2, the writer path on real kernels (PTX override of the helper body; the block borrowed from a
  large 1531 map's device copy).** (i) Drop path alone (`CAP` = 0) on tg128, every thread and lane 0.
  (ii) Accepted path (index taken modulo `CAP`, no reader; a measurement variant only) on p32 every
  thread and pp512 lane 0, for one word, one word per SM, and one per (SM, lane) for reference.
  (iii) Correctness in a standalone harness: two streams, every lane, a spin between W2 and W4 on a
  fraction of lanes, a second process time-slicing the GPU, the two reader kernels every 0.5-2 ms,
  records carrying thread, sequence and a check word.
  *Rules:* drop path at most 0.06 ns per attempt: A3 stands as estimated; 0.06-0.10: A3 is reported
  at 8-13% below probe-alone [computed, with the accepted records of A3] and the stage proceeds; above 0.10: stop and take it to the
  user. Key: default `NSH` = 1 if one word costs at most 0.5 ns more per record than per-SM words on
  p32 every thread and at most 1.0 ns more on pp512 lane 0; otherwise `NSH` = 8, the order promise is
  per SM, and the RoPE-K per-launch raw run of `F/shardload.md` F.9 becomes required (rule: per-SM
  maximum per launch at most `CAP`). Accepted path above 8 ns per warp-leader record or 2 ns per
  every-thread record: report before building. Correctness: over at least 10^8 records, 0 torn, 0
  duplicated, 0 payloads of another epoch, `STAMP_MISMATCH` 0, the identity exact after a final
  quiescent delivery; one violation stops the design. Controls that must fail: relaxed commit with a
  relaxed scan; reopening without the quiet test. A relaxed W2 is not expected to fail measurably and
  stays `acq_rel` whatever it shows (measured agreement never upgrades a class).
- **T3, a delivery that moves records.** The two kernels, staging and the copy at `max_entries`
  16,384 / 65,536 / 262,144, 16-B and 56-B records, GPU idle and inside llama-bench pp512 and tg128
  (a preload shim as step 0 e3), gaps 1, 2 and 5 ms.
  *Rule:* the default is the largest budget that costs at most 2% on tg128 and 1% on pp512; if 65,536
  at 2 ms costs more, keep 65,536 and raise the gap to 5 ms; if one delivery of 65,536 records takes
  more than 2 ms, halve the default.
- **T4, the consumer (CPU only).** A producer thread writing the queue format; (a) the batch poll with
  a light callback, (b) the per-record shim, (c) the perf adapter with an unmodified libbpf
  `perf_buffer` consumer.
  *Rules:* if (a) is below 1.5 times (b), stage one ships only the old symbol and the status keys;
  the perf presentation is built later only if (c) sustains 1.74M records/s on one core; below that,
  requirement 5 stays at "status through `bpf()`, records through the bpftime poll".
- **T6, start-up facts.** The memory synchronization domain count (G9) and whether the staging host
  pointer equals its device pointer on this board.
  *Rules:* a count other than 1: stream maps are not routed (every call is `UNROUTED`); the pointer
  result only decides which reading step R4 names.

---

## 14. Decisions that are the user's

1. **New type 1534, or a changed 1527.** Position: new type; 1527 untouched; the old poll symbol
   serves both.
2. **Policy when full.** Position: keep oldest, drop new, with the bias of section 6.3 stated to tool
   authors; overwrite-oldest later, as a map flag.
3. **Loss channel.** Position: status keys on the stream map plus in-band loss frames; `lost_cb` only
   with the later perf presentation; the split of `DROP_FULL` by interval in stage one.
4. **Ordering promise.** Position: reservation order per (producer, shard), late commits flagged;
   one shard by default, which makes it one total order per process, if T2 allows.
5. **Consumer API.** Position: status lookups, a batch poll under a new symbol, the old symbol as a
   shim; `perf_buffer` later; no `ring_buffer`, no record pulls through `bpf()`. Whether requirement 5
   is accepted in the meaning of section 7.8.
6. **Return codes.** Negative errno (-28, -7, -95, -105) as the uapi says and 1533 does; this differs
   from 1527's 0-3, which tools that return or count the result will notice.
7. **Record size rule.** A call whose size differs from `value_size` is a counted drop; the examples
   whose value type is not the record (`kernelretsnoop.bpf.c`: a 1,024-B value for a 56-B record) must
   declare the record as the value when they move to the new type.
8. **Defaults:** `max_entries` 65,536, `Q` by the rule of 2.1, gap 2 ms, `NP` = 1 (a second process
   is then counted as `NORING`), in-call delivery off.
9. **Refusing a module** when a process has no device block for a stream map it would write to
   (unprobed module and a counted refusal) against leaving it probed with an uncounted class.
10. **The killed-process term:** accepted as declared, or bounded with in-call delivery at its price.
11. **Whether A3 at about 6-9% below probe-alone [estimate] is "near" enough** if T2 confirms the drop
    path, or whether a cheaper drop path must be found before stage one.
