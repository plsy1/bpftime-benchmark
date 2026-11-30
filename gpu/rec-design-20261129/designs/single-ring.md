# One reused ring per process, with a claim word in every slot

Design for the record-stream part of the GPU map model (`../BRIEF.md`, 2026-11-29). Design only:
nothing was built, nothing was run on the GPU, no git ref was touched.

Starting point given to this designer: the fewest rings (one per process, or one per SM), a
reservation cursor, per-slot sequence or commit words, a consumer position, continuous reuse.

Paths: `R` = `/home/jetson/src/results/gpu`; `P` = `/home/jetson/src/bpftime-proto-70f7` (tip
004216068); `F` = `/home/jetson/src/bpftime-gpu-work/proto/recdesign/facts`. Quote numbers `P1..P91`,
`G1..G18`, `D1..D9` are those of `F/basis.md` section 1. Tags: [estimate] = my figure from cited parts,
never measured as a whole; [computed] = arithmetic on cited figures; [inferred] = my derivation from
quoted text; [reading] = supported by the text but not stated in so many words.

Terms used below (all plain): *attempt* = one helper-25 call. *Cursor* = the ring's one reservation
counter. *Position* = a value the cursor handed out. *Slot word* = the first 8 bytes of a slot, which
say whether the slot is free, claimed or committed. *Gate* = two loads before the reservation that turn
an attempt on a full ring into a counted drop without touching the cursor. *Claim* = the
compare-and-swap that takes a free slot. *Scan* = the agent's delivery kernel. *Staging* = pinned host
memory the scan writes. *Queue* = a CPU-written record queue in the shared segment, read by the tool.

---

## 1. Summary

**Verdict on the starting point.** A continuously reused ring can be built on documented guarantees,
but not in the form the starting point names. Three parts of that form fail and are replaced:

1. *Head and tail consulted by writers* fails: reuse of a slot needs the chain "old writer's release ->
   reader's acquire -> reader's release -> new writer's acquire" (`F/basis.md` step 2), and a writer
   whose only shared operation is the cursor add acquires nothing. It is replaced by **one word per
   slot that the writer must take with an acquire compare-and-swap** and that the reader frees with a
   release store. That word is the consumer position, at slot granularity. No head exists on the device.
2. *A load-only check of a per-slot sequence* (Vyukov's form) fails here: a reader that never waits must
   be able to pass a reserved slot, and then two writers of different laps can both find the slot
   "theirs" unless the claim is a read-modify-write (section 5.4). So each record pays a second atomic.
3. *The cursor as the drop counter* (fetch-add on every attempt) fails at A3: 24,510,464 attempts per
   token at about 1.0 ns each on one word is 24.5 ms on a 21.3 ms token, 21.8 tokens/s against 46.7-47.0
   [computed; one word 0.99-1.00 ns per add, `F/basis.md` 4.1]. It is replaced by the **gate** (two
   strong loads) and **drop counters in (SM, lane) shards**. The ring stays one; the counters do not.

**What survives.** One ring per process and map: one cursor (`atom.add`, result used), `C` slots of
`8 + value_size` bytes, reused slot by slot. The burst a ring must hold is known from the grid (A1:
16,384 slots, no headroom factor), no slot is idle, and the cursor gives every record a process-wide
reservation number, so the consumer gets a total order that shards cannot give.

**What it costs.** Per delivered record: one atomic on a word shared by the whole GPU, one claim
compare-and-swap, the payload stores, one release store. Against a reservation in (SM, lane) shards the
shared word costs up to 0.94 ns more per delivered every-thread record [computed: 0.99-1.00 against
0.057-0.065 ns, `red`, empty kernels, `R/map-model-proto-20261116/README.md:196-203`], nothing if ptxas
merges a warp's 32 adds into one (its choice, `F/basis.md` section 6 item 14). A value-returning
`atom.global.add` on a contended word was never timed on a real kernel (`F/basis.md` section 7), so
check 1 of section 13 decides between one ring and one ring per SM (same protocol, 8 cursors).

**Paths.**
- Writer (routed helper 25): gate (2 loads) -> cursor `atom.add` -> claim (`atom.acquire.cas` of the
  slot word, 0 -> claimed) -> payload in 8-byte words -> commit (`st.release` of the slot word).
  Failures: gate closed, claim failed, size refused, unrouted call, no ring; each is one `red.add` into
  its own shard row.
- Reader (agent delivery thread, its own stream): one scan kernel per delivery visits every slot,
  `ld.acquire` of the slot word, copies committed slots to staging, frees them with `st.release`; claimed
  and free slots are left alone. The agent then appends the records to the queue and stops scanning
  while the queue is full, so a slow or absent consumer turns into gate drops on the device.
- Accounting: attempts = gate + claim-failed + size + unrouted + no-ring + delivered + pending; every
  term is an atomic counter the reader sees; pending is 0 at a covered synchronize with a drained
  consumer. Not counted, only visible as a state: attempts after the last delivery of a killed process.
- CPU view: today's poll symbol works on the new type; a second symbol adds the reservation number, the
  process and loss counts; status words through `bpf_map_lookup_elem`. Standard libbpf consumers are a
  later stage (a feeder at 2.5-6.1M records/s, `F/consumers.md` 1.7).

Expected: A1 zero drops in 3.01 MiB (1.51 MiB only if a delivery falls between every two launches,
which is not established: check 4); A2 about 39-43 tokens/s (today 9.7); A3 about 41-44 (today
0.80-0.84); A4 about 1,280-1,330 (today 513-519); all [estimate].

---

## 2. Layout

Geometry from the map declaration (new type, section 9 axis 11): `value_size` = largest record,
`max_entries` = slots per process. `s` = `value_size` rounded up to 8; `m = s / 8` payload words;
`C` = `max_entries` rounded up to a power of two (minimum 256); `stride = 8 + s`. All offsets live in
one shared header, `gpu_recring_layout.h` (the pattern of `gpu_devhash_layout.h`, `F/delivery.md` c5).

### 2.1 Device block (one `cuMemAlloc` per map and process, zeroed before its address is published)

| offset | size | word | written by | read by |
|---|---:|---|---|---|
| 0 | 8 | **cursor**: number of positions handed out | writers, `atom.add` only | gate and scan, `ld.relaxed.gpu` |
| 8 | 120 | zero (keeps the cursor alone) | nobody | nobody |
| 128 | 5 x 256 x 8 = 10,240 | **drop counters**, row `r` at `128 + 2048 r`, shard `(%smid & 7) << 5 \| %laneid`; rows: 0 gate, 1 claim failed, 2 size, 3 unrouted, 4 no ring | `red.add` (row 3: the trampoline's generic `atom.add`) | scan, `ld.relaxed.gpu`, summed |
| 10,368 | `C x stride` | **slots**; slot `i` at `10,368 + i x stride`: word 0 = slot word, words 1..m = payload | see below | see below |

Slot word (64 bits; every access strong, 64-bit, `.gpu`, through the one device address):

| value | meaning | written by |
|---|---|---|
| `0` | free | the zero fill; the scan (`st.release`) |
| `(pos << 10) \| 1` | claimed by the writer of position `pos`, payload not complete | the writer's claim (`atom.acquire.cas` from 0) |
| `(pos << 10) \| (n << 2) \| 2` | committed, `n` payload words (1..255) | the same writer (`st.release`) |
| tag 3 | reserved (reader's claim in the later overwrite mode, section 11) | |

`pos` is the position modulo 2^54 (the shift drops the top 10 bits). A slot word other than 0 is unique
to one position, because positions are unique (section 5.1).

Device bytes: `10,368 + C (8 + s)`. Shards are `pow2(SM count) x 32`, 256 on the Orin, as 1531
(`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp:1400-1415`).

### 2.2 Staging (pinned host memory, `cuMemAllocHost`, one per map and process, sized at registration)

128 B header (the scan's copy of the cursor, the five counter sums) + `C x stride`: entry `i` = the slot
word the scan read for slot `i`, then the payload it copied if that word was committed. Written only by
the scan kernel through the device pointer, read by the agent thread through the host pointer after the
scan completed (the existing pattern, `F/delivery.md` b3).

### 2.3 Shared segment (per map: a directory; per process slot: status and a queue)

- Directory: `NPROC` process slots (default 4), each `{owner pid, state}`; a slot is claimed by
  compare-and-swap on the pid with a liveness test, as 1531's OWNER_PID
  (`nv_gpu_model_maps.cpp:1381-1399`), but one slot per process, not one owner per map.
- Status: 64 words per process slot (section 6.3), written by that process's agent, DELIVERIES last
  with a release increment (as `nv_gpu_model_maps.cpp:689-709`).
- Queue: `q_head` (consumer writes, release), `q_tail` (agent writes, release) on separate 64-B lines,
  then `Q` bytes of entries `{header word, n payload words}` (`8 + 8 n` bytes); the header word is the
  slot word as the scan read it (position modulo 2^54, length, tag 2); tag 3 = a batch marker of 8
  words carrying the batch's 64-bit base position and the cumulative counters (section 7.2), from which
  the poll rebuilds each record's 64-bit number. An entry never wraps (a pad entry fills the end, as
  `P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:352-373`). Default `Q = 2 x C x stride`.

### 2.4 Total, and its value for A1

Per process: `M = 10,368 + 128 + 640 + C (8 + s) x (1 device + 1 staging + Q/(C stride))`
`= 11,136 + 4 C (8 + s)` with the default queue.

A1 (RoPE-K lane 0, 16-B records, one launch = 16,384 records for certain, `F/shardload.md` F.2):

| | C | device | staging | queue + status | total |
|---|---:|---:|---:|---:|---:|
| the minimum that holds one launch | 16,384 | 403,584 B | 393,344 B | 787,072 B | 1,584,000 B = 1.51 MiB |
| one launch of slack (default, recommended) | 32,768 | 796,800 B | 786,560 B | 1,573,504 B | 3,156,864 B = 3.01 MiB |

[computed]. Today's layout for the same run is one ring per thread index: 8,268 MiB for kernelretsnoop's
declaration at 524,288 threads (`R/rec-current-20261128/README.md` section 6). A design with (SM) rings
needs 1.5 times the even spread and a power of two: 8 x 4,096 slots, the second row
(`F/shardload.md` C.4m).

---

## 3. Writer path (the helper-25 body)

Routed form: the routing pass replaces the call block when the fd (param1), the size (param4) and the
record's stack slot (param3) are constants, which is the form of all seven surveyed tools
(`F/consumers.md` 3.1, 3.2). `BASE`, `MASK = C - 1`, `STRIDE`, `SLOTS = 10,368` are immediates. `n` =
size / 8. Payload words `w0..w(n-1)` are the registers the probe just stored to its local depot (the
pass's `forwarded_key` rule applied to every word, `F/delivery.md` c6), or 8-byte loads from the depot;
never bytes.

Decided at patch time (no run-time test): size not a multiple of 8, or larger than `s`, or `n > 255` ->
the block becomes "`red.add` row 2, return -E2BIG"; a ring with `C = 0` (allocation failed, section
6.4) -> "`red.add` row 4, return -ENODEV".

```
// inline in the probe function ------------------------------------------------------------
     mov.u64 %b, BASE;  cvta.to.global.u64 %b, %b;          // the one device address
G1   ld.relaxed.gpu.global.u64 %c, [%b];                    // cursor: strong load, a hint only
     and.b64 %i, %c, MASK;  mul.lo.u64 %i, %i, STRIDE;  add.u64 %a, %b, %i;
G2   ld.relaxed.gpu.global.b64 %s, [%a+SLOTS];              // slot word under the cursor: a hint only
     // closed = (tag(%s) == 2) and (the record there is older than %c):
     //          d = ((%c - (%s >> 10)) mod 2^54);  older  <=>  1 <= d < 2^53
     @closed bra L_gate;
     call (%r), __bpftime_recring_put, (%b, MASK, STRIDE, n, w0, w1, ...);   // or (.., ptr) for n > 4
     bra L_done;
L_gate:                                                     // FAILURE 1: ring full at the gate
     // %sh = ((%smid & 7) << 5) | %laneid
G3   red.relaxed.gpu.global.add.u64 [%b + 128 + 0*2048 + %sh*8], 1;
     mov.u64 %r, -28;                                       // -ENOSPC
L_done:

// device function, sm_70 text placed before the module's first function ---------------------
W1   atom.relaxed.gpu.global.add.u64 %p, [%b], 1;           // RESERVE: %p = old cursor = my position
     and.b64 %i, %p, MASK;  mul.lo.u64 %i, %i, STRIDE;  add.u64 %a, %b, %i;  add.u64 %a, %a, SLOTS;
     shl.b64 %v, %p, 10;  or.b64 %busy, %v, 1;
W2   atom.acquire.gpu.global.cas.b64 %o, [%a], 0, %busy;    // CLAIM: acquire + read-modify-write
     setp.ne.u64 %f, %o, 0;  @%f bra L_busy;
W3   st.global.u64 [%a+8], w0;  st.global.u64 [%a+16], w1; ...   // PAYLOAD: weak stores, 8-byte words
     or.b64 %cm, %v, (n << 2) | 2;
W4   st.release.gpu.global.b64 [%a], %cm;                   // COMMIT: release of the slot word
     mov.u64 %r, 0;  ret;                                   // SUCCESS: 0
L_busy:                                                     // FAILURE 2: slot not free at the claim
W5   red.relaxed.gpu.global.add.u64 [%b + 128 + 1*2048 + %sh*8], 1;
     mov.u64 %r, -16;  ret;                                 // -EBUSY; position %p stays unused
```

These forms, or their default-qualifier equivalents, have compiled for sm_87:
`ld.relaxed.gpu.global.b64`, `atom.acquire.gpu.global.cas.b64` (immediate comparand),
`st.release.gpu.global.b64`, and `atom.global.add.u64` / `red.global.add.u64` without written
qualifiers (default `.relaxed`, `.gpu`: P76, P77) in an `.entry`
(`R/hash-round1-20261126/c3/forms.ptx:13-23`); `red.relaxed.gpu.global.add` in a device function
(`P/attach/nv_attach_impl/devhash/devhash.cu:156-160`, per `F/delivery.md` b2); `ld.relaxed.gpu.global.u64`
in the array snapshot (`nv_gpu_model_maps.cpp:187-188`). The exact lines of this section inside a
`.func`, with a register comparand, are part of check 8.

Notes on the steps:
- **The gate (G1, G2) is a performance device, not part of correctness.** It closes when the slot the
  cursor points at still holds a committed record of an earlier lap, which in a ring filled in position
  order means the ring is full. Any stale or wrong answer gives either a counted gate drop or a
  reservation whose claim then decides. A claimed (tag 1) slot under the cursor does not close the gate:
  the writer goes on, loses one position to that slot, and the cursor moves past it, so one stalled
  writer never holds the others (section 5.5).
- **W1 never loops.** One fetch-add per attempt that passed the gate; the value is the reservation
  number the consumer will see.
- **W2 fails when** the slot still holds an undelivered record (ring full, the writer passed the gate in
  the same instant as others), or a stalled writer of an earlier lap. The failed position is not reused;
  the consumer sees a gap in the numbers and the count in row 1.
- **Each lane commits its own record (W4)**; no warp collective, no mask, so divergent exit probes are
  covered (`F/basis.md` step 3).
- Returns: 0; -ENOSPC (gate); -EBUSY (claim); -E2BIG (size); -EOPNOTSUPP (unrouted, section 10);
  -ENODEV (no ring). Negative errno as the uapi and 1533; whether to keep today's positive 1/2/3 is the
  user's decision (section 14).
- `ctx` and `flags` are not read, as today (`F/consumers.md` 1.5).

Whether the gate is inline or inside the function is decided by registers (check 7).

---

## 4. Reader and delivery path

**Who.** The agent's existing delivery thread in the application process (`drain_loop`,
`nv_gpu_model_maps.cpp:847`), on its one non-blocking stream, in relaxed capture mode, never a
synchronize, waiting with `cuStreamQuery` every 50 us (`F/delivery.md` a2). With
`BPFTIME_GPU_DELIVERY_AT_SYNC` the same steps run on the application's thread inside its synchronize
call (`F/delivery.md` a3). All scans of one ring run on that one stream, one at a time (`run_mutex`):
section 5.3 needs this.

**When.** Triggers that exist: the five replaced synchronize functions and timers. For a ring: next scan
no earlier than `T` (default 2 ms, the existing sync gap) after the previous one, and no earlier than 4
times the previous scan's duration; after an empty scan 20 ms; after ten empty scans 200 ms; an
uncovered application synchronize makes it due at the `T` limit. No scan while staging still holds
records the queue had no room for (step D4).

**One delivery, step by step.**

- D1 (CPU). If staging holds undelivered entries: go to D4; this delivery runs no scan and therefore
  covers no synchronize. Otherwise read `app_sync_count` (the existing ordering rule,
  `nv_gpu_model_maps.cpp:612-619`, 646). SYNCS_COVERED advances to that count only when the scan that
  was enqueued after the read has completed and its staging has been walked.
- D2 (GPU, the scan kernel; PTX text at sm_70, its own module and `broken` flag as the hash snapshot,
  `nv_gpu_model_maps.cpp:433-437`). Grid `min((C + 6 + 255) / 256, 1024)` blocks x 256 threads, strided
  over items. Item `i < C`, one thread per slot:
  ```
  R1  ld.acquire.gpu.global.b64 %s, [slot_i]              // the slot word
      if tag(%s) != 2:  st.u64 [stage_i], %s;  next item  // free or claimed: recorded, not touched
  R2  for k < n(%s):  ld.global.u64 %w, [slot_i + 8 + 8k];  st.u64 [stage_i + 8 + 8k], %w;
  R3  st.u64 [stage_i], %s;                               // the committed word: position, length
  R4  st.release.gpu.global.b64 [slot_i], 0;              // FREE the slot: this is the reuse edge
  ```
  Item `C`: `ld.relaxed.gpu.global.u64` of the cursor -> staging header. Items `C+1..C+5`: one counter
  row each, 256 `ld.relaxed.gpu.global.u64` summed -> staging header (as the array snapshot,
  `nv_gpu_model_maps.cpp:148-201`).
- D3 (CPU). `wait_stream` until `cuStreamQuery` succeeds. A scan that has not completed at the
  existing 1 s deadline stays in flight: staging is not read and no new scan is enqueued until the query
  succeeds (status SCAN_IN_FLIGHT). Nothing is lost by a slow scan; at exit a scan still in flight gives
  OWNER_STATE "tail unknown" (section 6.4).
- D4 (CPU). Walk staging from the slot after the last delivered position, in ring order. Committed
  entries: extend the 54-bit position to 64 bits against the last one delivered, order the batch by
  position (it is already ordered except for late records), append `{header, payload}` to the queue
  while it has room, then one release store of `q_tail`. A batch marker with the 64-bit base and the
  cumulative counters goes in front of each batch. Entries that did not fit stay in staging (an index
  list).
  Count: taken, queued, late (position below one already delivered), claimed-seen, and the status
  words; DELIVERIES is incremented last with release.

**Reserved, uncommitted slots.** The scan reads tag 1, writes nothing to the slot and goes on. It never
waits (`F/basis.md` step 4: progress of a thread in another kernel is not guaranteed, G12; 2.5 ms stalls
measured). The record is taken by the first later scan that finds it committed; it then arrives late
and is counted as late. A slot that is claimed stays unavailable to writers until then: each lap over it
costs one claim-failed drop.

**How storage is reused.** Per slot, by R4, as soon as the scan has copied the slot. There is no buffer
switch and no question whether a buffer is quiet: a writer can store into a slot only after its claim
read the 0 that R4 (or the zero fill) wrote.

**Budget.** Three explicit parameters with defaults: `C` (slots per process, from `max_entries`; a scan
moves at most `C` records), `T` (minimum scan period, 2 ms), `Q` (queue bytes, 2 x ring payload). The
ceiling on delivered records is `C / T`, up to 16.4M/s at the defaults [computed], and the consumer's
own rate; a scan that waits 0.5-0.7 ms behind application kernels stretches the period through the
4-times rule to 2-2.8 ms, so 11.7-16.4M/s [computed]. A scan handles the whole ring, so its cost
follows `C`, never the grid: for `C` = 32,768 x 24 B about 0.04 ms of kernel and 0.15 ms of CPU walk
on top of the 0.11-0.20 ms floor of any delivery (0.5-0.7 ms behind application kernels) [estimate:
proportion of the 32 MiB delivery, 1.76 ms kernel + 6.0 ms copy, and the floors in `F/delivery.md` b5].

**Back-pressure without a GPU-CPU handshake.** Consumer slow or absent -> queue full -> D4 leaves
entries in staging -> no scan -> slots stay committed -> the gate closes -> attempts are counted in row
0 at the cheapest path. Nothing that left the device ring is dropped on the CPU.

**Not promised:** a drain inside one launch, any latency bound for a scan that runs next to application
kernels (G1, G3; `F/basis.md` section 6 item 10). Completeness is tied to an application synchronize
(section 8, A9).

---

## 5. Memory-model argument

### 5.0 Conditions shared by every step (`F/basis.md` section 2), and how each is met

1. Every access to the cursor, a counter or a slot word is a strong operation (P11): `atom`, `red`,
   `ld.relaxed`, `ld.acquire`, `st.release` written out; no plain load or store ever touches them.
2. Scope `.gpu` on all of them; application kernels and the scan kernel are kernels of one program on
   one device: P14 "This also includes other kernel grids invoked by the host program on the same
   compute device."
3. One address: all code derives it from the same `cuMemAlloc` pointer with `cvta.to.global` (P22, P57).
   The CPU never reads or writes the device block. The trampoline's unrouted branch uses the same
   pointer value as a generic address; the relations "are independent of state spaces" (P19).
4. 64-bit accesses with complete overlap (P23); payload in 8-byte words on both sides (P26 cannot apply).
5. sm_70 forms only in routed code and device text (P1, P80).
6. One memory synchronization domain (G4, G8; documented as 1 below compute capability 9.0, G9; not
   read on the board: check 8, and the ring falls back to counters only if the count is not 1).

### 5.1 Per step

| step | documented guarantee | class |
|---|---|---|
| G1, G2 gate loads | strong loads, morally strong with every write of those words (P20-P23), so no data race (P25) and each returns a whole value (P63). Nothing else is used: the value only chooses between two outcomes that are both correct. | D |
| W1 reserve | P75 "Atomically loads the original value at location a into destination register d, performs a reduction operation ... and stores the result"; P78 atomic "only if each operation specifies a scope that includes the other" (met by 5.0); the read-modify-write axiom P64-P66, P27. [inferred, as `F/basis.md` step 1] returned values are distinct; the final cursor = number of W1 executed. Across kernels and streams by P14. | D |
| W2 claim | the same atomicity for `cas` against the scan's `st.release` and other claims (P63, P64-P66): at most one claim reads the 0 of one free period. `atom.acquire` is an acquire operation (P35, P36 "E.g.: ld.acquire [M]; or atom.acquire [M]; ..."). | D |
| W3 payload | weak stores (P81); they become visible "only when synchronization is established by other means": W4. One writer per slot per free period by W2. | D with 5.2 |
| W4 commit | P29, P30 "A release operation on M ... st.release [M]"; it covers "operations occurring in program order before the first instruction in that pattern" (P33): this thread's W3. | D |
| W5, G3 counters | `red` against `red`/`atom`: atomic (P78, P27); the sum is exact. | D |
| R1 scan acquire | P35 "An acquire operation on M" (`ld.acquire`); P46: W4 "synchronizes with" R1 when R1 reads the value W4 wrote; that value names one position, so it is W4 of that record and no other. | D |
| R2 payload loads | chain W3 -> (program order, P54) W4 -> (synchronizes, P55) R1 -> (program order) R2; by P70 R2 cannot return anything older than W3; by P69 and 5.2 nothing newer. | D |
| R4 free | `st.release` (P29); covers R1-R3 of this scan thread (P33). | D |
| scan -> agent thread | P48 "End of all threads in a kernel synchronize with end of the kernel", P50, P52 "Returning cudaSuccess from an API to query a CUDA handle ... behaves the same as return from the matching synchronization API", P53. That the driver's `cuStreamQuery` carries the edge the text states for the runtime call is a [reading], shared with every existing delivery (`F/basis.md` step 6). Whether staging's host pointer equals its device pointer on this board is not recorded (D5 against D6): check 8. | D + reading |
| agent -> queue -> tool | ordinary CPU shared memory: release store of `q_tail`, acquire load in the consumer. No NVIDIA text; C5 claim 8 (`F/basis.md` step 7). The tool never reads memory the GPU writes, so today's alias assumption is gone. | CPU model |

### 5.2 The reuse chain (the point the brief asks to settle)

Let `T1` be the writer of the record a slot holds, `S` the scan thread that takes it, `T2` the next
writer of that slot.

`W3(T1)` -> po -> `W4(T1)` -> sw -> `R1(S)` -> po -> `R2(S)` -> po -> `R4(S)` -> sw -> `W2(T2)` -> po ->
`W3(T2)`.

- `R4(S)` -> `W2(T2)`: `W2` is an acquire operation (P36) and a read-modify-write; by P64-P66 it reads
  the write immediately before it in the coherence order of the slot word (all writes of that word are
  pairwise morally strong, so that order is total, P61). It succeeds only if that write stored 0, and
  the only writers of 0 are a scan's `R4` and the zero fill. So a successful claim reads `R4`'s write
  (P44), and P46 applies: both ends are `.gpu` operations on one address.
- Hence `W3(T1)` precedes `W3(T2)` in causality order (P54-P57): the two weak stores are related in
  coherence order (P61) and are not a data race (P25, P62). `R2(S)` precedes `W3(T2)` in causality order,
  so "R cannot read from W" (P69): the scan never copies a word of the next lap.
- First use of a slot: the block is zeroed with `cuMemsetD8Async` on a private stream and synchronized
  before the address is given to any module (as `nv_gpu_model_maps.cpp:1419-1437`); P47, P50, P49, P48
  put that before every writer. P3's initial write gives the same.
- The free value 0 repeats. [inferred] That is sound for the claim because a read-modify-write is tied
  to its immediate predecessor by the atomicity axiom, not by the value; `F/basis.md` step 3 warns about
  repeating values for plain loads. If a reviewer rejects this, the free value carries a generation
  (`gen << 2`), the claim becomes `ld.relaxed` + `cas` on the loaded value, and the cost is one more
  strong load per record. Committed and claimed values never repeat.

**So: yes, a continuously reused ring is inside the documented model, at the price of one acquire
compare-and-swap per record on the writer's side and a reader that writes device memory.**

### 5.3 Why the scans must share one stream

`R1` is a plain acquire load, not a read-modify-write, so without a further constraint it "returns the
value committed by some write" (P2), possibly an old committed word whose slot a later lap is writing.
The constraint: scan k+1 starts after scan k completed on the same stream (P47 "Completion of a task
enqueued in a CUDA stream synchronizes with the start of the following task in the same stream", G2,
P48), so every earlier scan's `R4` precedes a later scan's `R1` in causality order (transitively) and,
by P70, `R1` cannot return any write that precedes such an `R4` in coherence order. The committed word
an earlier scan consumed is such a write (the same thread read it and then wrote 0: P68). [inferred] So
a scan reads the last free a scan made or something newer; an old committed word cannot be seen twice.
In-call and exit deliveries use the same
stream under the same mutex (`F/delivery.md` a2, a4).

### 5.4 Why the claim must be a read-modify-write (Vyukov's load-only check does not do)

Vyukov's enqueue stores after a load that found "sequence == my position". Here the scan must be able to
pass a slot whose writer `X` (position `p`) is stalled, and later positions `p + C` must be able to use
the ring. If the slot word only says "free for p", the scan can either leave it (then `p + C` and all
later laps drop on it forever if `X` was a failed attempt) or re-arm it for `p + C` (then `X`, stalled
after its load, and the writer of `p + C` both store payload: two writers in one slot). A writer that
first announces itself in the slot word and then checks is the store-buffering shape and needs
`fence.sc` on both sides (P72; `F/basis.md` step 5); one read-modify-write on one word avoids the fence.
Hence W2.

### 5.5 Interleavings considered

A writer stalled 2.5 ms (or without bound) between any two of its steps:

| stalled between | state others see | outcome |
|---|---|---|
| G1/G2 and W1 | nothing | it reserves later with a current position; the claim decides |
| W1 and W2 | position `p` handed out, slot word unchanged | scans see free or an older record and go on. If fewer than `C` positions follow: the claim succeeds later and the record is delivered late with number `p`. If the ring lapped and `p + C` took the slot: the claim fails, counted in row 1 |
| W2 and W3, inside W3, W3 and W4 | slot word = claimed(`p`) | the scan skips the slot and never waits; writers of later laps fail their claim on it (row 1); the gate does not close on it; after W4 the next scan takes the record, late |
| after W4 | committed | normal |

Others:
- **Two writers, one position:** impossible (W1).
- **Two writers, one slot, different laps** (`p` stalled before W2, `p + C` arrives): W2 gives the slot
  to exactly one; the other is counted.
- **Two kernels on two streams:** all arguments are between instructions; P14 covers both grids. A5.
- **The scan at any point of a writer:** before W2 or between W2 and W4 it reads 0 or claimed: skips.
  After W4 it reads committed (or an older value: then the next scan takes it). Between R1 and R4 no
  writer can enter the slot: a claim reads committed, not 0, and fails.
- **The scan concurrent with the claim:** `R4`'s store and `W2` are morally strong and conflicting:
  single-copy atomicity (P63); the claim sees committed (fails) or 0 (succeeds, after `R4`).
- **A commit not yet visible to a scan that runs "just after":** no clause bounds visibility in time
  (`F/basis.md` section 6 item 8). The record waits for the next scan. Completeness: when the writer's
  kernel ended before an application synchronize returned and the scan was enqueued after the count of
  that synchronize was read, W4 precedes R1 in causality order (P48, P50, P49), and by P70 R1 returns
  that committed word.
- **A reader in another process, a second process time slicing:** another process never touches this
  ring (each process has its own); time slicing only produces the stalls above.
- **Fork child:** owns no slot (pid test in every delivery entry, as `nv_gpu_model_maps.cpp:459-463`).
- **A kernel torn down inside a probe** (context destroyed, `cudaDeviceReset`): leaves a claimed slot;
  the block is freed with the context. Not handled, as for 1531-1533 (`F/delivery.md` gaps 10).

Wrap of every counter:
- cursor, 64 bits: 584 years at 10^9 reservations/s [computed].
- position field of the slot word, 54 bits: wraps after 1.8 x 10^16 reservations, 208 days at 10^9/s
  (the ceiling of one word), 13 years at 43.6M/s [computed]. Uses are wrap-safe: the gate compares
  modulo 2^54 over half the range; the agent extends to 64 bits from consecutive deliveries; uniqueness
  of a slot word is needed only among values alive in one slot, which differ by multiples of `C`.
- drop counters, DELIVERIES, queue offsets: 64 bits, never wrap in practice. Shard index: below 256.
- slot index: `pos & (C - 1)`, `C` a power of two, so the wrap of the cursor itself is seamless.

### 5.6 What is measured only, and how it is used

- Whether ptxas merges a warp's W1 into one atomic: cost expectation only (`F/basis.md` section 6 item 14).
- That the gate rarely closes on a ring with free slots, and that few positions are lost when the ring
  fills: performance, counted when it happens (checks 4, 6).
- That a scan runs next to application kernels at all: not assumed (G1).

---

## 6. Accounting

### 6.1 The identity

```
attempts = gate + size + unrouted + no_ring + reserved            (each attempt ends in one of five)
reserved = claim_failed + claimed                                 (reserved = the cursor)
claimed  = taken + ring_committed + ring_claimed                  (taken = moved to staging by scans)
taken    = consumed + queue_backlog + staging_backlog
=> attempts = consumed + gate + claim_failed + size + unrouted + no_ring
              + (queue_backlog + staging_backlog + ring_committed + ring_claimed)
```

The bracket is "pending". After an application synchronize that a delivery covered, with no later
launch, `ring_claimed = 0` and `ring_committed = 0`; with a consumer that has drained, pending = 0 and
delivered + drops = attempts exactly.

### 6.2 Where each term is counted

| term | where | how the reader gets it |
|---|---|---|
| gate, claim_failed, size, unrouted, no_ring | device, rows 0-4, `red.add` in (SM, lane) shards | each scan sums them (item C+1..C+5) into the status words |
| reserved | the cursor | scan item C |
| taken, late, ring_committed, ring_claimed | agent, from staging, per delivery | status words |
| queued, staging_backlog | agent | status words |
| consumed | the consumer's poll (advance of `q_head` in records) | status word written by the poll |

Self-check, written at every delivery that covers a synchronize with no launch after it:
`UNACCOUNTED = reserved - claim_failed - taken - ring_committed - ring_claimed`, which must be 0; the
largest value ever seen is kept in a status word. A non-zero value falsifies the design in the field.

### 6.3 Status words (per process slot; key `max_entries + 64 (1 + slot) + i`; sums over slots at `max_entries + i`)

0 DELIVERIES, 1 EXIT_DELIVERY, 2 OWNER_PID, 3 SYNCS_COVERED, 4 SYNCS_AT_EXIT,
5 LAUNCHES_AFTER_LAST_SYNC (these six as 1531, `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:46-70`),
6 OWNER_STATE (live / exited after a full delivery / exited, tail unknown / dead), 7 RING_SLOTS (the `C`
actually allocated), 8 RESERVED, 9 TAKEN, 10 QUEUED, 11 CONSUMED, 12 DROP_GATE, 13 DROP_CLAIM,
14 DROP_SIZE, 15 DROP_UNROUTED, 16 DROP_NO_RING, 17 RING_COMMITTED, 18 RING_CLAIMED, 19 LATE,
20 STAGING_BACKLOG, 21 SCANS_HELD (scans not run because staging was not empty), 22 UNACCOUNTED_MAX,
23 RING_BROKEN (the scan module did not load), 24 PROCESSES_REFUSED (directory full),
25 SCAN_IN_FLIGHT.

### 6.4 Classes that end as a state the reader sees, not as a count (stated, not hidden)

- **Killed process.** The counters and the ring are device memory and die with it. The reader sees
  OWNER_STATE = dead (pid test by the poll) and the totals of the last delivery. Attempts after that
  delivery are neither delivered nor counted. The window is one scan period (2 ms default), or zero
  attempts beyond the last synchronize with in-call delivery.
- **Exit without a covered synchronize.** The `atexit` delivery is best effort (CUDA after main is
  undefined, `F/delivery.md` a6). If it completes: EXIT_DELIVERY = 1 and the identity closes. If not:
  OWNER_STATE = "exited, tail unknown", SYNCS_COVERED < SYNCS_AT_EXIT.
- **No device memory at all.** Allocation ladder in the pre-pass: full ring; halved rings down to 256
  slots (RING_SLOTS shows it); counters only (`C = 0`: every attempt is counted in row 4). Only if the
  10,368-B block itself cannot be allocated is `extra_buffer` 0: the helper returns -ENODEV uncounted
  and OWNER_STATE says so.
- **The scan module does not load** (its PTX fails to compile): RING_BROKEN = 1; the device counters
  exist but nothing can read them. The ring fills and every later attempt is a gate drop on the device.
- **More processes than directory slots.** The extra process still gets its device block and its agent
  adds its counter sums to the shared PROCESSES_REFUSED / DROP_NO_RING words with CPU atomics at each
  delivery; its ring is `C = 0`.

Everything else in A6's list is a counted reason (section 8, A6).

---

## 7. CPU view

### 7.1 Consumer API (stage one; the choice is the user's)

- Today's symbol keeps working on the new type:
  `int bpftime_syscall_server__poll_gpu_ringbuf_map(int mapfd, void *ctx, void (*fn)(const void *, uint64_t, void *))`
  (`P/runtime/syscall-server/syscall_server_main.cpp:744-758`): it walks the `NPROC` queues and calls
  `fn(payload, 8 n, ctx)` per record. Existing loaders change only the declared map type.
- A second symbol, `..._poll_gpu_record_ring(int mapfd, void *ctx, const struct rec_ring_ops *ops)`, with
  `ops->record(ctx, proc, seq, data, size)` and `ops->lost(ctx, proc, reason, count)`; `seq` is the
  64-bit reservation number.
- `bpf_map_lookup_elem(fd, &key, &u64)` on keys `max_entries + i`: the status words (the 1531 form,
  `F/consumers.md` section 4). Lookups of record keys: ENOTSUP, as today.
- Standard `ring_buffer__poll` / `perf_buffer__poll`: not in stage one (section 11).

### 7.2 Loss channel

Cumulative per-reason counters, never reset, in two places: the status words, and a batch marker in the
queue in front of every delivery's records `{delivery number, reserved, gate, claim_failed, size,
unrouted, no_ring}`. The v2 poll turns the difference between two markers into `lost(reason, count)`
calls placed between the two batches. Cumulative values survive a marker the consumer never reads
(LTTng's rule, `F/external.md` 11.2 item 6). A drop is placed between two batches, not at a record: the
gate does not consume a position.

### 7.3 Ordering promise

Per process and map: `seq` is the order of reservation over all GPU threads of the process, a total
order. Within one delivery batch records come in increasing `seq`. One thread's records have increasing
`seq` [inferred: P68, a thread's later `atom.add` cannot read an earlier state than its own previous
one]. A record whose writer was stalled across a scan arrives in a later batch with its true `seq`;
the consumer can re-sort, and LATE counts them. Gaps in `seq` are claim-failed positions (row 1), not
gate drops. Hardware ids play no part, so a thread that moves between SMs or warp slots (P88, P89)
keeps its order. Across processes: none. `%globaltimer` is not used (P90).

### 7.4 Several processes

Each application process has its own device ring, staging and queue (a ring belongs to one process,
`F/basis.md` step 4). They meet only in the map's directory; the consumer drains every live or dead
slot. Nothing is refused silently (section 6.4). One consumer per map at a time, as today.

### 7.5 An absent or slow consumer

Section 4, back-pressure: the queue fills, scans stop, the ring fills, the gate counts. The
application's cost is the gate path. Records already in the queue and in staging stay for a consumer
that comes later, with their numbers. The consumer's idle poll reads `NPROC` pairs of positions: it does
not depend on the grid or on `C` (A7).

---

## 8. Acceptance cases

Per-record write cost used below, all [estimate] from empty-kernel parts, none measured in combination:

| part | every-thread probe, ns per record | lane-0 probe, ns per record | source of the parts |
|---|---:|---:|---|
| gate, 2 strong loads | 0.04-0.08 | 0.2-0.5 | a strong load + compare + dependent address 0.034-0.037 ns per thread on mul_mat_vec_q (`R/hash-round1-20261126/README.md:43-52`) |
| cursor `atom.add` on one word | 0.05 (merged by ptxas) to 1.0 (not merged) | 1.5-2.5 | one word 0.99-1.00 ns per add; ptxas-merged form 1.78 ns per warp at 48 warps per SM; lane 0 on a word 1.57-2.06 ns per warp (`F/basis.md` 4.1) |
| claim + commit | 0.42 | 1.5-2.5 | acquire CAS + `st.release` on the lane's own slot 0.417 ns per thread (`R/step0b-checks-20261116/c3-costparts/real-run/run-20261116-001331/summary.md:212`); gpu fence 1.0 ns per warp (`:279-282`) |
| 16 B of payload | 0.1-0.4 | 0.8-1.5 | 8-B store 0.032, 32-B record 0.748 ns per thread; 32-B record by lane 0 1.50 ns per warp (`R/step0-checks-20261115/README.md:64-73`) |
| **delivered record** | **0.6-1.9** | **4-8** | nearest composites: per-SM ring by lane 0 2.61 ns, gpu-scope batched protocol 3.2-4.5 ns per warp record (`F/basis.md` 4.5, 4.6) |
| **gate drop** (2 loads + sharded `red`) | **0.05-0.09** | **1-2** | `red.global.add` into (SM, lane) shards 0.010-0.015 ns per thread on mul_mat_vec_q (`R/probe-cost-20261117/README.md:203`); `red` by lane 0 0.23-0.93 ns per warp |

- **A1, pp lane 0.** `C` = 16,384 holds one RoPE-K launch for certain when the ring is empty at the
  launch's start: 16,384 consecutive positions are 16,384 distinct free slots, whatever the placement on
  SMs (1.036 or 1.50 times the even spread does not matter to one ring). Launches are 9.4 ms apart
  (`F/shardload.md` C.4). Scans come every `T` = 2 ms only while uncovered synchronizes keep making them
  due; pp512 made 859 synchronizes per item, one per 1.4 ms on average [computed: 6 prefills of about
  204 ms], but how many fall between two given launches was never derived (`F/delivery.md` gap 2), and
  the longest measured delivery on pp512 was 3.9-4.1 ms (`R/map-model-proto-20261116/README.md:218-219`).
  So that the ring is empty at each launch is a matter of timing, not of a documented edge. The figure
  that does not lean on one delivery per launch gap is the default `C` = 32,768, one launch of slack:
  3.01 MiB in all. 1.51 MiB (`C` = 16,384) is enough only if a delivery completes between every two
  launches, for instance in-call delivery with a synchronize in every gap: not established. Zero drops
  are expected at 3.01 MiB; check 4 decides both sizes.
  Cost: 360,448 records per prefill x 4-8 ns = 1.4-2.9 ms on about 210 ms: about 2,400-2,430 tokens/s
  [estimate] against a zero point of 2,430-2,451 [computed from today's 87.7-92.0 ns per record,
  `R/rec-current-20261128/README.md` section 4] and today's 2,113-2,115.
- **A2, tg lane 0.** Kept: after each scan, the first records that find free slots, up to `C` per scan
  period; with the defaults up to 11.7-16.4M/s (section 4), and no more than the consumer takes.
  Everything else is a gate drop in row 0 (plus the few positions lost when the ring fills, row 1).
  A dropped attempt costs 1-2 ns (today 8.8-16.4). With half of the attempts delivered: 765,952
  attempts per token x 2.5-5 ns = 1.9-3.8 ms on 21.6 ms: about 39-43 tokens/s against 45.9-46.7 for the
  probe alone and 9.7 today [estimate].
- **A3, tg every thread.** 24,510,464 attempts per token; at most about 385,000 can be delivered at
  the default ceiling of 16.4M/s (1.6%), the rest are gate drops that never touch the cursor:
  1.2-2.2 ms + 0.23-0.73 ms on a 21.3 ms token: about 41-44 tokens/s against 46.7-47.0 and today's
  0.80-0.84 [estimate]. Every attempt is in row 0, row 1 or delivered. Lowering `C / T` lowers the
  second term; it is the user's dial (A7).
- **A4, p32 every thread.** 705,536 records per timed run x 0.6-1.9 ns = 0.42-1.34 ms on 23.7 ms: about
  1,280-1,330 tokens/s against 1,350.6-1,353.6 and today's 513-519 [estimate]. All delivered only if the
  ring holds what arrives between two scans: at llama.cpp's pace up to 311,296 records in 10 ms
  (`F/shardload.md` C.1d), so `max_entries` = 131,072 at `T` = 2 ms (12 MiB in all) [computed]; with the
  default 32,768 a third or more are gate drops, counted.
- **A5, two streams.** Positions come from one atomic across both kernels (P14); a slot has one
  claimant. Nothing torn (the scan copies only committed slots, section 5.2), nothing lost uncounted.
  In the never-full test (196,608 attempts, `R/rec-current-20261128/README.md` section 1) every record
  should be delivered: there is no busy word to collide on (today 19.1% / 48.0% dropped).
- **A6, no silent class.** Thread indices: no thread index is used; any thread of any grid writes.
  Record sizes: stored if a multiple of 8 and at most `value_size`, else row 2. Map sizes: `C` is what
  was allocated (RING_SLOTS), down to counters only (row 4). Full ring: rows 0 and 1. Slow or absent
  consumer: rows 0 and 1 through back-pressure. Unrouted call: row 3. Process exit and kill: section
  6.4, visible states, the one place where a count can be missing.
- **A7, the consumer is the limit.** Delivered share = min(consumer rate, `C / T`, attempts); `C`, `T`,
  `Q` are declared or set by environment with defaults. Idle consumer: `NPROC` position pairs per poll.
  Idle agent: one scan of `C` slots per 200 ms.
- **A8, memory.** `11,136 + 4 C (8 + s)` bytes per process, fixed by the declaration.
- **A9, end of run.** Delivered for certain (to the queue, or held in staging while the queue is full):
  every record committed by a kernel that ended before an application synchronize which a delivery
  covered. SYNCS_COVERED tells, and it advances only when a scan ran after the count was read: with a
  consumer that does not drain, scans stop and the synchronizes after that stay uncovered, visibly. In
  the default mode the thread
  covers a synchronize within about `T` if the process lives that long; with in-call delivery every
  synchronize is covered before it returns, at 0.14-0.15 ms per synchronize as measured for a small map
  on tg128, +4.6-4.7 points (`R/map-model-proto-20261116/README.md:38, 220-221`), plus the scan's own
  work. Best effort only: the `atexit` delivery, and anything launched after the last synchronize.

---

## 9. Position on the eleven axes

1. **Payload:** device memory, next to its slot word. Moved by the scan kernel into pinned staging, then
   by the agent's CPU copy into the queue. Registered memory is ruled out by the slot word (atomics
   there serialize at 82-106 ns, `R/step0-checks-20261115/README.md:76`) and by the reader: another
   process reading GPU-written memory rests on the alias assumption.
2. **Shard key:** none for reservation and payload; (SM, lane) for the drop counters only. A1 needs no
   headroom. All 32 lanes of a warp reserve on one word: about 1.0 ns each if not merged; this is the
   design's main cost and check 1's subject. Fallback with the same protocol: one ring per SM (8
   cursors, 0.26-0.27 ns per add), at the price of 2 times the A1 memory and of the total order.
3. **Reservation and commit:** fetch-add, acquire compare-and-swap of the slot word, release store of
   it (section 5). A reserved, uncommitted slot is skipped by the scan and taken later.
4. **One ring, reused slot by slot.** No head or tail that writers read; a full ring is detected by the
   gate (no position used) or by the claim (one position used); both counted.
5. **Delivery:** the agent thread, after application synchronizes and on a timer, at most every `T`;
   budget `C` per scan; effect on the application = scans competing for the GPU (check 5) plus the gate.
   Latency: `T` + scan + consumer poll, not bounded by any document.
6. **Policy when full:** keep the oldest, drop new. Overwrite-oldest fits this layout (a writer may
   claim a committed slot once the scan also claims before copying) but costs the whole write path on
   every attempt: 15.9 tokens/s at A3 [estimate: 1.7 ns x 24.5M attempts per token]. A later stage and the
   tool's choice by a map flag.
7. **Loss channel:** cumulative per-reason counters in status words and in batch markers (section 7.2).
8. **Order:** total reservation order per process (section 7.3).
9. **Consumer API:** the existing symbol plus one with numbers and losses; standard consumers later.
10. **Record size:** fixed slots of `value_size`; the record's length (a multiple of 8, at most the
    slot) travels in the slot word, so kernelretsnoop's 56-B record in a larger value keeps its size.
11. **A new declared type** (1534, the next free number of the series, `F/delivery.md` c1 [inferred]);
    1527 stays as it is for comparison.

---

## 10. Fit with bpftime

| file | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-158` | type 1534 |
| `P/runtime/src/handler/map_handler.cpp` | the ten switch sites of `F/delivery.md` c3; `check_map_attr`: key 4, `value_size` a multiple of 8 up to 2,040, `max_entries` up to 2^24 |
| new `P/runtime/src/bpf_map/gpu/nv_gpu_record_ring_map.{hpp,cpp}` | the shared-segment object: directory, status, queues; lookup of status keys; the poll |
| `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp` | a third registered kind, the scan module (PTX string, sm_70, own `broken` flag), staging, steps D1-D4, exit handling |
| `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737` | allocation in the pre-pass, as 1533 (the block must exist before any module is patched, because routed code carries the base as an immediate) |
| new `P/attach/nv_attach_impl/trampoline/gpu_recring_layout.h` | the only definition of offsets, rows, slot-word encoding, staging and queue entries |
| new `P/attach/nv_attach_impl/recring/` | `__bpftime_recring_put` built at sm_70 and shipped as text, as `devhash/` |
| `P/attach/nv_attach_impl/nv_thread_local_routing.cpp` | accept helper id 25 (`:1324-1328`); constant fd from **param1** (`constant_fd` reads param0 only, `:533-557`), constant size from param4, stack slot from param3 (`stack_slot`, `:375-400`), never the shared zero register; emit section 3; insert the device text before the first function (`:1834-1853`) |
| `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055` | a descriptor list for 1534; run the pass when only a 1534 map exists |
| `P/attach/nv_attach_impl/trampoline/default_trampoline.cu:529-537` | the unrouted branch below; regenerate `trampoline_ptx.h` |
| `P/runtime/syscall-server/syscall_server_main.cpp:744-758` and the chain behind it | the old symbol on the new type; the v2 symbol in `syscall-server.version` |

**Routing pass, not trampoline, carries the protocol.** The trampoline source must stay sm_61-legal
(`F/delivery.md` c7), and `.acquire` / `.release` forms are not. A release built from `membar.gl` and a
volatile store needs the `fence.sc` reading (`F/basis.md` step 3), which rule 1 excludes.

**The sm_61-legal fallback** (non-constant fd, a block that is not plain, a size that is not constant):

```
if (map_info.map_type == BPF_MAP_TYPE_GPU_RECORD_RING_MAP) {
    char *base = (char *)map_info.extra_buffer;
    if (!base) return (uint64_t)-ENODEV;
    atomicAdd((unsigned long long *)(base + 128 + 3 * 2048 + (((smid() & 7) << 5) | laneid()) * 8), 1ull);
    return (uint64_t)-EOPNOTSUPP;                 // counted refusal, row 3
}
```

A generic `atomicAdd` is `ATOM.E.ADD.64.STRONG.GPU` (`R/step0-checks-20261115/README.md:98`): strong,
`.gpu`, documented. The fallback writes no record; it makes the unrouted class a counted one.

**map_info** (40 B per fd, `F/delivery.md` c5): `extra_buffer` = device base (0 = no block);
`max_thread_count` = `log2(C)` in bits 0-7 (0 = counters only), `stride` in bits 8-23, layout version in
bits 24-31; `value_size`, `max_entries`, `map_type` as declared. No constant memory beyond it.

**Registers.** Routed code adds about 6 registers inline for the gate and a call with `3 + n` 64-bit
arguments. mul_mat_q is at 255 registers with 60 spills, rms_norm has 2 registers of headroom at its
occupancy step (`F/delivery.md` c8). If check 7 shows a lost occupancy step, the gate moves into the
function (the call alone cost 0.23-0.87 ns per record, within resolution,
`R/rec-current-20261128/README.md` section 2).

**Tests.** The child-process harness (`F/delivery.md` c9) with a consumer process added; PTX dump and
override directories for the first checks without building bpftime.

---

## 11. Stage one against later

Stage one: type 1534; the device block, counters and one ring per process; routed helper 25 for
constant fd, size and stack slot; the counted trampoline refusal; the scan kernel with whole-ring scans;
staging with carry-over; per-process queues and status words; the existing poll symbol and the v2
symbol; drop-new; thread-mode and in-call delivery; the self-check word; the tests of check 3 kept as
unit tests.

Later, each with its reason:
- One ring per SM, if check 1 says so (same code, 8 cursors, ring chosen by `%smid & 7` as a hint).
- Scans limited to the window between the previous and the current cursor, for rings above about 1 MiB
  (a whole-ring scan of 524,288 slots is about 3.5 ms [estimate]).
- Staging in device memory plus a `cuMemcpyDtoHAsync` enqueued after the scan on the same stream
  (documented by stream order, P47, G2), if stores into pinned memory dominate the scan (2.93-3.01 ns
  per 32-B record per thread against 0.74-0.87, `R/step0-checks-20261115/README.md:72-73`).
- Overwrite-oldest as a map flag (axis 6).
- A feeder into a standard RINGBUF or PERF_EVENT_ARRAY map with `lost_cb` (`F/consumers.md` section 5,
  rows 3, 4): 2.5-6.1M records/s per feeder thread, so a view for low-rate tools.
- Reclaiming a slot whose writer never committed while the context lives (needs a quiescence proof from
  a context synchronize; no case of it is known without the context dying).
- One reservation for a converged warp. Not the baseline (exit probes cannot assume converged warps).

Out of scope: graph-launch hooks; `cudaDeviceReset`; modules loaded before the map exists; changing
1527; anything in the tool's source beyond the declared type.

---

## 12. Risks, and what would falsify the design

Weakest points first.

1. **The cursor on a real kernel is unmeasured.** Every cost above for W1 is a proxy (`red`, empty
   kernels, or lane 0). If a value-returning `atom.add` on one hot word costs several ns per lane on
   rms_norm, A4 loses 6-12% [estimate: 2-4 ns x 705,536 records on 23.7 ms] and one ring is the wrong
   default. Bounded by check 1; the fallback is in
   the design.
2. **Bursts of every-thread records are serialized by one word.** A RoPE-K launch writing all 524,288
   records needs at least 0.52 ms of cursor time against a 72 us launch if adds are not merged
   [computed]: 5.5% of pp512, where a reservation in (SM, lane) shards would cost 0.3% [both computed
   from the `red` figures of `F/basis.md` 4.1]. Lane-0 tools do not see this.
3. **The gate is a heuristic.** It can close on a ring with free slots (a scan freeing slots out of
   order while writers arrive; a stale cursor) and it lets a herd through when the ring fills, each
   losing a position. Both are counted and both are unmeasured (checks 4, 6). If lost positions exceed a
   few percent of `C` per fill, a reader-published limit word is added (one more load).
4. **Whole-ring scans cost GPU and CPU time in proportion to `C`,** paid at every delivery even for few
   records, and the scan is the first agent kernel that writes device memory next to application
   kernels. Check 5.
5. **The repeated free value** in the claim's acquire (section 5.2): argued from the read-modify-write
   axiom; a stricter reading costs one load per record.
6. **Late records** break "in order" for a consumer that does not look at `seq`; they need a stalled
   writer, so they should be absent without a second process.
7. **A2 keeps what arrives right after each scan**, in runs of up to `C`, not an even selection. This is
   what "keep the oldest" means in a ring emptied in whole scans; the batch markers say how much was
   lost between runs.
8. Shared with existing deliveries: the driver-call reading, staging's alias question, one sync domain,
   no CPU-architecture text for the last hop.

Falsifiers: a torn or duplicated record, or UNACCOUNTED not 0 at a covered synchronize, in check 3 or in
the field, means the argument of section 5 or one of its conditions is wrong. A1 drops at `C` = 32,768
with a live consumer mean the gate or the scan cadence fails its purpose. A3 below 80% of the
probe-alone speed means the single ring's drop path fails.

---

## 13. First checks, with decision rules written now

All through the PTX dump/override directories and hand-written kernels unless stated; two passes each;
resolution rules of `R/rec-current-20261128/RULES-rec-current.md`.

1. **Cost of the write path on rms_norm p32, every thread** (ring never full, drained at exit by a test
   kernel): (a) section 3 as written; (b) 8 cursors chosen by `%smid & 7`; (c) cursor in (SM, lane)
   shards (no ring semantics, reference); read the SASS for a merged `ATOMG`.
   Rule: (a) - (b) <= 0.3 ns per record -> one ring per process stays the default. 0.3-1.0 ns -> one ring
   stays for lane-0 and leader tools, per-SM rings become the default for every-thread tools (the
   routing pass knows neither, so: per-SM by default, one ring by map flag). Above 1.0 ns, or (a) above
   3 ns in all -> one ring per process is dropped; per-SM rings only.
2. **The gate-drop path on tg128 mul_mat_vec_q, every thread** (ring pre-filled, no scan): tokens/s
   against the probe alone. Rule: >= 90% -> accept. 80-90% -> try the gate inside the function and a
   one-load gate (reader-published flag), keep the better. Below 80% -> the single cursor cannot be
   gated cheaply enough; concede A3 to designs whose full test is shard-local.
3. **Correctness under stress** (hand-written harness, device function as shipped): 256 slots, two
   streams, a second process forcing time slicing, a warp held between W2 and W4, scans running
   continuously; every record carries thread, sequence and a check word. 10^8 attempts per pass.
   Rule: 0 torn, 0 duplicated `seq`, per-thread order by `seq`, UNACCOUNTED = 0 at every covered
   synchronize -> go. Any violation -> stop; the design is wrong. Controls that must fail, or the
   harness proves nothing: commit with `st.relaxed` and scan with `ld.relaxed`; claim replaced by a
   load-only check with forced laps (double claims); free by a plain store.
4. **A1 as specified** (RoPE-K pp512 lane 0, live consumer): `C` = 32,768 in thread mode and 16,384
   with in-call delivery. Rule: 0 drops in both passes -> A1 met with those sizes. Gate drops with free
   slots (RING_COMMITTED far below `C` in the same delivery) -> add the limit word and repeat. Drops
   only at 16,384 in thread mode -> expected; state `C` >= 2 launches as the rule.
5. **Scan cost inside llama-bench** (pp512, tg128; `C` = 32,768 and 131,072; `T` = 2 ms; ring kept empty
   and kept full by a writer kernel). Rule: loss <= 1% empty and <= 3% full -> keep whole-ring scans and
   `T` = 2 ms. Otherwise raise the default `T` to the smallest value that meets 3%, and bring the
   windowed scan and device staging into stage one if `T` would exceed 10 ms.
6. **Positions lost when the ring fills** (A2 and A3 settings, from DROP_CLAIM per delivery). Rule:
   below 5% of `C` per delivery -> nothing. Above -> limit word.
7. **ptxas on the four llama.cpp kernels with the routed code**: registers, frame, warps per SM.
   Rule: 48 / 8 / 36 / 48 warps per SM unchanged -> gate inline. A lost step on any kernel -> gate in the
   function for that build.
8. **Read once on the board:** the memory sync domain count (must be 1); whether `cuMemAllocHost`'s host
   pointer equals `cuMemHostGetDevicePointer`'s result (decides which sentence the staging read rests
   on); whether `atom.acquire.gpu.global.cas.b64` with a register comparand and
   `st.release.gpu.global.b64` assemble inside a `.func` at the module's target.

Order: 8, 3 (protocol alone), 1, 2, then 7, 4, 5, 6 on a built prototype.

---

## 14. Decisions that are the user's

1. A new declared type (1534, this design's position) or a changed 1527.
2. Policy when full: keep the oldest (position); overwrite-oldest later as the tool's choice, or never.
3. Loss channel: status keys on the map itself and batch markers (position); a companion ARRAY as 1533;
   a stats symbol as gpu_ext; `lost_cb` once a perf presentation exists.
4. Ordering promise: total reservation order per process with late records marked (position), or a
   weaker statement that leaves room for per-SM rings without a second design change.
5. Consumer API: the existing symbol plus a v2 symbol (position); when and whether a standard libbpf
   presentation is built; requirement 5's "per-CPU semantics" has no counterpart in one ring.
6. Return codes: negative errno (position) or today's positive codes.
7. Defaults: `C` = 32,768 slots, `T` = 2 ms, `Q` = 2 ring payloads, 4 process slots; and whether record
   maps deliver inside synchronize calls by default (complete at A9, +0.14-0.15 ms per synchronize).
8. Whether the classes of section 6.4 (killed process, failed exit delivery) are acceptable as visible
   states without a count, or in-call delivery is required to bound them.
9. After check 1: one ring per process or one per SM as the default.
