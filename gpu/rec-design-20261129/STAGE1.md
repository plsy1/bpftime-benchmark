# Record stream (map type 1534): the stage one to build (2026-12-02)

User 12-01: the design is too complex; 12-02 ("写"): write the reduced stage one. This file is
what gets built first. It keeps the GPU side of the reviewed specification
(`designs/DESIGN-v2.md`, "SPEC" below) unchanged and cuts the CPU side to one producer process,
a queue of fixed-size entries and about twenty status words. Everything cut is listed in
section 9 with the condition that brings it back. Where this file is silent, SPEC applies; where
the two differ, this file wins for stage one.

Inputs since SPEC was written (`gpu/rec-cost-20261201`): one reservation word is never dearer
than eight (SPEC decision 18 settled: `NSH` = 1); passes of the reader held a 2 ms period inside
tg128's graph replays (SPEC check C4 (b): branch (i) holds) and cost 2.6-2.7% of tg throughput
moving 32,768 records per pass, 1.0-1.4% at 5 ms (C4 (a): above the 2% limit at 2 ms, within it at
5 ms, so the default period is 5 ms, section 6), measured with a stand-in for the writers; the writer's drop path costs
0.054-0.057 ns per attempt on `mul_mat_vec_q` every thread (as SPEC estimated) and a kept record
0.335 ns (34%), about half of it the two orderings.

## 1. What stage one is

- A tool declares type 1534 and calls `bpf_perf_event_output(NULL, &map, 0, &rec, sizeof(rec))`
  unchanged.
- **GPU side, from SPEC unchanged:** the reservation word (SPEC 2.3), the writer W0-W4, F1, F2
  (SPEC 3.2), the patch-time refusals (SPEC 3.1), the trampoline's counted refusal (SPEC 3.4),
  the slot and commit word (SPEC 2.4), the scan kernel (SPEC 4.4), the quiet test and the reuse
  rule (SPEC 4.5, "Reuse"), the memory-model argument (SPEC 5).
- **Reduced:** one shard; one producer process per map; the switch kernel's table has six rows
  instead of nine (section 4); a stalled slot holds its shard instead of the close, scan, reopen
  cycle; the queue holds fixed-size entries with one room rule; losses are reported in status
  words only; no in-call delivery; one consumer.
- **What does not change against SPEC's promises:** no silent loss (every attempt ends in one
  count); a record is taken at most once and never torn; storage is reused only when quiet;
  memory is bounded by the declaration, never by the grid; the tool reads only CPU-written memory.

## 2. Declaration and geometry

```c
struct { __uint(type, 1534); __uint(key_size, 4);
         __type(value, struct my_record);   /* S = value_size: largest record, multiple of 8, 8..1024 */
         __uint(max_entries, 32768);        /* records per buffer between two seals */
} events SEC(".maps");
```

| name | rule | 16-B records at the default |
|---|---|---|
| `S` | `value_size` | 16 |
| `SLOT` | 8 + `S` (commit word + payload) | 24 B |
| `E` = `CAP` | max(`max_entries`, `BPFTIME_GPU_REC_MIN_ENTRIES`, default 32,768), below 2^24, within the byte cap | 32,768 |
| `QE` | queue entries: 2 x `E` | 65,536 |
| byte cap | `BPFTIME_GPU_REC_MAX_MB`, default 64: device buffers 2 `E` `SLOT` + staging `E` `SLOT` + queue `QE` `SLOT` | |

Computed by the syscall server at map creation from the declaration alone (no CUDA call). A
declaration above the cap fails with E2BIG; a floor that does not fit is lowered and reported in
GEOMETRY. `map_extra` is not read in stage one. Memory [computed]:

```
device  = 128 + 384 + 16,384 + 2 E SLOT          header, reservation word, reader state, counters, two buffers
staging = 704 + E SLOT                           pinned (section 5)
shared  = 4,096 + 4,096 + QE SLOT                map header, producer header, queue
```

At the default with 16-B records: 1,589,760 + 787,136 + 1,581,056 = 3,957,952 B = **3.77 MiB**
(SPEC's 3.78 MiB is 8,192 B more: its byte-framed queue adds 8,192 B to the same `2 E SLOT`).

## 3. Writer path (SPEC 3.1-3.4, with `NSH` = 1)

- The routing pass turns a helper-25 call block whose map and size are constants into
  `call (ret), __bpftime_recstream_emit, (base, geom, ptr)`; the device text sits before the
  module's first function (SPEC 3.1).
- Patch-time order: the size (0, above `S` or not a multiple of 8: one `red` in counter row
  SIZE, -E2BIG); where the record lies (not an 8-aligned `%SP` frame slot: row ALIGN, -EFAULT);
  whether this process has buffers (no: row NORING, -ENOBUFS). A block the pass cannot route goes
  to the trampoline: row UNROUTED, -EOPNOTSUPP (SPEC 3.4, inside the existing non-1527 branch).
- W0-W4, F1, F2 exactly as SPEC 3.2, with `s` = 0 (one word at `base + 128`). Returns as SPEC
  3.3.
- Refused map (no device block in this process, section 7): the pass throws for every module
  that calls helper 25 on it or on a map it cannot read as a constant (SPEC 3.1, "a refused map"),
  and the pre-pass writes PRODUCERS_REFUSED.

## 4. Reader: two kernels per pass, six rows

The agent's delivery thread, its own non-blocking stream, relaxed capture mode, never a
synchronize; waits by stream query every 50 us (SPEC 4.1). A pass = the switch kernel, the scan
kernel when the pass has `grant`, `late_ok` or `final` set (the CPU enqueues both before the
switch kernel has chosen a row; SPEC 4.2), a query, then the CPU's consume step. **One pass in flight**:
nothing is enqueued on the delivery stream behind an unfinished pass, and staging is read once
(SPEC 4.2 PS0). Any launch or query error: READER_STATE (status word 25) = failed, no further pass, writers keep
counting on the device (SPEC 4.2 PS4 without the retry and the owed job). READER_STATE is sticky
and separate from STATE.

Reader state (one shard): `open`, `closed`, `state[b]` (FREE / ACTIVE / RETIRED), `lap[b]`,
`n[b]`, `done[b]`, `epoch`, `ep[b]`, the job words `job_pass`, `job_kind` (NONE / FIRST /
RESCAN), `job_buf`, and the cumulative counts `reserved`, `over`, `closed_cur`, `seals`, `taken`.
Every access strong, 64-bit, `.gpu` (SPEC 2.4; the store of 0 into `done` must be a strong
store, SPEC 5.2).

**Switch kernel** (one thread for the shard; 64 more threads sum the counter rows into staging):

1. Quiet test: each RETIRED buffer b with `done[b] == n[b]` becomes FREE.
2. A = `open`, O = the other; `c` = COUNT(peek of the word); "O pending" = `state[O]` is
   RETIRED. Every seal and close is one `atom.acq_rel.gpu.global.exch.b64`; the exchange's old
   value is the authority for every count. The first matching row:

| row | word | condition | action on the word | job | bookkeeping |
|---|---|---|---|---|---|
| X | open | `final` | close: CLOSED, COUNT 0 | FIRST(A) if `n[A]` > 0 | `n[A]` = min(COUNT(old), CAP); `reserved` += `n[A]`; the rest -> `over`; A RETIRED, `done[A]` = 0; `seals`++; `closed` = 1 |
| S | open | O FREE, `c` > 0, `grant` | switch: open, BUF = O, LAP = (`lap[O]` + 1) & 15, COUNT 0 | FIRST(A) | `n[A]` = min(COUNT(old), CAP); `reserved` += `n[A]`; the rest -> `over`; A RETIRED, `done[A]` = 0; `seals`++; then the offer of O: `lap[O]`++, O ACTIVE, `open` = O, `epoch`++, `ep[O]` = `epoch`. `closed` stays 0 (SPEC row S) |
| E | open | `c` = 0 | none | RESCAN(O) if O pending and `late_ok` | none |
| H | open | O FREE, no `grant` (`c` > 0) | CLAMP | NONE | CLAMP success: `c` - CAP -> `over`; HELD_PASSES++ (agent) |
| B | open | O pending (`c` > 0) | CLAMP | RESCAN(O) if `late_ok` | CLAMP success: `c` - CAP -> `over` |
| C | closed | always | `c` > 0: harvest (exchange to CLOSED, COUNT 0) | RESCAN of a pending buffer if `late_ok` (both pending: the one other than `job_buf`) | harvest: COUNT(old) -> `closed_cur` |

   CLAMP (rows H, B), when `c` > CAP: `atom.relaxed.gpu.global.cas.b64` of the peeked word to the
   same word with COUNT = CAP; success books `c` - CAP, failure leaves it for the next pass (SPEC
   4.3). The word is closed only at exit (row X) and never reopened.
3. Publish: `job_pass` = this pass, `job_kind` and `job_buf` as the row says; the staging header
   (pass, row, job, the job buffer's `lap` and `ep`, `n` and `done` of both buffers after the
   row: a buffer sealed in this pass shows its new `n` and `done` 0, the other one the values
   read in the quiet test, which the room rule's `reserve` needs; `left` = the COUNT the row
   left in an open word; the cumulative counts). The fault counts copied into staging are those
   of earlier passes' scans (this pass's scan runs after the switch kernel); the exit's last
   counting pass reads them all.

**Scan kernel**: SPEC 4.4 unchanged (acquire the commit word; this lap's and this slot's: copy
the record words, take with `atom.relaxed.gpu.global.cas.b64` to 0, `red` on `done[b]` and
`taken`; 0: skip, never wait; another lap: CHAIN_FAULT; anything else: TAG_MISMATCH; a failed
take: TAKE_FAULT; all three must stay 0). A job runs only if `job_pass` equals the kernel's pass.

**A slot that is not committed yet** (its writer stalled between W2 and W4) keeps its buffer
RETIRED; the shard runs on the other buffer until that one is full, then row B holds it: every
further attempt is refused at the hint and counted DROP_FULL, and the pending buffer is rescanned
(4.5's back-off: 2 ms, doubling while a rescan takes nothing, up to 200 ms). When the slot is
taken the buffer is FREE and the next granted pass switches. **A lane that never commits holds
its shard for the life of the process**: everything after it is counted DROP_FULL, nothing is
lost uncounted, nothing is reclaimed (SPEC decision 9, option (b), which SPEC called "hold
instead of closing"). SPEC's close, scan, reopen cycle (rows B1, B2, O1, O2) would keep half the
records flowing in that case; it is the first thing section 9 brings back.

## 5. Hand-over and the queue

- **Staging**: pinned host memory written by the scan kernel and read by the agent after a
  successful query, if `cuMemAllocHost`'s host pointer equals `cuMemHostGetDevicePointer`'s
  result on this board (checked once at registration; SPEC 4.6). If they differ the map is
  refused in that process (PRODUCERS_REFUSED, reason "staging"); SPEC's device-staging variant
  is section 9. Check C2 reads the board fact before any code is written.
- **The queue**: in the shared segment, `QE` entries of `SLOT` bytes, single producer (the
  owning agent) and single consumer, positions `prod_pos` and `cons_pos` in entries on separate
  cache lines. An entry is one header word and `S` payload bytes:

```
header word: epoch (low 31 bits) << 33 | LATE << 32 | (words - 1) << 24 | slot index (24 bits)
             (words = record bytes / 8, 1..128, so words - 1 fits bits 31-24; bit 63-33 the epoch)
payload:     the record's 8 * words bytes, the rest of S zeroed
```

- **The one room rule.** `reserve` = the slots still on the device in RETIRED buffers: per
  buffer `n[b]` from the last staging header less the tags the agent has copied from that lap
  (the same quantity is PENDING, section 8). A pass grants the seal (`grant`) only if
  `QE - (prod_pos - cons_pos) - reserve >= CAP`; it sets `late_ok` when a buffer is pending and
  due for a rescan (the back-off of section 4; its records are inside `reserve` already). So every record a pass takes has an entry
  [inferred: only the consumer frees entries, and `reserve` counts every record the device may
  still hand over]; DROP_NO_ROOM counts a violation and must stay 0. A slow or absent consumer
  holds the shard (row H): attempts are refused on the device and counted DROP_FULL, and
  HELD_PASSES grows. (Outside exit the invariant `QE - used - reserve >= 0` holds: it starts at
  2 `E`; a grant needs `CAP` and adds at most `CAP`; a rescan moves records from `reserve` to
  `used`; only the consumer changes `cons_pos`.)
- **Consume** (PS5): walk the tags of the job's slots in index order and copy each taken record
  into the next entry; compare the header's cumulative `taken` with the agent's own count of tags
  copied up to the previous pass and keep the largest difference in UNACCOUNTED_MAX (must be 0;
  SPEC 6.2, the self-check of the hand-over); one release store of `prod_pos` per pass; then the status words; then the
  release increment of DELIVERIES; wake a waiting consumer (SPEC 4.2 PS5, without frames, PAD or
  splits).

## 6. When passes run

| trigger | default |
|---|---|
| an application synchronize no pass has covered (the five hooked calls) | at most one pass per record-timer period (5 ms; SPEC's separate 2 ms gap would let synchronize-triggered passes exceed the period C4 accepted) |
| record timer: while the last pass moved records, for 20 ms after the last that did, or while a pending buffer is due for a rescan | **5 ms** (`BPFTIME_GPU_REC_PERIOD_MS`): SPEC C4 (a)'s rule, written before the measurement, sends a 2 ms period whose cost is clearly above 2% on tg128 to the shortest tested period within the limits; measured 2.62 / 2.73% at 2 ms and 1.43 / 0.99% at 5 ms (`rec-cost-20261201` section 4), so 5 ms, a budget of 6.5M records/s at `E` = 32,768. 2 ms is decision 7 |
| otherwise | 20 ms while counters change, 200 ms when idle |
| guard | no pass earlier than 4 times the previous pass's own CPU work |
| exit (`atexit`, best effort) | closing passes: row X (its FIRST job is issued without a grant), then row C with `late_ok` until a round of rescans takes nothing or the exit deadline less 0.2 s ends; then, in the last 0.2 s, one switch-kernel-only pass that sums the counters (SPEC 6.4 (2)-(4)). The records of row X's job are enqueued only up to `QE - used - reserve`, so the older pending buffer keeps its entries (keep the oldest); the rest, and any record the exit passes take that finds no entry, are counted DROP_EXIT_QUEUE_FULL; slots still pending after them, LOST_PENDING_AT_EXIT. EXIT_DELIVERY (status word 24) = 1 only when that counting pass was consumed |

No pass inside the application's synchronize call in stage one (SPEC's in-call mode is section 9).
A pass whose room test fails for the seal still runs for the counters at the 20 / 200 ms cadence,
not every 2 ms (SPEC 4.1, the row added in v3).

## 7. Producers and processes

- **One producer per map.** The first application process that registers the map claims it
  (`OWNER_PID`, compare-and-swap 0 -> pid in the map header) and gets the device block, staging and
  the queue. A later process while the claim is held gets a **counters-only block** (16,896 B:
  header, one closed word, reader state, counters; SPEC 2.2): its routed calls count NORING, and
  its delivery thread adds its counter sums to map-level words (CPU atomic adds; SPEC 2.5).
- **Release only at the owner's exit.** The owner's exit handler, in the owning process only
  (not in a fork child: the `owned_here()` guard of the existing code), ends with STATE = EXITED,
  the last `epoch` stored in the producer header, and a compare-and-swap of `OWNER_PID` from its
  own pid to 0, so the next process can claim the map. A process whose claim succeeded but that
  is then refused (staging pointers differ, allocation fails) gives the claim back the same way.
  A killed owner leaves `OWNER_PID` set: later processes get counters-only blocks until the map is
  created again (taking over a dead owner's slot is SPEC 6.4, section 9).
- **A new owner after a clean exit** seeds its device `epoch` from the producer header (the last
  epoch + 1), so the order key keeps rising across owners and entries the consumer has not read
  yet stay in order; it **adds** to the cumulative status words and starts the gauges (OPEN,
  PENDING) at 0, so ENQUEUED = CONSUMED + entries in the queue still holds.
- **Seeing a dead owner.** The lookup of STATE, whenever `OWNER_PID` is non-zero, probes it with
  `kill(pid, 0)` (EPERM counts as alive), then loads STATE and `OWNER_PID` again and returns DIED
  only if they are still LIVE and the same pid. Pid reuse can hide a death, and a pid from another
  pid namespace means nothing (stated, not handled; SPEC uses 1533's `holder_alive()` for this,
  section 9).
- **No device block at all** (allocation failed): PRODUCERS_REFUSED, and no probe of that fatbin
  runs (SPEC 6.5).
- One consumer per map: the batch poll takes a consumer claim (compare-and-swap of its pid);
  a second consumer gets EBUSY, unless `kill(pid, 0)` says the holder is gone, in which case it
  takes the claim over by compare-and-swap. A consumer releases its claim when it closes the map.

## 8. Accounting and the CPU view

Every attempt performs exactly one atomic count: the reservation word or one counter row.

```
per producer:  ATTEMPTS = RESERVED + OPEN + DROP_FULL + DROP_CLOSED + DROP_SIZE + DROP_ALIGN + DROP_UNROUTED
               DROP_FULL = over (overshoot booked at seals and CLAMPs) + the FULL counter row
               DROP_CLOSED = closed_cur (harvests) + the CLOSED counter row
               RESERVED  = ENQUEUED + PENDING + IN_FLIGHT + DROP_NO_ROOM + DROP_EXIT_QUEUE_FULL
                           + LOST_PENDING_AT_EXIT
               ENQUEUED  = CONSUMED + entries still in the queue
map level:     ATTEMPTS_NORING = DROP_NORING + NORING_SIZE + NORING_ALIGN + NORING_UNROUTED
               (the counter rows of counters-only blocks, added by their delivery threads)
```

- Exact at a quiet pass (no attempt counted since the pass's switch kernel) and after a
  completed exit delivery (EXIT_DELIVERY = 1). OPEN and PENDING are gauges; IN_FLIGHT has no
  status word: the words are written when a pass is consumed, so in a published set it is 0; it
  is non-zero only after a failed reader (READER_STATE), bounded by 2 `CAP` records. Not
  counted, declared: a killed owner's attempts since its last consumed pass (records on the
  device at most 2 `CAP`, refusals unbounded), attempts after the exit's counting pass, a reader
  that failed, and the attempts a killed counters-only process made since its last pass (its
  start and exit are not recorded: SPEC's NORING_STARTED / NORING_EXITED are section 9).
- **Status words**, read with `bpf_map_lookup_elem(fd, &key, value)` on key `0x40000000 + w`
  (keys below that reserved; the first 8 bytes of a value-sized buffer, zeros after; SPEC 7.2):

| w | word | w | word |
|---:|---|---:|---|
| 0 | DELIVERIES | 11 | DROP_CLOSED |
| 1 | STATE (0 none, 1 live, 2 exited, 3 died) | 12 | DROP_SIZE |
| 2 | OWNER_PID | 13 | DROP_ALIGN |
| 3 | SYNCS_COVERED | 14 | DROP_UNROUTED |
| 4 | ATTEMPTS | 15 | DROP_NO_ROOM (must be 0) |
| 5 | RESERVED | 16 | LOST_PENDING_AT_EXIT |
| 6 | ENQUEUED | 17 | FAULTS: TAKE_FAULT + CHAIN_FAULT + TAG_MISMATCH (must be 0) |
| 7 | CONSUMED | 18 | HELD_PASSES |
| 8 | OPEN (gauge) | 19 | GEOMETRY (`S`, `E`, packed) |
| 9 | PENDING (gauge) | 20 | DROP_EXIT_QUEUE_FULL |
| 10 | DROP_FULL | 21 | UNACCOUNTED_MAX (must be 0) |
| 22 | map level: DROP_NORING | 23 | map level: NORING_SIZE, NORING_ALIGN, NORING_UNROUTED (three words: 23, 26, 27) |
| 24 | EXIT_DELIVERY | 25 | READER_STATE (0 running, 1 failed launch, 2 failed query; sticky) |
| 28 | map level: PRODUCERS_REFUSED | | |

  The words are written once per consumed pass; a set read during that write may mix two passes
  (a SEQ word for consistent reads is section 9).
- **SYNCS_COVERED** (end-of-run completeness): the synchronize count read before a pass's
  enqueue, stored only when that pass was complete: it sealed a non-empty open buffer (or found
  it idle) and took every slot it reserved, and no buffer is pending (SPEC 4.2 PS6 without the
  stuck-slot exception). With a slot that never commits it stops moving, and the status words
  show why (PENDING above 0).
- **Batch poll**, a new exported symbol:

```c
struct bpftime_gpu_stream_batch {
    uint64_t epoch;        /* the lap's epoch (low 32 bits as in the entries) */
    uint32_t first_idx;    /* slot index of the first record */
    uint32_t count;        /* records in this batch: consecutive entries of one epoch, one size, one LATE flag */
    uint32_t rec_bytes;    /* 8 * words */
    uint32_t flags;        /* 1 LATE */
    const void *data;      /* count records, SLOT bytes apart, first 8 bytes of each the header word */
};
int bpftime_syscall_server__poll_gpu_stream(int mapfd, void *ctx,
        int (*fn)(void *ctx, const struct bpftime_gpu_stream_batch *b),
        uint64_t max_records, int timeout_ms);   /* records handed over; -1 with EBUSY / EINVAL */
```

  It releases `cons_pos` after each callback; with nothing to read and `timeout_ms` > 0 it waits on
  the segment's futex. An idle poll reads one producer header, whatever the grid.
- **The old symbol** `bpftime_syscall_server__poll_gpu_ringbuf_map` accepts a 1534 map and calls
  `fn(record, rec_bytes, ctx)` once per record; it carries no loss, which a loader reads from the
  status words (SPEC 7.3).
- **Ordering**: within the map, by (epoch, slot index), LATE records flagged; nothing per GPU
  thread (with one shard this is the reservation order of the whole producer).

## 9. Cut from stage one, and what brings each back

| cut | SPEC | brings it back |
|---|---|---|
| eight shards | decision 18, 2.1 | a workload where one word measures dearer than eight (C5's rule) |
| several producer processes with their own queues; taking over a dead owner's slot; generations, folds, open-file-description claims | 2.5, 6.4, decision 10 | a tool run against more than one application process at a time, or a restart after a kill |
| close, scan, reopen cycle (rows B1, B2, O1, O2) and the `hold` counter | 4.3, 4.5 | a stalled slot seen in the field (PENDING staying above 0; row B does not raise HELD_PASSES) |
| owed FIRST job and launch retry (row R) | 4.2 PS4, 4.3 | launch errors seen in the field |
| stuck-slot classification by context synchronizes | 4.5 | SYNCS_COVERED needed while a slot never commits |
| byte-framed queue (DENSE, SPARSE, LOSS, STATE, PAD, CONT frames) and room rules 2-7 | 2.4, 4.2 | variable-size records or in-band loss records needed by a consumer |
| reason split of DROP_FULL (burst, consumer, pending) and `overshoot_after` | 6.2, 2.4 | a tool that needs to know why records were dropped |
| SEQ word for consistent reads | 6.2, 7.2 | a loader that needs the identity exact while the producer runs |
| in-call delivery | 4.2 | a tool that needs completeness at each synchronize |
| NORING_STARTED / NORING_EXITED, EXIT_QUIET | 2.5, 6.4, decisions 10 (i), 12 (a) | a counters-only process or the after-exit class that must be seen |
| device-staging variant | 4.6 | C2 finding the pinned pointers unequal |
| unpatched-fatbin listener (FATBINS_UNPATCHED) | 6.5 | a patching failure seen that only a log line reports |
| inline drop path, 4-byte-load emit function, perf_buffer adapter, companion status array | 11.2 | as SPEC 11.2 |

## 10. Decisions for the user

**Decided 12-02 (user: "按推荐来"): every item below as recommended, the record timer at 5 ms.**

The others take SPEC's recommended option, except where this file cuts the item (section 9): SPEC
decisions 4 (b), 10 (i), 12 (a) and 21 are not in stage one, and the byte cap counts staging once
(SPEC decision 2 counts it twice for the device-staging variant, which stage one refuses).

1. **A new type 1534; the current record ring (1527) stays unchanged** as the measured baseline
   (SPEC decision 1, recommended).
2. **Keep the oldest when full**: the first `CAP` reservations after each seal are kept, the rest
   counted (SPEC decision 3).
3. **One producer process per map**, released on a clean exit only (section 7; this file).
4. **Consumer API**: status words through `bpf()`, the batch poll, the old symbol as a per-record
   shim; no libbpf `ring_buffer` or `perf_buffer` in stage one (SPEC decision 6).
5. **A stalled slot holds its shard** (section 4; SPEC decision 9 option (b)), until the cycle of
   section 9 is brought back.
6. **The reuse chain's two composed links are accepted** as compositions of documented clauses
   (the memory-model review read both as literal), knowing that the payload half has no run-time
   check (SPEC decision 15 (a)).
7. **The record timer's period: 5 ms** (by SPEC C4 (a)'s rule; 1.0-1.4% of tg throughput and 6.5M
   records/s at the default `E`) **or 2 ms** (2.6-2.7% and 16.4M records/s).

## 11. Build order and checks

Before code (C2 and C3 done 12-02, results in `c2/` and `c3s1/` beside this file):
- **C2 passed**: synchronization domains 1; `cuMemAllocHost`'s host pointer equals its device
  pointer (4 KiB to 16 MiB), so staging is pinned host memory; the seal, the acquire load, the take
  and the release commit assemble to the expected strong forms (`c2/README.md`).
- **C3 passed**: `c3s1/s1mc.py`, an explicit-state model of this file's sections 3-8 written for
  it; 18 configurations (up to 4 writers, 2 records per slot, CAP 1 and 2, stale hints, exit,
  reader failure, absent consumer, a queue as small as CAP) with no violation, largest
  2,844,196 states; every row X, S, E, H, B, C fires; every state with its writers finished can
  drain; six controls (no quiet test, row S setting `closed`, CLAMP without compare, the seal as
  read then write, grant without room, a pass before the last was consumed) each fail
  (`c3s1/README.md`, `s1-output.txt`, `s1-coverage.txt`).

The plan as written before them:
- **C1** (the links): accepted by the review; recorded by decision 6.
- **C2** (no timing): ptxas accepts `atom.acq_rel.gpu.global.exch.b64` for sm_87 (the reader shim
  of `rec-cost-20261201` already ran it); the board fact of section 5 (pinned host pointer against
  device pointer); the synchronization domain count is 1.
- **C3** (CPU, the state model): rerun `c3/` with this file's table (rows X, S, E, H, B, C; no
  row R, no close cycle; the one room rule). Zero counterexamples is the condition to build.

Then, in the order of the hash map round:
1. Layout header (`gpu_recstream_layout.h`) and its test.
2. The device functions (`__bpftime_recstream_emit`, `__bpftime_recstream_count`) with fault
   variants in child processes.
3. The two reader kernels with multi-pass child tests (a stall between W2 and W4, a lane that never
   commits, two streams).
4. The map object in the shared segment: geometry, status words, the queue, the polls, the claims;
   a consuming child process.
5. The delivery thread's third kind: one pass in flight, the room rule, the triggers, the exit
   passes.
6. Routing of helper 25 (map in param1, size in param4, the record's frame slot) with ptxas on
   real modules; the trampoline's counted refusal.
7. End to end with `pt_rec` on llama.cpp: every attempt in exactly one status-word term; then the
   five-map cost round with the real record stream.

Each step has its tests and mutation checks before the next starts, as in the hash map round.
