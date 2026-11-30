# Bounded record rings for GPU probes: synthesized design (2026-11-30)

One recommended design, synthesized from six designs (`switched-buffers.md`, `chunk-pool.md`,
`single-ring.md`, `host-payload.md`, `lane-slot-owned.md`, `consumer-first.md`, all read completely)
and four judgements (correctness, cost, buildability, reader side). Design only: nothing was built,
nothing was run on the GPU, no git ref was touched. This file is the only file written.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`P` = `/home/jetson/src/bpftime-proto-70f7` (tip 004216068), `F` = `W/proto/recdesign/facts`.
`MM` = `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`,
`RT` = `P/attach/nv_attach_impl/nv_thread_local_routing.cpp`,
`TR` = `P/attach/nv_attach_impl/trampoline/default_trampoline.cu`,
`MH` = `P/runtime/src/handler/map_handler.cpp`.
Quote numbers (P1-P91, G1-G18, D1-D9, X1-X2) are those of `F/basis.md` section 1.

Tags. [computed] = my arithmetic on cited figures, formula given. [estimate] = a figure nobody
measured. [inferred] = a derivation from quoted text. [reading] = the text supports the step but
does not say it. [verified] = I opened the cited line for this document. A figure taken from a
design or a judgement whose source I did not open is listed in section 12.4.

Words used here, each defined once:
- **stream map**: the new declared map type (1534).
- **producer**: one application process with an agent. It owns one device block, one staging
  buffer and one queue.
- **shard**: one reservation word with two buffers in the device block.
- **lap**: one use of a buffer, from the reader operation that offers it to writers until the
  reader operation that takes it away again.
- **seal**: the reader's atomic operation on the reservation word that ends a lap.
- **take**: the reader's atomic operation on one slot's commit word that moves the slot's record
  out and counts it.
- **pass**: one run of the reader: a switch kernel, a scan kernel, then CPU work of the agent thread.
- **credit**: free bytes in the producer's queue, read by the agent before a pass.
- **attempt**: one helper-25 call.

What is whose. The base protocol is `switched-buffers` (the one design in which the correctness
judge found no interleaving that loses, tears, duplicates or miscounts). The reader's contract is
`consumer-first` (the reader-side and buildability judges' first choice). Three parts are **this
synthesis's own combination and were seen by no judge**: lap bits inside the reservation word
(2.3), the take by compare-and-swap with a per-buffer count of takes (4.4), and "quiet" defined as
that count equal to the sealed count (4.5). They are marked where they appear and are in both
protocol checks (C3, C6).

---

## 1 Summary

- **Writer** (helper 25, routed, per lane, no warp collective, no loop, no wait): one strong load
  of the shard's reservation word as a hint; one `atom.acq_rel.gpu.global.add.u64` on it, which
  returns the open buffer, its lap bits and the slot index in one read-modify-write; plain 8-byte
  stores of the record; one `st.release.gpu` of the slot's commit word. A full or closed word seen
  by the hint costs one `red` on a counter sharded by (SM, lane) and nothing else.
- **Reservation word**: `count` in bits 63-16, `lap` in bits 15-4, `closed` in bit 3, buffer index
  in bits 2-0. A carry out of `count` leaves the word, so no overflow can change which buffer is
  selected.
- **Reader** (two kernels on the agent's existing delivery stream): the switch kernel seals a
  shard with one exchange on the reservation word (the old `count` is the lap's exact attempt
  count) and offers the other buffer in the same step; the scan kernel acquires every commit word
  below the sealed count, copies committed records to staging and takes each with a
  compare-and-swap. A reserved, uncommitted slot is skipped and looked at again in later passes;
  the reader never waits. A buffer is offered to writers again only when every slot reserved in
  its last lap was taken.
- **Hand-over**: scan kernel -> staging -> agent thread after a successful query of its own stream
  -> a single-producer, single-consumer queue in the shared segment -> the tool. The tool never
  reads memory the GPU writes. A shard is sealed only if the queue has room for a whole buffer, so
  nothing is dropped on the CPU side; a slow or absent consumer becomes counted drops at the
  writer, at the dropped-attempt price.
- **Accounting**: every attempt performs exactly one atomic count (the reservation word, or one
  counter). All terms are cumulative status words readable with plain `bpf_map_lookup_elem` on the
  map and repeated in band. The one class without a count is a killed process: visible, bounded
  for records, unbounded for drops, with no time window claimed.
- **Memory** for A1 (16-B records, one shard, one producer): 3.78 MiB in all at the default
  (two launches per buffer, one missed pass tolerated); 1.91 MiB if a pass completes in every gap
  between two launches, which also needs the server floor lowered from 32,768 to 16,384 entries
  [computed, 2.6].
  Today's map for that run is 204.0 MiB, and kernelretsnoop's declaration at the same grid would
  be 8,268 MiB ([verified] `R/rec-current-20261128/README.md:194, 217`).
- **Expected cost** [estimate, section 8; nothing measured in this combination]: kept record
  5-10 ns for one record per warp leader, 0.7-1.8 ns per record when every thread writes (today
  87.7-92.0 and 54 ns, [verified] `R/rec-current-20261128/README.md:161, 112`); dropped attempt 0.060-0.068 ns per
  every-thread attempt (today 8.8-16.4 ns per attempt, [verified] `R/rec-current-20261128/README.md:134-135`).
- **Not claimed**: zero drops on A1 without a completed pass per launch gap (first check C4, C7);
  A3 at the probe-alone speed (7-10% below it [estimate]); any drain inside a launch; any latency
  bound; a count after a kill; records through a standard libbpf consumer in stage one.
- **Stage one** is in 11.1; what was rejected and how every break found by the judges was
  answered is in the section "Rejected, and why" (R.1, R.2) after section 12.

---

## 2 Layout

### 2.1 Declaration and derived geometry

```c
struct { __uint(type, 1534);                 /* GPU record stream */
         __uint(key_size, 4);                 /* status key, 7.2 */
         __type(value, struct my_record);     /* S = value_size: largest record, multiple of 8, 8..1024 */
         __uint(max_entries, 32768);          /* records per buffer, all shards together, per producer */
         /* optional: __uint(map_extra, ...)   NSH | NP << 8 | QB << 16 */
} events SEC(".maps");
bpf_perf_event_output(NULL, &events, 0, &rec, sizeof(rec));   /* unchanged call form, F/consumers.md 3.1 */
```

`map_extra` reaches the handler ([verified] `P/runtime/syscall-server/syscall_context.cpp:911`).
`map_flags` is not used for geometry: its low bits have uapi meanings (buildability judge).
Everything below is computed by the syscall server at map creation from the declaration and two
server-side settings, with no CUDA call and no hardware query (the rule 1530-1533 follow,
`F/delivery.md` c2).

| name | meaning | rule | default |
|---|---|---|---|
| `S` | payload bytes per slot | `value_size` | from the declaration |
| `SLOT` | slot bytes | `8 + S` (commit word + payload) | |
| `NSH` | shards per producer | 1 or 8, from `map_extra` | 1, provisional (9, axis 2; decided by C5) |
| `E` | effective entries | `max(max_entries, BPFTIME_GPU_REC_MIN_ENTRIES)`, below 2^24, limited by the byte cap below | floor 32,768 |
| `CAP` | slots per buffer per shard | `E` if `NSH` = 1; `ceil(E * 3 / 16)` if `NSH` = 8 (1.5 times the even spread, the per-launch maximum measured on p32, `F/shardload.md` C.1a) | |
| `QB` | queue size in worst-case buffers | `map_extra`, 2..16 | 2 (decision 11; rule in C8) |
| `Q` | queue bytes | `max(262,144, QB * NSH * CAP * SLOT + 8,192)` | |
| `NP` | producer slots | `map_extra`, 1..16 | 1 (decision 10) |

Byte cap. `BPFTIME_GPU_REC_MAX_MB` (default 64) limits `2*NSH*CAP*SLOT` (device) + `NSH*CAP*SLOT`
(staging) + `NP*Q` (queue). A declaration whose own `max_entries` exceeds the cap makes map
creation fail with `E2BIG`; nothing is halved silently. A declaration that fits but whose floor
does not gets the largest `E` that fits, and status word GEOMETRY reports it. Why a byte cap and
not only an entry floor: migrated declarations carry per-thread meanings (16, 256, 44, 4 entries
in the surveyed tools, `F/consumers.md` 3.1) and kernelretsnoop declares a 1,024-B value for a
56-B record; 32,768 slots of 1,032 B would be 161.28 MiB in all [computed, 2.6], and the cap gives
13,005 entries there [computed: 64 MiB / (5 x 1,032 B)].

`max_entries` therefore means: how many records one buffer holds between two seals, for the whole
device and one producer. Nothing in the geometry reads the launch grid.

### 2.2 Device block (one `cuMemAlloc` per stream map and producer process)

Zeroed on a private stream that is synchronized before the address is published, as 1531 does
(`MM:1419-1437`, cited by four designs). All offsets are functions of (`S`, `NSH`, `CAP`) in one
shared header, `gpu_recstream_layout.h` (the `gpu_devhash_layout.h` rule, `F/delivery.md` c5).

| part | offset | size | written by | read by | access form |
|---|---|---|---|---|---|
| header: version, geometry, `counters_only` flag; fault counts TAKE_FAULT, CHAIN_FAULT, TAG_MISMATCH | 0 | 128 B | CPU once before publication; scan kernel (`red`) | switch kernel | strong, `.gpu` |
| reservation words `W[s]` | 128 + 128 s | 8 B, one per 128-B line | writers (`atom.acq_rel.add`), switch kernel (`atom.acq_rel.exch`, `atom` CAS) | writers and switch kernel (`ld.relaxed.gpu`) | every access strong, 64-bit, `.gpu`, one address |
| reader state `rs[s]` (2.4) | 128 + 128 NSH + 256 s | 256 B | switch kernel; scan kernel (`red` on `done`, one store of `scan_pass`) | switch and scan kernels | strong, `.gpu` |
| counters `ctr[r][c]`, r < 8, c = (`%smid` & 7) << 5 \| `%laneid` | after `rs` | 8 x 256 x 8 = 16,384 B | writers (`red.relaxed.gpu.add`), trampoline (generic `atom.add`) | switch kernel (`ld.relaxed.gpu`) | strong, `.gpu` |
| buffers `BUF[s][b]`, b in {0, 1} | after the counters | `NSH * 2 * CAP * SLOT` | writers (payload plain, commit word `st.release.gpu`), scan kernel (take) | scan kernel (commit word `ld.acquire.gpu`, payload plain) | 4.4, 5.2 |

Counter rows r: 0 FULL (seen by the hint), 1 CLOSED (seen by the hint), 2 SIZE, 3 UNROUTED,
4 NORING, 5-7 spare. The counter shard is (SM, lane) whatever `NSH` is (the 1531 form, `TR:265-277`).

A process that has no producer slot, or whose buffer allocation failed, gets a **counters-only
block**: header, one closed reservation word, `rs`, counters (16,896 B [computed: 128 + 384 +
16,384]). Its routed calls are only a count in row 4 (3.3).

### 2.3 The reservation word (64 bits) [the lap field is this synthesis's own]

```
bits 63-16  COUNT   reservations made on the word since the reader last wrote it (may pass CAP: overshoot)
bits 15-4   LAP     low 12 bits of the open buffer's lap number; written only by the reader
bit  3      CLOSED  1 = no buffer is open
bits 2-0    BUF     index of the open buffer (0 or 1 in stage one)
```

- All-zero (the allocation's state) means open, buffer 0, lap 0, nothing reserved.
- A writer adds `0x10000`. The reader is the only writer of bits 15-0.
- **Bit order** (from `host-payload`, required by the correctness judge): a carry out of COUNT
  leaves the word at bit 63. No number of adds can change BUF, CLOSED or LAP.
- **Width**: a wrap of COUNT to 0 would hand out slots of the same buffer twice. It needs 2^48
  adds on one shard between two reader operations: 31.4 hours at A3's whole-device peak of 2,490M
  attempts/s ([verified] `R/rec-current-20261128/README.md:245`) aimed at one shard [computed: 2^48 / 2.49e9 s]. The reader lowers
  an overshooting COUNT to CAP on every pass, in every state (4.3, CLAMP). 5.5 gives the
  [inferred] bound on overshoot that does not depend on the reader running.

### 2.4 Reader state `rs[s]`, a slot, staging, the queue

Reader state per shard (device memory, touched only by reader kernels): `epoch` (64-bit, laps
started on this shard; the consumer's order key), `open` (buffer index), `closed`, `hold`,
`heldq`; per buffer b: `state[b]` (FREE / ACTIVE / RETIRED), `lap[b]` (64-bit), `n[b]` (slots
reserved in its last lap, at most CAP), `done[b]` (slots taken so far), `ep[b]` (the epoch of
that lap); the scan job `job_pass`, `job_buf`, `job_kind` (NONE / FIRST / RESCAN), written by the
switch thread and only read by the scan kernel; `scan_pass` (pass number of the last scan that
ran, stored by one scan thread, read by the switch thread of a later pass); cumulative counts
`reserved`, `over_burst`, `over_queue`, `over_pending`, `closed_cur`, `late`, `seals`,
`exit_lost`. The counts are cumulative on the device so that a staging header that is never read
loses nothing (LTTng's rule, `F/external.md` 11.2 item 6, as cited by `single-ring`).

A slot:

```
word 0   commit word. 0 = not committed in this lap (zero fill, or taken by the reader).
         committed:  1 << 63 | LAP << 44 | words << 32 | i
                     LAP = the 12 lap bits the reservation returned, words = record bytes / 8 (1..128),
                     i = the slot's own index
word 1.. payload, S bytes, 8-byte words
```

Slot address: `BUF + (((2 s + b) * CAP) + i) * SLOT`.

Staging (one per stream map and producer): per shard a 128-B header (pass number, the row of 4.3
that was taken, the job's kind, buffer, lap, epoch and `n`, the cumulative counts of `rs[s]`, a
peek of the reservation word); counter sums by (row, SM), 8 x 8 words; the three fault counts;
then per slot of one buffer per shard a tag word and the payload (`NSH * CAP * SLOT`). Where
staging lives is decided by a board fact (4.6): pinned host memory written by the scan kernel, or
device memory followed by a stream-ordered copy.

Shared segment (CPU memory, built by the server at map creation):

| part | size | written by |
|---|---|---|
| map header: geometry, consumer claim, map-level status words (64) | 4,096 B | server; consumer; agents |
| per producer slot: claim (open-file-description lock, as 1533's), `prod_pos`, `cons_pos` on separate lines, 64 status words | 4,096 B | the owning agent; `cons_pos` and CONSUMED by the consumer |
| per producer slot: the queue | `Q` | the owning agent only |

Frames in the queue are 8-byte aligned and never wrap; a PAD frame fills the end (the rule of
bpftime's CPU ring buffer, `P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:352-373`,
`F/consumers.md` 1.1):

```c
struct frame { u32 len;            /* bytes with this header, multiple of 8 */
               u16 kind;           /* 1 DENSE, 2 SPARSE, 3 LOSS, 4 STATE, 5 PAD */
               u16 flags;          /* 1 LATE, 2 AT_EXIT */
               u32 shard, count;   /* records, or words for LOSS / STATE */
               u64 seq;            /* pass number of this producer */
               u64 epoch;          /* the shard's 64-bit epoch of these records */
               u32 first_idx, rec_words;
               u64 dropped_after; };   /* 48 B: attempts the reservation word refused after this lap's last slot */
/* DENSE:  count records of rec_words * 8 bytes each, slot indices first_idx .. first_idx + count - 1 of
           that epoch; a DENSE run ends at a hole and where the size in the commit word changes
   SPARSE: count times { u64 commit word (index, words); S bytes }   (a lap with holes; late records)
   LOSS:   the cumulative status words 7-21 of 7.2, u64 each
   STATE:  { new state, pid, generation, final counts } */
```

### 2.5 What a second, third, ... process gets

Each application process claims the next free producer slot and gets its own device block,
staging and queue (a ring belongs to one process: `F/basis.md` step 4; the Orin has no CUDA IPC).
With no free slot (default `NP` = 1) it gets a counters-only block. Its delivery thread sums
**every** counter row of that block (FULL and CLOSED cannot occur there; SIZE, UNROUTED and
NORING can) and adds the differences to the map-level status words with CPU atomic adds, which
any number of processes can do to one word.

### 2.6 Total memory [computed]

```
device  = 128 + 384 NSH + 16,384 + 2 NSH CAP SLOT        (+ the staging formula if staging is device memory, 4.6)
staging = 576 + 128 NSH + NSH CAP SLOT
shared  = 4,096 + NP (4,096 + Q)
```

16-B records (`SLOT` = 24), `NP` = 1, pinned staging:

| setting | `E` | `NSH` | `CAP` | device | staging | shared | total |
|---|---:|---:|---:|---:|---:|---:|---:|
| A1, one launch per buffer, `QB` = 2; needs the floor lowered to 16,384 | 16,384 | 1 | 16,384 | 803,328 B (0.77 MiB) | 393,920 B | 802,816 B | 2,000,064 B = **1.91 MiB** |
| A1, two launches per buffer (one missed pass); also the default floor | 32,768 | 1 | 32,768 | 1,589,760 B (1.52 MiB) | 787,136 B | 1,589,248 B | 3,966,144 B = **3.78 MiB** |
| the same with `QB` = 4 | 32,768 | 1 | 32,768 | 1,589,760 B | 787,136 B | 3,162,112 B | 5,539,008 B = 5.28 MiB |
| the consumer, not the buffer, as the limit at a 2 ms pass (8, A7) | 65,536 | 1 | 65,536 | 3,162,624 B (3.02 MiB) | 1,573,568 B | 3,162,112 B | 7,898,304 B = 7.53 MiB |
| 8 shards, one launch per buffer at 1.5 times the even spread; floor lowered to 16,384 | 16,384 | 8 | 3,072 | 1,199,232 B (1.14 MiB) | 591,424 B | 1,196,032 B | 2,986,688 B = 2.85 MiB |
| 8 shards, two launches per buffer | 32,768 | 8 | 6,144 | 2,378,880 B (2.27 MiB) | 1,181,248 B | 2,375,680 B | 5,935,808 B = 5.66 MiB |
| 56-B records, default floor | 32,768 | 1 | 32,768 | 4,211,200 B | 2,097,856 B | 4,210,688 B | 10,519,744 B = 10.03 MiB |

Other variants [computed]: staging in device memory adds one staging size to the device (4.53 MiB
in all for the second row); `NP` = 4 gives 8.32 MiB for the second row. Out of the box the floor
is 32,768, so a declaration of 16,384 entries gets the second row; the first and the fifth row
need `BPFTIME_GPU_REC_MIN_ENTRIES=16384` on the server.

Two things the table concedes. (1) Only one of a shard's two buffers takes records between two
seals, so the device holds twice the usable burst; a single reused ring holds the same burst in
half the device memory (`single-ring` 2.4), which is the reason it stays the documented fallback
(C1) and writer-driven advance over more buffers stays on the later list. (2) The 8-shard rows
rest on an allowance, not a bound: RoPE-K's per-launch maximum per SM is unmeasured (known floor
2,057 against 2,048, `F/shardload.md` C.1c). The one-shard rows need no allowance, because a
launch's 16,384 records fit one buffer whatever their placement.

---

## 3 Writer path

### 3.1 What reaches the device function

The routing pass rewrites a helper-25 call block whose map (param1) and size (param4) are
constants at patch time, the form of all seven surveyed tools (`F/consumers.md` 3.1, 3.2), into a
call in the existing `devhash_call` form ([verified] `RT:822-837`):

```
call (ret), __bpftime_recstream_emit, (base, geom, ptr)
```

`base` and `geom` are 64-bit immediates (`geom` = `CAP` | log2 `NSH` << 24 | `S`/8 << 32 | record
words << 40). `ptr` is the probe's own param3 register passed through unchanged (the address of
the record in the probe's local depot); no stack-slot resolution and no forwarding of record words
is needed (from `consumer-first`; the pass's forwarding rule handles one 4-byte key only,
[verified] `RT:479`, found by the buildability judge). `ctx` and `flags` are not read,
as today. The function text is sm_70 PTX placed before the module's first function
([verified] `RT:1838-1853`, the S7 rule).

Decided at patch time, with no run-time test:
- size larger than `S`, or not a multiple of 8: the block becomes
  `call (ret), __bpftime_recstream_count, (base, 2)`: one `red` in row SIZE, return -E2BIG.
- size at most `S`: accepted; the size travels in the commit word (answers the reader-side
  judge's break against `consumer-first`, where any size other than `S` was a 100% counted loss).
- a counters-only block in this process: `__bpftime_recstream_count(base, 4)`, return -ENOBUFS.

A block that is not plain, or whose map or size is not constant, is **left for the trampoline's
counted refusal (3.4); the pass never throws on it** (buildability and reader-side judges: a throw
leaves the whole fatbin unpatched with a log line only, a silent class).

### 3.2 `__bpftime_recstream_emit`, step by step

| step | PTX-level operation | what it is |
|---|---|---|
| W0 | `s = %smid & (NSH - 1)`; `wa = base + 128 + 128 s`; `c = (%smid & 7) << 5 \| %laneid` | the ids are a hint for spreading only (P88, P89, G14); any value gives a valid shard |
| W1 | `ld.relaxed.gpu.global.u64 %v, [wa]` | strong load, a hint. CLOSED(v): go F2. COUNT(v) >= CAP: go F1 |
| W2 | `atom.acq_rel.gpu.global.add.u64 %o, [wa], 0x10000` | select the buffer and reserve the slot in one read-modify-write; an acquire and a release operation (P8, P9). CLOSED(o): return -EAGAIN. `i` = COUNT(o); `i >= CAP`: return -ENOSPC. Both are counted by the word itself. `b` = BUF(o), `l` = LAP(o) |
| W3 | `slot = BUF + ((2 s + b) CAP + i) SLOT`; per record word k: `ld.u64 %t, [ptr + 8k]`; `st.global.u64 [slot + 8 + 8k], %t` | weak 8-byte stores into a slot only this thread holds in this lap |
| W4 | `st.release.gpu.global.u64 [slot], (1 << 63 \| l << 44 \| words << 32 \| i)` | the commit: this lane's own release for this lane's stores (P29, P30, P33) |
| | return 0 | |
| F1 | `red.relaxed.gpu.global.add.u64 [ctr + (0 * 256 + c) * 8], 1`; return -ENOSPC | counted FULL; the reservation word is not touched |
| F2 | `red.relaxed.gpu.global.add.u64 [ctr + (1 * 256 + c) * 8], 1`; return -EAGAIN | counted CLOSED |

- The reservation form is the one already shipped: `atom.acq_rel.gpu.global.add.u64` ([verified]
  `P/attach/nv_attach_impl/devhash/devhash.cu:132`; 74 occurrences in shipped and built text by my
  grep). `switched-buffers`' `atom.acquire.gpu.global.add.u64` occurs nowhere and is not used.
- One attempt executes exactly one of {W2} or {one counter add}. W1 only steers.
- Selecting and reserving are one read-modify-write (LTTng's offset word, NVBit's sealed head,
  `F/external.md` 11.2 item 4): a thread never holds a buffer choice without a reservation in it,
  so a writer stalled between W1 and W2 across any number of seals gets a slot of whatever lap is
  open at W2, or a refusal the word counted.
- The drop path sits inside the function in stage one (three-argument call, nothing inline): it is
  the form nearest to the six-argument routed call measured at 56 registers on mul_mat_vec_q
  ([verified] `R/hash-build-20261127/s0/S0.2-result.md:22-24`), and no register count exists for
  any helper-25 probe (`F/delivery.md` gap 4). Moving W0, W1, F1 inline is a later step (11.2).

### 3.3 Returns

| return | meaning | counted by |
|---|---|---|
| 0 | reserved and committed. Not a promise of delivery: the reader side is authoritative (6) | the reservation word (`i < CAP`, open) |
| -ENOSPC (-28) | no slot in the open buffer | the word (overshoot), or `ctr` FULL |
| -EAGAIN (-11) | the shard is closed (4.3) | the word while closed, or `ctr` CLOSED |
| -E2BIG (-7) | record larger than `S`, or not a multiple of 8 | `ctr` SIZE |
| -EOPNOTSUPP (-95) | the call could not be routed | `ctr` UNROUTED |
| -ENOBUFS (-105) | this process has counters but no buffers | `ctr` NORING |

Negative errno follows the uapi text and 1533 (`F/consumers.md` 1.5); 1527 keeps its 0-3
(decision 7).

### 3.4 The sm_61-legal fallback in the trampoline

`_bpf_helper_ext_0025` (`TR:529-585`) gets one branch before the 1527 test: for type 1534 with a
non-zero `extra_buffer`, one generic 64-bit atomic add on `ctr[3][c]` and return -95. Nothing
else. A generic `atom.add.u64` is relaxed and `.gpu` by default (P76, P77) and compiles to
`ATOM.E.ADD.64.STRONG.GPU` (`R/step0-checks-20261115/README.md:98`, `F/basis.md` step 1), so it is
morally strong with the switch kernel's loads (P21; state spaces do not matter, P19). The branch
cannot write a record: the reuse chain needs the writer's acquire and the commit needs a release,
and the sm_61-legal stand-ins (`membar.gl`, volatile stores) are a release only under the
`fence.sc` reading (`F/basis.md` step 3). New here: the trampoline's device-only build has only a
32-bit `atomicAdd` shim ([verified] `TR:25-29`), so a 64-bit one is added.

A zero `extra_buffer` cannot occur for an attached program: 6.5.

### 3.5 Expected cost of the writer [estimate until C5; parts and sources]

The six designs priced the same primitives differently; this table uses the cost judge's rules: a
one-lane instruction is paid per warp, about 32 times the per-thread figure (lane-0 fence 1.016
against 1.001 ns per warp for all lanes, `F/basis.md` 4.3); the called function adds
0.0161 / 0.0159 ns per thread on mul_mat_vec_q ([verified] `R/hash-round1-20261126/README.md:47`);
"the call alone 0.87 / 0.23 ns" is inside its 0.89 ns resolution ([verified]
`R/rec-current-20261128/README.md:117`) and is not used.

| path | cost [estimate] | parts |
|---|---|---|
| kept, one record per warp leader | 5-10 ns per record | C4 `nosys` (32-B record by lane 0, gpu release, value-returning `atom` on a device counter shared by 1 to 8,192 warps) 3.22-4.51 ns per warp record, empty kernels (`F/basis.md` 4.6); W1 as a one-lane instruction 1.1-1.2 ns [32 x 0.034-0.037, `F/basis.md` 4.3 last row]; the call about 0.5 ns per warp [32 x 0.016]; upper end from the 48-warps-on-one-SM-word figure 5.57 ns (`F/basis.md` 4.1) |
| kept, every thread, `NSH` = 1 | 1.0-1.4 ns per record | C4 `ar32` (every lane, own gpu fence, `atom` on one shared device counter) 1.04 ns per lane (`F/basis.md` 4.1), a second payload word 0.03-0.09 (`F/basis.md` 4.4), W1 0.034-0.037, the call 0.016 |
| kept, every thread, `NSH` = 8 | 0.7-1.8 ns per record | `red` on one word per SM 0.26-0.27 ns, 32 lanes on a per-warp word 0.275-0.465 ns (`F/basis.md` 4.1), 16 B of stores up to 0.748 ns (4.4), commit 0.03 ns per thread (4.3) |
| dropped, every thread | 0.060-0.068 ns per attempt | strong load with compare 0.034-0.037, `red.global` into (SM, lane) shards 0.010-0.015 (`F/basis.md` 4.1, 4.3; both on tg128 mul_mat_vec_q), the call 0.016. The sum was never measured |
| dropped, one per warp leader | 1.8-2.6 ns per attempt | 32 times the every-thread parts without the call (1.3-2.1) plus the call per warp (0.5) |

None of these is this path on a real kernel: a value-returning `atom.global.add` contended by
shard "was never compiled or timed" there (`F/basis.md` 4.2).

---

## 4 Reader and delivery path

### 4.1 Who runs it and when

The agent's existing delivery machinery in the application process: one thread, one non-blocking
stream, relaxed capture mode, never a synchronize of the stream or the context, waiting by
`cuStreamQuery` every 50 us ([verified] `MM:493-507`; `F/delivery.md` a2). A stream map is a third
registered kind with its own module (two kernels as PTX text at sm_70) and its own `broken` flag
(the 1533 pattern, `MM:433-437`).

| trigger | default | setting |
|---|---|---|
| an application synchronize that no pass has covered (the five hooked calls, `F/delivery.md` a3) | at most one pass per 2 ms | `BPFTIME_GPU_REC_SYNC_GAP_MS` |
| record timer: while the last pass moved records, left pending slots, or held a shard for credit | 2 ms | `BPFTIME_GPU_REC_PERIOD_MS` |
| timer while only counters changed | 20 ms | as 1531 |
| timer otherwise | 200 ms | as 1531 |
| guard on all of the above | no pass earlier than 4 times the previous pass's duration (from `single-ring`) | |
| inside the application's synchronize call, on its thread | off; on with `BPFTIME_GPU_DELIVERY_AT_SYNC` (`MM:468-488`) | |
| at exit (`atexit`, best effort) | closing passes, 6.4 | |

Why the stream has its own 2 ms timer: with the existing triggers alone (2 ms after a synchronize,
20 ms otherwise) `lat` got 1,842-1,845 deliveries per tg128 item against 9,749 synchronize calls,
2.4-2.9 per token [computed: per 768 or 640 tokens], and its longest delivery took 15.9-16.3 ms
([verified] `R/map-model-proto-20261116/README.md:218-221`); graph launches are not hooked
(`F/delivery.md` a3). Whether a timer-driven pass completes inside a 14.3 ms graph replay is
unmeasured (C4). While every shard is held for credit the thread only reads `cons_pos` at each
wake (CPU work) and starts a pass when the credit covers one buffer. Nothing is promised inside a
launch (G3, G1) and no latency bound is promised.

### 4.2 The pass on the CPU side (with `run_mutex` held, `MM:424`)

- **P0, one pass at a time.** If a pass is marked in flight: query the stream. Not ready: the
  timer path counts PASS_TIMEOUTS and returns; the in-call and exit paths keep polling to their
  deadline. **No new pass is enqueued behind an unfinished one and staging is read exactly once**,
  when a later query succeeds. Today a delivery that hits its deadline is simply dropped and
  launched again later ([verified] `MM:679-682`), which is harmless for a read-only snapshot and
  wrong for a reader that takes records; this state is needed once in `deliver_locked`.
- **P1, credit first.** `free = Q - (prod_pos - acquire(cons_pos)) - 1,024 - LATE_RESERVE`. The
  1,024 B hold one LOSS and one STATE frame. `LATE_RESERVE` = sum over retired buffers with
  pending slots of `48 + pending * (8 + S)`. Shards are granted a seal round-robin from a rotating
  start while `free >= 96 + CAP * (8 + S)` each (a whole buffer in the SPARSE form, its worst
  case). Only the consumer frees room, so room seen now is still there when the pass is consumed
  (from both switched designs). No room for the fixed part: a counters-only pass (no grants,
  `late_ok` = 0). **A pass runs on every due trigger whatever the credit**, so the counters keep
  reaching the status words with a slow or absent consumer (the reader-side judge's break against
  `single-ring` and `lane-slot-owned`).
- **P2.** Read the application's synchronize count, before any enqueue (the rule of `MM:612-619`).
- **P3.** Enqueue the switch kernel and the scan kernel back to back, parameters by value: pass
  number, grant mask, `late_ok`, `final`, the scan's thread count `T`. With device staging (4.6)
  also the stream-ordered copy. `T` is twice the records of the last pass, between 256 and
  `NSH * CAP`, in blocks of 256; the scan's loop is strided, so any `T` is correct and an idle
  pass launches one block (the adaptive size the cost judge took from `lane-slot-owned`).
- **P4.** Mark the pass in flight; wait with the caller's deadline. Deadline: the mark stays (P0).
  A launch error on the switch kernel: nothing happened, retry later. A launch error on the scan
  kernel after the switch kernel was enqueued: the CPU reads only headers for this pass and the
  device issues the same job again (4.3 row R). A failed query (any error but NOT_READY):
  READER_STATE = failed, IN_FLIGHT_BOUND = granted shards x `CAP` + late reserve in records; no
  further pass; writers keep counting on the device.
- **P5, consume.** Per shard: check the header's pass number. A FIRST job: walk the tags of slots
  0 .. n-1; the leading run of taken slots of one record size becomes one DENSE frame (one
  `memcpy` when that size is `S`), the taken slots after the first hole or size change one SPARSE
  frame (the CPU has every tag, so mixed sizes cost nothing more); the last frame of the lap
  carries `dropped_after` = that lap's overshoot.
  A RESCAN job: taken slots become one SPARSE frame with the LATE flag. Add the differences of
  the cumulative counts to the status words; if any changed, a LOSS frame goes in front of the
  data frames. One release store of `prod_pos` for the whole pass; status words; release
  increment of DELIVERIES (`MM:689-709`); wake a waiting consumer inside
  `attach_callback_suppression_scope` (the precedent at [verified] `MM:751-755`).
- **P6, SYNCS_COVERED only on a complete pass** (from `switched-buffers` 4.5; `chunk-pool`,
  `lane-slot-owned` and `consumer-first` wrote the word unconditionally). Complete = the scan ran;
  every shard either showed COUNT 0 on an open word, or was sealed and every slot below `n` was
  taken in this pass; no shard is closed, was held, or keeps a retired buffer with pending slots.
  Otherwise SYNCS_COVERED stays and INCOMPLETE_PASSES is incremented.
- **In-call mode** repeats P1-P6 inside the synchronize call while the last pass sealed a shard,
  took a late slot or repeated a job, until a pass is complete, a shard is held for credit, or the
  1 s deadline (`MM:977`) ends. The reader-side judge's rule: loop inside the call, or state A9 as
  conditional; this design does both (8, A9).

### 4.3 The switch kernel (`NSH` + 64 threads; thread s owns shard s and `rs[s]`)

Thread s is fixed to shard s by its thread index, a launch constant (the rule the correctness
judge took from `lane-slot-owned`). Threads `NSH` .. `NSH` + 63 each sum the 32 lane words of one
(counter row, SM) with `ld.relaxed.gpu` into staging.

1. **The last job.** If `job_kind` is not NONE and `scan_pass` differs from `job_pass`, that
   pass's scan kernel did not run: row R.
2. **Quiet test.** For each RETIRED buffer b with `done[b] == n[b]`: `state[b]` = FREE.
3. **Decide and act.** A = the open buffer, O = the other; peek = `ld.relaxed.gpu` of `W[s]`.
   Every seal, close and reopen is one `atom.acq_rel.gpu.global.exch.u64` (fallback in C2); the
   only other reader write of the word is the CLAMP below. The reader is the only writer of bits 15-0, so it knows them without the peek; the peek
   only supplies COUNT for the conditions, and the exchange's old value is the authority for
   every count. First matching row:

| row | word | condition | action | new word | bookkeeping from the old word |
|---|---|---|---|---|---|
| X | open | `final` (exit) | CLOSE | CLOSED, COUNT 0 | as B2; never reopened (row O1 does not apply under `final`) |
| R | any | the last FIRST job did not run | no seal; the same job again | | |
| S | open | O is FREE, COUNT(peek) > 0, grant | SWITCH | open, BUF = O, LAP = `lap[O]` + 1, COUNT 0 | `n[A]` = min(COUNT(old), CAP); COUNT(old) - `n[A]` -> `over_queue` if `heldq`, else `over_burst`; `reserved` += `n[A]`; A RETIRED, `ep[A]` = `epoch`, `done[A]` = 0; `lap[O]`++, O ACTIVE; `epoch`++; `hold` = `heldq` = 0; job FIRST(A) |
| E | open | COUNT(peek) = 0 | nothing to seal | | job RESCAN(O) if O has pending slots and `late_ok` |
| H | open | O is FREE, no grant | HOLD; `heldq` = 1; CLAMP | | clamped overshoot -> `over_queue` |
| B1 | open | O is RETIRED with `done` < `n`, and (COUNT(peek) < CAP and `hold` < 2) or no grant | HOLD; `hold`++; CLAMP; job RESCAN(O) if `late_ok` | | clamped overshoot -> `over_pending` (`over_queue` without a grant) |
| B2 | open | O is RETIRED with `done` < `n`, grant, and COUNT(peek) >= CAP or `hold` >= 2 | CLOSE | CLOSED, COUNT 0 | as S for A (overshoot -> `over_pending`); `closed` = 1; job FIRST(A) |
| O1 | closed | some buffer is FREE, and not `final` | REOPEN | open, BUF = it, LAP = its lap + 1, COUNT 0 | COUNT(old) -> `closed_cur`; `epoch`++; `closed` = 0; job RESCAN(the other) if pending and `late_ok` |
| O2 | closed | no buffer is FREE, or `final` | STAY; when COUNT(peek) > 0, harvest | CLOSED, COUNT 0 | COUNT(old) -> `closed_cur`; job RESCAN of a pending buffer, alternating |

   CLAMP: when COUNT(peek) > CAP, `atom.relaxed.gpu.global.cas.b64 [W], peek, (peek with COUNT =
   CAP)`. On success COUNT(peek) - CAP goes to the row's overshoot count; on failure nothing
   changes and the next pass tries again. A compare-and-swap, so that the clamp never rests on
   the peek being fresh (`host-payload`'s wrap guard); the reserved slots stay exactly [0, CAP).
4. **Publish.** Store the job words; store the staging header (pass, row, job, cumulative counts
   of `rs[s]`, the peek).

At most one scan job per shard per pass, and nothing is sealed while an earlier FIRST job is
unscanned (row R): that is why staging holds one buffer per shard. Closing a full open buffer
(B2) costs the application nothing: attempts on a full buffer are refused either way.

### 4.4 The scan kernel (`T` threads, strided) [the take is this synthesis's own]

Thread t handles the global slot indices g = t, t + T, t + 2T, ... below `NSH * CAP`, with
s = g / CAP and i = g mod CAP. `T` and the geometry are launch constants, so each slot has exactly
one scan thread per kernel whatever any thread reads from memory. The thread reads the job words
of `rs[s]` (written by the switch kernel earlier on the same stream; no scan thread writes them).
Job NONE, or i >= `n[job_buf]`: next index. Otherwise, with b = `job_buf` and L = `lap[b]` & 0xFFF:

```
x = ld.acquire.gpu.global.u64 [slot(s, b, i)]                 // the commit word
if x == (1<<63 | L<<44 | w<<32 | i) with 1 <= w <= S/8:       // committed in this lap
      copy w payload words: ld.global.u64 from the slot, plain store to staging.pay[s][i]
      y = atom.relaxed.gpu.global.cas.b64 [slot], x, 0        // the take
      if y == x:  staging.tag[s][i] = x;  red.relaxed.gpu.global.add.u64 [done[s][b]], 1
      else:       staging.tag[s][i] = 0;  red ... [TAKE_FAULT], 1          // must stay 0
elif x == 0:      staging.tag[s][i] = 0                       // not committed yet, or taken earlier: never wait
elif bit 63 of x is set and its LAP field differs from L:
                  staging.tag[s][i] = 0;  red ... [CHAIN_FAULT], 1         // must stay 0 (5.4)
else:             staging.tag[s][i] = 0;  red ... [TAG_MISMATCH], 1        // must stay 0
```

The thread for (s, 0) also stores `scan_pass[s]` = this pass, a word no scan thread reads. A FIRST
job and a RESCAN job run the same code; they differ only in how the CPU frames what was taken.
The take is a relaxed compare-and-swap (a compiled form: 176 occurrences in shipped and built
text by my grep): the edge to the next lap does not start at the take but runs through this
thread's program order to the end of the kernel (5.3), so no release is needed here; what the
take needs is read-modify-write atomicity, so that a slot can be taken at most once per lap (5.4).

### 4.5 Reserved, uncommitted slots; reuse; a writer that never commits

- The reader **skips** an uncommitted slot and delivers everything else of the buffer in the same
  pass: commits are unordered, as in LTTng (`F/external.md` section 4), so a stalled lane holds
  back only its own record. In-order publication is not used (rejected, R.1).
- The buffer stays RETIRED while `done < n`. Each pass with late room rescans it (all `n` commit
  words: work proportional to the buffer, only while it is blocked); the record arrives in a LATE
  frame with its epoch and index.
- **Reuse.** A buffer is offered again only by SWITCH or REOPEN, only when FREE, and FREE only
  when `done == n` [this synthesis's own form of the quiet test]: the take of every slot reserved
  in its last lap succeeded. Nothing is reset under live writers and no plain store ever touches
  a reservation word.
- **Meanwhile** the shard runs on its other buffer. When that one is full, or after two held
  passes, it is closed, scanned, and reopened in the following pass (B2, then O1): the shard is
  closed for one pass period out of every two to four [computed from rows B1, B2, O1], and every
  attempt that meets the closed word is counted (CLOSED row, `closed_cur`). This is
  `switched-buffers`' cycle; it answers the correctness judge's break against `consumer-first`,
  where one stalled lane stopped a whole producer.
- **A lane that never commits** (its kernel was torn down between W2 and W4) keeps its buffer
  RETIRED for the life of the process; a second such lane in the other buffer closes the shard
  for good (SHARDS_CLOSED, STUCK_SLOTS, every attempt DROP_CLOSED). No slot is ever declared dead
  while the process lives: the only documented proofs that a writer is done are its commit word
  and the end of its kernel, and the agent cannot tie a slot to a kernel. This is final for stage
  one (decision 9); reclaiming needs a commit by compare-and-swap and a quarantine (11.2).

### 4.6 Where staging lives: one rule, decided by a board fact

- If `cuMemAllocHost`'s host pointer equals the device pointer on this board (D5 says "always
  equal" under unified addressing; D6 says the pointers differ for registered memory where an
  attribute is 0, as on the Orin; which holds here is unrecorded, `F/basis.md` step 6): **pinned
  staging written by the scan kernel**, read by the agent after the query. Same address on both
  sides; no alias question; the pattern of 1531-1533 (`MM:1296-1304`) and the buildability
  judge's choice.
- If they differ: **staging in device memory, then `cuMemcpyDtoHAsync` enqueued after the scan
  kernel on the agent's own stream** (from `lane-slot-owned`). A copy ordered after its writer's
  completion is class D (C5 table row 5, `R/step0b-checks-20261116/README.md`, as cited by the
  correctness judge), where a kernel store read through another address rests on P53 and the
  guide's example. It adds one staging size to the device (2.6).
- C4 measures both; a difference in application cost above the resolution overrides the rule only
  in favour of the device variant (fewer readings), never against it.

### 4.7 The budget (A7)

Three first-class parameters with defaults: `E` (records per buffer; at most `E` records leave
the device per pass), the pass period (2 ms), `Q` (how far the consumer may fall behind).
Delivered records per second = min(attempt rate, `E` x completed passes per second, what the
consumer frees). `E` / 2 ms is 16.4M/s at the default floor and 32.8M/s at 65,536 [computed];
whether passes complete every 2 ms inside tg128 is unmeasured (C4). What does not fit stays on
the device and becomes counted refusals there; the application pays the dropped-attempt price,
never a wait. One pass costs the agent two launches and one stream wait; today's one-kernel
deliveries take 113-196 us with the GPU free and 565-682 us behind application kernels
(`F/delivery.md` b5), and the cost of a pass that moves records was never measured
(`F/delivery.md` gap 1).

---

## 5 Memory-model argument

Status of each step is given as the judges used it: documented (the quoted clause says it),
[inferred] (a composition of quoted clauses), [reading]. Nothing in the GPU-side protocol uses a
`membar` as a release or a fence as an acquire (P85).

### 5.1 Conditions every control word meets (`F/basis.md` section 2)

Reservation words, commit words, reader state and counters live in one `cuMemAlloc` block reached
through one device address (`cvta.to.global`, P22, P57); every access is a strong 64-bit
operation with `.gpu` scope (P11, P13, P23); no CPU thread touches the block while kernels run
(the CPU reads staging and the queue only); all forms need sm_70 (P1, P80) and the device text is
compiled for sm_87. One memory synchronization domain is documented below compute capability 9.0
(G9); the count is read at registration and a count other than 1 refuses the type (6.5, C2).

### 5.2 Step by step

| step | guarantee used | status |
|---|---|---|
| W1 hint | P63: "Conflicting morally strong operations are performed with single-copy atomicity." The load returns one whole value some operation wrote (P2). Nothing rests on its freshness: either branch ends in a counted outcome | documented |
| W2 reserve | P75: "Atomically loads the original value at location a into destination register d, performs a reduction operation ... and stores the result"; P78 / P27: two atomics are atomic to each other when each scope includes the other; P14: `.gpu` "also includes other kernel grids invoked by the host program on the same compute device". Adds from any kernel on any stream and the reader's exchange are totally ordered on the word | documented; that the returned values are the running sums, hence distinct (buffer, lap, index) within a lap, is [inferred] from P61, P64-P66 as `F/basis.md` step 1 |
| W2 as acquire | P8: "A memory operation with .acquire or .acq_rel qualifier." (acquire operation); P35, P36. It pairs with the reader's last exchange (5.3) | documented |
| W3 payload | P81: a weak store's effects "become visible to other threads only when synchronization is established by other means": W4 and the scan's acquire. One writer per slot per lap from W2. 8-byte words on both sides (P26 cannot apply) | documented |
| W4 commit | P29, P30: `st.release` is "A release operation on M"; P33: it covers "operations occurring in program order before the first instruction in that pattern", this lane's W3. No warp scope is assumed (P16) | documented, no reading |
| scan acquire | P35, P36 (`ld.acquire`); P46: "A release pattern X synchronizes with an acquire pattern Y, if a write operation in X precedes a read operation in Y in observation order, and the first operation in X and the last operation in Y are morally strong." The payload is read only when the load returned the commit word, i.e. read from W4. Then W3 -> W4 -> acquire -> payload loads is a causality path and the loads cannot return an older write (P70) | documented; the 1533 snapshot's form (`MM:207-209, 275`, `F/basis.md` step 4) |
| take | P75, P78, P64-P66 for `cas`: it reads the write immediately before its own in the word's coherence order. It succeeds only on the commit word W4 wrote; afterwards the word is 0 and nothing writes that commit word again in this lap | atomicity documented; "at most one successful take per slot per lap" is [inferred] (5.4) |
| seal | P79 (`exch`), P78: atomic against the adds; no add is lost or counted twice (the "FINAL STATE: x == 2" litmus, `F/basis.md` step 1), so the old COUNT is the lap's attempt count. With `.acq_rel` it is a release operation (P9) | count [inferred] as `F/basis.md` step 5; release documented |
| counters | `red` and generic `atom` adds against `ld.relaxed.gpu` loads (the 1531 snapshot's argument, `MM:143-147`). Cumulative; a load returns the sum of some prefix of the adds | documented |
| reader state, pass to pass | P48: "Start of a CUDA kernel synchronizes with start of all threads in the kernel. End of all threads in a kernel synchronize with end of the kernel."; P47: "Completion of a task enqueued in a CUDA stream synchronizes with the start of the following task in the same stream"; streams are in-order (G2). In the switch kernel only thread s touches `rs[s]`; in the scan kernel the job words are only read, `done` is only added to, `scan_pass` has one writer | documented |
| staging -> agent | P48, then P52: "Returning cudaSuccess from an API to query a CUDA handle, such as a stream or event, behaves the same as return from the matching synchronization API", P50, P53. Relaxed capture mode, never a context synchronize (D3, G15) | documented for the synchronizing thread (C5 claim 8); that the driver's `cuStreamQuery` carries the edge the text states for the runtime call is a [reading] (D9), shared with 1531-1533; the alias question is settled by 4.6 |
| agent -> queue -> tool | release store of `prod_pos`, acquire load in the other process: CPU shared memory, no NVIDIA text (`F/basis.md` step 7; C5 claim 8; X1, X2 as recommended practice). The tool never maps memory the GPU writes | CPU memory model |

### 5.3 The reuse chain

For a slot of buffer b written in lap j by writer X and again in a later lap by writer Y:

```
X: payload stores  ->(program order, P54)->  X: st.release of the commit word
   ->(synchronizes, P46: the scan read the word X wrote)->  scan thread: ld.acquire
   ->(program order)->  scan thread: payload loads, take, add to done[b]
   ->(P48 end of the kernel, P47 stream order, P48 start of threads; any number of passes)->
   switch thread: atom.acq_rel.exch that offers b again                      [a release operation, P9]
   ->(synchronizes, P46, through observation order P43-P45)->
   Y: atom.acq_rel.add on the reservation word                               [an acquire operation, P8]
   ->(program order)->  Y: payload stores, Y: st.release
```

- X's and Y's stores to the slot are then related in causality order, hence in coherence order
  (P61), so they are not a data race (P25); the scan's loads of lap j precede Y's stores, so they
  cannot have read them (P69); a scan that acquired Y's commit cannot read X's payload (P70).
- Each link is a quoted clause; the composition is [inferred]. Its two non-trivial links are the
  ones `switched-buffers` named and the correctness judge put first among the deciding checks:
  **(a)** the exchange's write reaches Y's read "through an optional sequence of atomic
  read-modify-write operations" (P43, P45), the other writers' adds, so the release synchronizes
  with an add that did not read the exchange's value directly (the argument of round two's hash
  precheck, `R/hash-round2-20261127/README.md:9-28`, `F/basis.md` step 5, with reader and writer
  exchanged); **(b)** P48, P47, P48 order an earlier reader kernel's acquires before a later
  reader kernel's exchange. C1 is the review of these two links on the text, with the fallback
  written down for each.
- First use: the zeroing and its synchronize return precede every launch that can reach the block
  (P49, P50), as for 1531.

### 5.4 Why `done == n` means quiet, and what the lap bits add [this synthesis's own]

- The set of threads allowed to store into buffer b in lap j is exactly the set whose add returned
  (BUF = b, the lap's LAP bits, i < CAP) before the sealing exchange; the exchange closes the set
  and returns its size `n` (5.2 seal). Each member's last operation on the buffer is W4.
- A take succeeds only if the compare-and-swap read the commit word of this lap and this slot
  (lap bits and index are in the compared value). Only the reserver of slot i in lap j writes
  that word, once; the first successful take replaces it by 0; a compare-and-swap reads its
  immediate predecessor in coherence order (P64-P66), so a second take of the same slot in the
  same lap cannot succeed [inferred]. `done[b]` therefore counts distinct slots whose commit was
  acquired, and `done == n` means every member of the set was acquired: by 5.3 every store of
  lap j is causally before the exchange that starts the next lap of b.
- Taking with a plain store and counting on the load would rest the same property on the claim
  that a later scan's acquire cannot return a commit word an earlier scan already consumed (P47,
  P70, P68): the inference the correctness judge found unprotected in `single-ring` ("R4 is an
  unconditional `st.release 0`"). The compare-and-swap makes it a checked property with a counted
  outcome (TAKE_FAULT), and a failed take never raises `done`, so the failure direction is "the
  buffer stays retired", not "the buffer is reused".
- The lap bits answer the correctness judge's third break against `switched-buffers` ("a tag of
  lap i is bit-identical to lap j's"). `F/basis.md` step 3 asks for "a lap or sequence number in
  the word, or the reuse chain"; this design has both. If the chain of 5.3 had a hole and a scan
  were handed a commit word of an earlier lap, its LAP field would differ (the previous lap of
  the same buffer differs by one in a 12-bit field; an exact repeat needs 4,096 laps of that
  buffer with the slot's word untouched, and the word is 0 after every take), the slot would not
  be copied, and CHAIN_FAULT would count it: "measured-only behaviour ... checked at run time
  with a counted fallback" (BRIEF rule 1) applied to the one inferred chain.

### 5.5 Overshoot of COUNT [inferred; this synthesis's own; used only for "COUNT does not wrap"]

`consumer-first` bounded the overshoot by a reading of P63 on the freshness of W1, which the
correctness judge rejected (the model orders, it does not time). Two statements that do follow
from quoted clauses:
- A thread whose own add wrote COUNT >= CAP cannot, at a later W1, read anything older than its
  own write (program order is causality order, P54; P70), so one thread overshoots at most once
  per lap.
- Every thread of a kernel that starts on the same stream after a kernel containing such an add
  completed is causally after it (P48, P47, P48) and reads COUNT >= CAP at W1 (P70) until the
  reader acts. So the adds past CAP in one lap come from the threads of the kernels that were not
  ordered after the buffer filled: per stream, at most the kernel in flight.

For llama.cpp (one stream, largest launch 720,896 threads, `F/shardload.md` C.4) that is below
2^20 against a field of 2^48. An application that launches every kernel on a fresh stream gets no
bound from this; there the bound is the width (2.3) and the clamp (4.3). No selection or
ownership argument uses any of it: a carry cannot leave the COUNT field downwards.

### 5.6 Interleavings considered

"Stall" = the thread stands still for 2.5 ms (`R/step0-checks-20261115/README.md:39`, as cited in
`F/basis.md` step 4) or any other time; no bound is documented (G12).

| # | interleaving | outcome |
|---|---|---|
| 1 | writer stalls between W1 and W2; the reader seals, even several times, even back to the same buffer | W2's result is the only authority: a slot of whatever lap is open, or a refusal the word counted |
| 2 | W1 shows full or closed just after a switch | a counted FULL / CLOSED refusal that a fresher view would have avoided |
| 3 | writer stalls between W2 and W3, inside W3, or between W3 and W4; the reader seals and scans | the slot is below `n`, its commit word is 0, the scan leaves a hole; the buffer stays RETIRED; other slots are delivered; after the commit a rescan takes it, LATE |
| 4 | as 3, and the writer never resumes | 4.5 |
| 5 | the exchange lands between two writers' adds, or among one warp's 32 adds | each add is entirely before or after it (P27); each lane's (buffer, lap, index) is its own |
| 6 | two kernels on two streams write through one shard (A5) | all adds are on one word in `.gpu` scope (P14): distinct slots; each lane commits its own. No busy word, no collision class |
| 7 | the scan reads a commit word while its writer is in W4 | 0 or the whole word (P63) |
| 8 | a committed slot is not yet visible to the acquire (no bound on visibility, `F/basis.md` section 6 item 8) | a hole now, taken later. For kernels a synchronize covered, the API edge (P48, P50, the hook's count, P49) puts W4 before the acquire, which must then return it (P70) |
| 9 | the scan runs while later application kernels write | they write the other buffer or are refused; the retired buffer receives only W3/W4 of slots reserved before the seal |
| 10 | the CPU side gives up waiting for a pass | in flight; no new pass; staging read once, later (4.2 P0) |
| 11 | switch kernel enqueued, scan kernel not | row R: no seal, the same job again |
| 12 | timer thread and an in-call delivery at once | `run_mutex`, the in-flight mark, one in-order stream (G2) |
| 13 | the reader kernels wait behind a long application kernel, or never run beside one (G1, G3) | no seal meanwhile; buffers fill; counted refusals. Nothing depends on the reader's timing for correctness |
| 14 | the consumer stops, or was never started | no grants; rows H and B1; counters still summed and delivered every due pass |
| 15 | `%smid` changes between W0 and later steps (P89) | the shard was chosen once; every later address comes from W2's result |
| 16 | a scan is handed a commit word of an earlier lap | not copied; CHAIN_FAULT (5.4) |
| 17 | a take fails | TAKE_FAULT; the record is not delivered and `done` is not raised; the buffer stays retired |
| 18 | the owner is killed between a scan and the queue copy | 6.4 |
| 19 | fork | the child owns no delivery state (`MM:459-463`, as cited by two designs); its programs are those of a process without a slot |
| 20 | a second process time-slices the GPU | writers and reader kernels of this context may stand still: covered by 3, 13 |

### 5.7 Wrap of every counter

| word | width | bound |
|---|---|---|
| COUNT | 48 bits | 2.3, 5.5; a wrap could duplicate slots of the open buffer, never select another buffer |
| LAP in the word and in the commit word | 12 bits | written only by the reader; compared only as a run-time check (5.4), never for ownership |
| BUF, CLOSED | 3 + 1 bits | written only by the reader |
| `epoch`, `lap[b]`, pass number, counters, status words, `prod_pos`, `cons_pos` | 64 bits | counts of real events |
| index and words in the commit word | 32 + 8 bits | `CAP` < 2^24 (`E` < 2^24), `S` <= 1,024 |
| `done[b]` | 64 bits | reset to 0 at each seal of b; at most `n[b]` by 5.4 |

### 5.8 What is not from a document

- Readings: the driver's query carrying the runtime call's edge (D9); if staging is pinned and the
  pointers turn out to differ and the device variant is not used, the staging read (4.6 removes
  this case).
- Inferences: distinct reservation values and exact seal counts from read-modify-write atomicity;
  the reuse chain of 5.3 as a composition; "taken at most once" (5.4); the overshoot bound (5.5).
- Measured-only behaviour, used for performance only: the ids spreading load; reader kernels
  running beside application kernels; ptxas possibly folding a warp's adds into one atomic
  (`F/basis.md` section 6 item 14); stalls being rare.
- Not covered by any text: two processes (each has its own block; they meet only in CPU shared
  memory); a killed process.

---

## 6 Accounting

### 6.1 The identity

Every attempt performs exactly one counting operation, each atomic:

| the attempt ends in | counted by | status word |
|---|---|---|
| W2 with index < CAP on an open word | the reservation word (part of `n` at the seal) | RESERVED |
| W2 with index >= CAP on an open word | the word (overshoot at a seal or a CLAMP) | DROP_FULL_BURST, _CONSUMER or _PENDING |
| W2 on a closed word | the word (harvested at REOPEN or STAY) | DROP_CLOSED |
| F1, F2 | `ctr` FULL, `ctr` CLOSED | DROP_FULL_*, DROP_CLOSED |
| the size check, the trampoline branch, a process without buffers | `ctr` SIZE, UNROUTED, NORING | DROP_SIZE, DROP_UNROUTED, DROP_NORING |

```
ATTEMPTS  = RESERVED + OPEN + DROP_FULL + DROP_CLOSED + DROP_SIZE + DROP_UNROUTED + DROP_NORING
DROP_FULL = DROP_FULL_BURST + DROP_FULL_CONSUMER + DROP_FULL_PENDING
RESERVED  = ENQUEUED + PENDING + IN_FLIGHT + DROP_EXIT_QUEUE_FULL + LOST_PENDING_AT_EXIT
ENQUEUED  = CONSUMED + (records still in the queue)
```

ATTEMPTS is published as a status word (from `host-payload`): it is the sum of the right-hand
side of its line, each term of which is one exact count. IN_FLIGHT is different: the records a
pass has taken but the CPU has not consumed yet are known to the reader only as a flag and a
bound, and they enter the published RESERVED when that pass's header is consumed; the third
line is therefore exact whenever no pass is in flight. A count that is independent of the design
comes from the tool's own counter of return codes (as `W/proto/rec/pt_rec.bpf.c:133` does, cited
by `consumer-first`; not opened by me). "Delivered" means ENQUEUED: in the queue, which outlives the application.

### 6.2 Where each term is counted and how it reaches the reader

| term | counted by | exactness | reaches the reader |
|---|---|---|---|
| RESERVED | switch thread: `n` of every seal | exact (5.2 seal) | status word, cumulative |
| OPEN | the switch thread's peek of open words | a gauge, exact at the read | status word; becomes RESERVED at the next seal |
| overshoot part of DROP_FULL | switch thread, at the seal or the CLAMP, attributed there: `over_queue` if the shard was held for credit since its last seal, `over_pending` if its other buffer was pending, else `over_burst` | exact, and exactly placed: each record frame carries its lap's `dropped_after` (from `switched-buffers`) | status words, LOSS frames, the frame header |
| hint part of DROP_FULL | `ctr` FULL, split by the agent per pass: the difference since the last pass goes to the reason of the shard's last row (H: consumer, B1: pending, else burst) | the sum is exact; the split is by interval | status words, LOSS frames |
| DROP_CLOSED, _SIZE, _UNROUTED, _NORING | the word while closed; `ctr` rows 1-4 | exact | status words, LOSS frames |
| ENQUEUED, LATE_RECORDS | agent: taken tags copied into the queue | exact | status words; the frames themselves |
| PENDING | `n[b] - done[b]` over retired buffers | exact gauge | status word; 0 when quiet |
| IN_FLIGHT | a pass enqueued and not yet consumed | a flag and a bound in records (granted shards x `CAP` + late reserve) | PASS_IN_FLIGHT, IN_FLIGHT_BOUND |
| DROP_EXIT_QUEUE_FULL, LOST_PENDING_AT_EXIT | agent, exit passes only (6.4) | exact | status words, STATE frame |
| CONSUMED | the consumer | exact | status word written by the consumer |

Self-check (from `single-ring`): at every complete pass the agent compares two independent
records of the takes, the sum of `done` on the device and the number of taken tags it copied.
The largest difference ever seen is status word UNACCOUNTED_MAX and must be 0; a non-zero value
falsifies the design in the field. With `NSH` = 8 the (SM, lane) counters give the per-shard
split directly.

The identity is exact at any quiescent point (no application kernel running and one complete
pass after it, for instance inside a synchronize call with in-call delivery) and after a completed
exit delivery. Between such points each word is a true count of a slightly different instant.

### 6.3 What is kept under loss

Between two seals a shard keeps the first `CAP` reservations and refuses the rest (keep the
oldest, drop the new). Under sustained overload (A2, A3) the kept records are therefore **not a
uniform sample**: they are the records reserved first after each seal. `dropped_after` says how
many attempts each lap refused, not which. A tool that assumes uniform loss will be wrong; the
other policy is a later stage (decision 3).

### 6.4 Exit, kill, a pass that never completes, a slot that changes owner

- **Exit handler ran** (best effort: CUDA calls after `main` are undefined, `MM:889-894`,
  `F/delivery.md` a6). Closing passes with `final`: every shard is closed, grants are forced, the
  scan is repeated while PENDING > 0 until the existing deadline. Staged records that fit go into
  the queue; the rest are DROP_EXIT_QUEUE_FULL; slots still pending are LOST_PENDING_AT_EXIT. A
  counting pass harvests the closed words. A final LOSS frame and a STATE frame (EXITED, final
  counts) go into the reserved 1,024 B. EXIT_DELIVERY = 1 only when both the closing and the
  counting pass completed; then the identity closes exactly.
- **No exit delivery** (kill, `_exit`, crash). The status words are those of the last consumed
  pass. STATE becomes DIED when the consumer's poll, or the next agent that claims the slot,
  finds the claim lock released without EXIT_DELIVERY (1533's open-file-description lock,
  released by the kernel at exit and kill; [verified] that 1533 claims by OFD locks,
  `P/runtime/src/bpf_map/gpu/README.md:168`). **The identity is then not exact.** Unknown and
  declared: the attempts after the last consumed pass. Its stored part is at most
  `3 * NSH * CAP` records (both buffers of every shard and one staging buffer; 98,304 at the
  default floor [computed]); its dropped part has **no bound** (a full shard counts refusals at
  the application's attempt rate). No time window is claimed: the reader-side judge struck
  `single-ring`'s "one scan period" and `lane-slot-owned`'s "delivery cadence". In-call delivery
  shrinks the term to attempts of kernels launched after the last synchronize, at that mode's
  price.
- **A pass that fails or never completes in a live process** (the correctness judge's accounting
  hole in `switched-buffers`: records taken into staging and never consumed). Declared and
  bounded with its own words: PASS_IN_FLIGHT, IN_FLIGHT_BOUND, READER_STATE. Those records and
  the seal counts of that pass are in staging only: they are in none of the published RESERVED
  and ENQUEUED, and the reader sees them as a bound, not as a term it can sum; no further pass
  is enqueued; writers end in counted
  refusals on the device, which reach the reader only if a later pass (the exit one) runs. If the
  process ends in that state the class is the kill class.
- **A producer slot claimed again after its owner died.** The new owner writes a STATE frame
  (REPLACED, pid, generation), **adds** the dead owner's final words 7-21 to the map-level totals
  and starts its own words at zero; an unfinished batch of the dead owner lies beyond `prod_pos`
  and is overwritten. All cumulative words in the segment are advanced by deltas (from
  `chunk-pool` and `lane-slot-owned`), so no owner's first pass overwrites another's totals (the
  1531 behaviour, `F/delivery.md` a7).
- The queue's content stays readable after the producer is gone.

### 6.5 A process without buffers; no device block at all

- **No free producer slot, or the buffer allocation failed:** a counters-only block (2.2, 2.5);
  every attempt is counted (NORING, or SIZE / UNROUTED); PRODUCERS_NORING counts such processes.
  Its delivery thread registers the map for the counters alone (today the delivery starts only
  when a device copy is registered, `MM:986-996`, found by the buildability judge).
- **Even the 16,896-B block cannot be allocated, or the memory synchronization domain count is
  not 1:** fail closed, by the only route that exists in the code. The runtime pre-pass, where the
  failed allocation is known, adds 1 to map-level PRODUCERS_REFUSED (CPU memory in the segment)
  and leaves `extra_buffer` 0; the routing pass throws for a module that calls helper 25 on such
  a map, which leaves that fatbin unpatched (`P/attach/nv_attach_impl/nv_attach_impl.cpp:1250-1264,
  2580-2588`, as read by the buildability judge; the late path's caller was not read). There are
  then no attempts, and a status word, not only a log line, says why. Conceded: the throw also
  leaves the probes of that fatbin on other maps unattached.
- The module-scope counter of `chunk-pool` and `host-payload` is not used: it needs a registry
  from the attach side to the runtime that does not exist (R.1).

---

## 7 CPU view

### 7.1 What a tool can call, and what each path can carry

| path | what the loader writes | loss channel | basis of its rate | stage |
|---|---|---|---|---|
| status lookups | `bpf_map_lookup_elem(fd, &key, buf)` | is the loss channel | not rate-bound | one |
| batch poll | `dlsym` of `bpftime_syscall_server__poll_gpu_stream`, a loop | in-band LOSS and STATE batches, `dropped_after` per record batch, plus the status keys | today's per-record callback: 43.6M records/s idle, about 19M/s under tg ([verified] `R/rec-current-20261128/README.md:210, 250-251`); the batch form is unmeasured (C8) | one |
| old poll symbol as a shim | unchanged loaders (`kernelretsnoop.c:89-111`, `pt_loader_rec.c:268-330`, `F/consumers.md` 2) | status keys only (the old callback has no room) | the same figures | one |
| libbpf `perf_buffer` | unmodified `perf_buffer__new` / `perf_buffer__poll` | `lost_cb(ctx, cpu, cnt)`: one number, no reason | existing per-record producer entry point 396 ns through a uprobe helper = 2.5M/s [computed in `F/consumers.md` 1.7] | later |
| libbpf `ring_buffer`; records pulled through `bpf()` | | none; about 7M/s (`R/step0-checks-20261115/e6-drain/README.md:28-42`, `F/consumers.md` key facts) | | not planned |

### 7.2 Status keys (standard `bpf()` API)

`bpf_map_lookup_elem(fd, &key, value)` on the stream map writes exactly `value_size` bytes: the
status word in the first 8, zeros after (the 1531 form, `MM:101-110`; the syscall copies
`value_size` bytes whatever the caller passes, [verified]
`P/runtime/syscall-server/syscall_context.cpp:969-970`, so a tool must pass a value-sized
buffer; `chunk-pool`'s and `single-ring`'s `&u64` would overrun for records above 8 B).
`key = 0x40000000 + 256 * p + w` for producer slot p; `key = 0x7FFF0000 + w` for the map-level
words. Keys below 0x40000000 return ENOENT and are **reserved**: a later perf presentation binds
perf fds with updates on keys 0-5 (`F/consumers.md` 1.3), and the reader-side judge found that
`consumer-first`'s status keys 0-5 collided with them. Update, delete and next-key return EPERM
or ENOTSUP in stage one.

| w | producer word | w | producer word |
|---:|---|---:|---|
| 0-5 | DELIVERIES, EXIT_DELIVERY, OWNER_PID, SYNCS_COVERED, SYNCS_AT_EXIT, LAUNCHES_AFTER_LAST_SYNC (as 1531, `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:46-70`) | 22 | PASSES |
| 6 | STATE: 0 free, 1 live, 2 exited, 3 died, 4 reader failed | 23 | INCOMPLETE_PASSES |
| 7 | ATTEMPTS | 24 | HELD_PASSES |
| 8 | RESERVED | 25 | BLOCKED_PASSES |
| 9 | ENQUEUED | 26 | SHARDS_CLOSED (gauge) |
| 10 | CONSUMED | 27 | STUCK_SLOTS (gauge: pending after a covered context synchronize) |
| 11 | OPEN (gauge) | 28 | PASS_IN_FLIGHT (flag) |
| 12 | PENDING (gauge) | 29 | PASS_TIMEOUTS |
| 13 | DROP_FULL_BURST | 30 | READER_STATE |
| 14 | DROP_FULL_CONSUMER | 31 | TAKE_FAULT (must be 0) |
| 15 | DROP_FULL_PENDING | 32 | CHAIN_FAULT (must be 0) |
| 16 | DROP_CLOSED | 33 | TAG_MISMATCH (must be 0) |
| 17 | DROP_SIZE | 34 | UNACCOUNTED_MAX (must be 0) |
| 18 | DROP_UNROUTED | 35 | LAST_PASS_NS |
| 19 | DROP_EXIT_QUEUE_FULL | 36 | QUEUE_USED |
| 20 | LOST_PENDING_AT_EXIT | 37 | GENERATION |
| 21 | LATE_RECORDS | 38 | GEOMETRY (`S`, `NSH`, `CAP`, `E`, `QB` packed) |
| | | 39 | IN_FLIGHT_BOUND (records, while word 28 is set) |

Map-level words: geometry, PRODUCERS_LIVE, PRODUCERS_NORING, PRODUCERS_REFUSED, DROP_NORING and
the SIZE / UNROUTED counts of processes without a slot, the consumer's pid, the sums of words
7-21 over retired owners. The agent writes the words with relaxed atomic stores and
release-increments DELIVERIES last; a lookup acquire-loads DELIVERIES first (`MM:101-116,
689-709`).

### 7.3 Batch poll (new symbol, exported beside the old one)

```c
struct bpftime_gpu_stream_batch {
    uint32_t kind;                 /* 1 records, 3 loss, 4 state */
    uint32_t flags;                /* 1 LATE, 2 AT_EXIT, 4 each record is prefixed by its u64 commit word */
    uint32_t producer, pid, shard;
    uint32_t first_idx, count, rec_bytes, stride;
    uint64_t epoch;                /* (shard, epoch, index) orders a shard's reservations */
    uint64_t seq;                  /* pass number of that producer */
    uint64_t dropped_after;        /* attempts that lap refused after its last slot */
    const void *data;              /* valid until the callback returns; for loss: the cumulative words 7-21 */
};
int bpftime_syscall_server__poll_gpu_stream(int mapfd, void *ctx,
        int (*fn)(void *ctx, const struct bpftime_gpu_stream_batch *b),
        uint64_t max_records, int timeout_ms);
/* returns records handed over; -1 with EBUSY (another live consumer), EINVAL (not a stream map) */
```

Per call: for each producer slot (rotating start), acquire-load `prod_pos`, walk frames from
`cons_pos`, one callback per frame, release-store `cons_pos` after each callback returns. A
consumer that dies inside a callback has not advanced `cons_pos`; its successor gets that frame
again (at-least-once for one frame after a consumer crash, exactly once otherwise). With nothing
to read and `timeout_ms > 0` it waits on the segment's wake-up futex. An idle poll costs `NP` slot
headers and one futex wait, whatever the grid (today 90 us at 16,384 threads and 10.75 ms at
720,896, [verified] `R/rec-current-20261128/README.md:54, 195`). Each call also checks the claim lock of every live slot and turns a
released one into DIED with a synthesized state batch. The loss batch carries cumulative counts
by reason; the difference of two is what `single-ring`'s `lost(producer, reason, count)` callback
would deliver, and a cumulative value survives a batch the consumer never reads.

The old symbol `bpftime_syscall_server__poll_gpu_ringbuf_map` dispatches on the map type (today
it ends in a typed accessor for 1527, [verified] `P/runtime/src/bpftime_shm_internal.cpp:1785`)
and calls `fn(record, record bytes, ctx)` once per record.

### 7.4 Ordering promise

- Within one (producer, shard): frames arrive in epoch order; records inside a frame are in
  reservation order, the order of the atomics on the reservation word, which is a total order of
  the reservation events. One thread's records in one shard are in its program order [inferred:
  P68].
- Flagged exception: a record whose commit was not visible at its lap's first scan arrives in a
  LATE frame with its (epoch, index); a consumer that needs the exact order sorts by it.
- Across shards and across producers: nothing. Per GPU thread: nothing more (a thread's shard may
  change at any time when `NSH` = 8, P88, P89; SM changed in 22.0% of consecutive launches,
  `F/shardload.md` C.3). Time order is the tool's affair: `%globaltimer` in a record is a label
  (P90).
- With `NSH` = 1 the promise is, as a consequence and not as a separate promise, one total
  reservation order per producer process. The promise is worded per shard so that it does not
  have to be withdrawn if C5 moves the default to 8 shards.

### 7.5 Several processes; a slow or absent consumer

- Each application process with a producer slot has its own block, staging and queue; the
  consumer round-robins the slots and every batch names its producer and pid. One consumer per
  map (a claim with a liveness check; a second gets EBUSY).
- Slow or absent consumer: the queue fills (its oldest `Q` bytes stay for a consumer that attaches
  late), credit falls below one buffer, shards are held, writers are refused at W1 / F1 and
  counted, passes continue for the counters. Every such refusal is in DROP_FULL_CONSUMER,
  readable with a plain lookup even if nobody ever polls. The application's cost falls, not
  rises, when the consumer falls behind.

### 7.6 What requirement 5 can honestly mean for a stream (from `consumer-first` 7.8)

"A defined CPU-side view through the standard `bpf()` API, ideally per-CPU map semantics"
(`F/consumers.md` summary 9):
1. Accounting and state: yes, through `bpf()` itself, at any rate, whether or not a consumer runs.
2. Records through a standard consumer: only for A1-class rates (1.74M records/s on average
   [computed: 16,384 per 9.4 ms]), later, and only if C8 shows the adapter carries that. In Linux
   a perf stream is not read through `bpf()` either.
3. Above that: the bpftime batch poll.
4. "Per-CPU semantics" does not transfer: a perf event array's key would be a delivery lane (6 on
   this board), not a hardware position (`F/consumers.md` design consequences).

What stage one fixes for the later perf presentation, and what it does not: the key space below
0x40000000 is reserved for bindings; LOSS frames carry cumulative counts, from which a
`PERF_RECORD_LOST` difference can be formed, including a lone one for a trailing loss (the gap in
`perf_event_handler.cpp:479-527`, `F/consumers.md` 8). Not fixed: the update path with a 4-byte
value on a map whose value is the record, and whether the queue format survives the adapter
unchanged. `consumer-first`'s claim that the queue format is final for that view is not carried
over.

---

## 8 Acceptance cases

Costs are [estimate] from 3.5 and must be replaced by C4 / C5 results. Inputs: records per token
pp512 lane 0: 704; tg128 lane 0: 765,952; tg128 every thread: 24,510,464; p32 every thread:
705,536 per run [computed from `F/shardload.md` C.4; 4,233,216 records in 6 runs, [verified] `R/rec-current-20261128/README.md:157`]. Passes per token on tg128: two
branches, because nothing measured says which holds: **(i)** a pass completes every 2 ms, 10.7 to
10.9 per token of 21.4-21.8 ms [computed]; **(ii)** passes complete only as often as `lat`'s
deliveries did, 2.4-2.9 per token ([verified] `R/map-model-proto-20261116/README.md:218-221`).
Today's figures and the probe-alone speeds in the cases below (2,113-2,115 against 2,509-2,521;
9.7 against 45.9-46.7; 0.80-0.84 against 46.7-47.0; 513-519 against 1,350.6-1,353.6 tokens/s) are
from [verified] `R/rec-current-20261128/README.md:46-48, 110-112, 159-161`.

- **A1, pp lane 0.** One shard: a launch's 16,384 records fit the open buffer whatever their
  placement on SMs and warp slots, with no headroom factor. Zero drops needs (a) `E` >= 16,384 and
  a completed pass in every gap between two launches (9.4 ms apart, `F/shardload.md` C.4), or
  `E` >= 32,768, which tolerates one missed pass; and (b) a consumer that frees the queue, 1.74M
  records/s on average. pp512 made 859 synchronize calls per item (`F/delivery.md` a3), one per
  1.4-1.7 ms on average [computed]; how many fall into each launch gap is unmeasured
  (`F/delivery.md` gap 2), and no document promises that a pass completes in a given gap. So zero
  drops are expected and not claimed; a missed pass is a counted DROP_FULL_BURST, never silent
  (C4, C7). **Memory: 3.78 MiB in all for two launches per buffer, which is the default floor;
  1.91 MiB for one launch per buffer, which needs a completed pass in every gap and the server
  floor lowered to 16,384; with 8 shards 5.66 and 2.85 MiB** (2.6); today 204.0 MiB. Writer: 360,448 records per
  run x 5-10 ns = 1.8-3.6 ms on 209-210 ms at the probe's zero point (2,433-2,448 tokens/s
  [computed: today's 2,113.0-2,115.1 tokens/s less 704 records per token at 87.7-92.0 ns,
  [verified] `R/rec-current-20261128/README.md:161`]): about 2,389-2,430 tokens/s, 0.9-1.7% under the zero point, against 2,113-2,115 today.
- **A2, tg lane 0.** Loss is certain. Kept: per seal, the first `E` reservations (6.3). Kept
  share at the default floor (`E` = 32,768): branch (i) 46-47% of the attempts (350,000 to
  357,000 per token; the loaded consumer's about 19M/s, 410,000 per token, is just above that);
  branch (ii) 10-12%. At `E` = 65,536: branch (i) the consumer binds at about 54%; branch (ii)
  21-25% [all computed]. Counted: overshoot at the seal, exactly placed by `dropped_after`;
  hint refusals in `ctr` FULL; reasons BURST or CONSUMER. A dropped attempt costs 1.8-2.6 ns
  (today 8.8-16.4, [verified] `R/rec-current-20261128/README.md:134-135`). Application: 765,952 x (kept share x 5-10 ns + the rest x 1.8-2.6 ns) per
  token on 21.4-21.8 ms: 40.9-43.4 tokens/s at a 10-12% share, 37.9-41.8 at 46%, 42.1-43.9 with
  no consumer at all, against 45.9-46.7 for the probe alone and 9.7 today.
- **A3, tg every thread.** The drop path is the hot path: 24,510,464 x 0.060-0.068 ns = 1.47-1.67
  ms per token. Kept: at most `E` per completed pass, 0.3-0.4% of the attempts in branch (ii)
  and 1.4-1.5% in branch (i) at the default floor. Together **42.2-43.9 tokens/s, 7-10% below
  the probe alone (46.7-47.0), against 0.80-0.84 today**. Each 0.01 ns on the drop path is
  0.245 ms per token, 1.15% [computed]. It is not "at the probe-alone speed" and is not claimed
  to be (decision 13). Every attempt is in the reservation word or in one of two counter rows.
- **A4, p32 every thread.** 705,536 x 0.7-1.8 ns = 0.5-1.3 ms on 23.6-23.7 ms: 1,282-1,326
  tokens/s (1,297-1,314 with one shard at 1.0-1.4 ns) against 1,350.6-1,353.6 with the record
  built and not sent, 513-519 today. Delivery: the run produces about 28.7M records/s for 24.6 ms
  [computed at 1,300 tokens/s]; launches follow each other every 718 us at llama.cpp's own pace
  (`F/shardload.md` C.1d), 2.8 launches or 45,600 records per 2 ms. At the default floor the
  device passes 16.4M/s, so about 57% is delivered and the rest is counted DROP_FULL_BURST. All
  delivered needs `E` = 65,536 (three launches between two seals) **and** a queue that absorbs
  what a 19M/s consumer cannot take during the run, about 238,000 records or 3.8 MB in dense
  frames: `QB` = 3 at that `E` (4.7 MB), or a consumer above 28.7M/s. `consumer-first`'s "the
  default does both" assumed a queue of four buffers and does not hold with two.
- **A5, two streams through one shard.** Interleaving 6: every attempt gets its own slot or a
  counted refusal; nothing torn; no busy-word class (today 19.1% / 48.0% counted, or 27.9% lost
  and 1.2% torn without the busy word, [verified] `R/rec-current-20261128/README.md:57-59`). Cost: the single-stream figures; the two
  kernels' adds serialize on the shard's word.
- **A6, no silent class.**

  | class | outcome |
  |---|---|
  | thread index | not used anywhere: no class |
  | record larger than the slot, or not a multiple of 8 | DROP_SIZE, decided at patch time, counted per attempt; a smaller record is delivered with its size |
  | declaration too large | creation fails with `E2BIG`; a floor that does not fit is lowered and reported in GEOMETRY |
  | buffer full between two seals | DROP_FULL_BURST |
  | slow or absent consumer | DROP_FULL_CONSUMER; the counters keep advancing without a consumer |
  | reserved slot not committed in time | delivered LATE; DROP_FULL_PENDING / DROP_CLOSED for what its shard refuses meanwhile; at exit LOST_PENDING_AT_EXIT |
  | non-constant map or size, block that is not plain | DROP_UNROUTED (never a throw) |
  | no producer slot, no buffers | DROP_NORING in the map-level words, with that process's SIZE and UNROUTED counts |
  | no device block at all, or more than one synchronization domain | no probe of that fatbin runs; PRODUCERS_REFUSED |
  | a pass that fails or never completes | READER_STATE, IN_FLIGHT_BOUND: visible and bounded, not counted |
  | process exits | exit passes; DROP_EXIT_QUEUE_FULL, LOST_PENDING_AT_EXIT; state EXITED |
  | process killed | state DIED; one declared unknown term (6.4) |
  | second consumer | EBUSY to the second |

- **A7, the consumer is the limit.** Delivered records per second = min(attempt rate, `E` x
  completed passes per second, what the consumer frees). Parameters with defaults: `E` (floor
  32,768), the pass period (2 ms), the synchronize gap (2 ms), `QB` (2), the 20 / 200 ms timers,
  the poll's `max_records` and timeout. Stated plainly: at the default floor and a completed
  pass every 2 ms the device budget is 16.4M records/s, just below the loaded consumer's about
  19M/s, so the buffer binds slightly before the consumer; `E` >= 38,000 at 2 ms (for instance
  65,536, 7.53 MiB) moves the limit to the consumer [computed]. In branch (ii) the buffer binds
  at every setting in the table. Idle consumer: `NP` headers and one futex wait; idle agent: two
  one-block launches per 200 ms; neither depends on the grid.
- **A8, memory.** 2.6: set by `E`, `S`, `NSH`, `QB`, `NP` and capped in bytes; the only
  hardware-sized part is the 256 (SM, lane) words per counter row. No term contains the grid.
- **A9, end of run.** Delivered for certain: every record of the kernels an application
  synchronize waited for, once a complete pass whose switch kernel was enqueued after that
  synchronize has been consumed (P48, P50, then P2 before P3). SYNCS_COVERED reaches the
  synchronize count exactly then. It does not when the queue lacked room, a shard was closed or
  keeps a pending slot, an earlier pass did not finish, or the deadline ended; INCOMPLETE_PASSES
  says so. With in-call delivery the passes run and repeat inside the synchronize call
  (documented completeness, when it completes); its floor is 0.14-0.15 ms per synchronize on
  tg128, +4.6 to +4.7 points, measured for a 2,080-B delivery ([verified]
  `R/map-model-proto-20261116/README.md:38, 221`), and a pass that moves records is unmeasured:
  opt-in. Default mode: the same condition, about one gap plus one pass after the synchronize if
  the process lives that long. Afterwards only the exit handler, best effort. Launches after the
  last synchronize: best effort.

---

## 9 Positions on the eleven open axes

1. **Payload**: device memory, in the slot behind its commit word. A scan kernel copies it to
   staging, the agent copies it into the producer's queue. No registered memory on the write
   path; no copy against a running writer; the tool reads only CPU-written memory.
2. **Shard key**: none (one shard per producer) as the provisional default, (SM) = 8 shards as
   the measured alternative; decided by C5. The judges disagree here (cost: (SM); reader side:
   one word). The tie is broken by A1's "state the memory": only one shard gives a zero-drop
   figure from the grid alone, without the unmeasured per-SM maximum. What one word costs when 32
   lanes of up to 128 warps arrive within 1 us (`F/shardload.md` C.2) is the unmeasured figure
   (proxy 1.04 ns per lane, `F/basis.md` 4.1). Lane and warp-slot keys are not offered in stage
   one (lane-0 records reach 8 of 256 and 384 of 12,288 shards, `F/shardload.md` F.3).
3. **Reservation and commit**: per lane; one `atom.acq_rel.gpu.add` on the shard's word; per-lane
   `st.release.gpu` on a per-slot word; the reader skips a reserved, uncommitted slot, looks
   again every pass, never waits and never declares it dead.
4. **Ring or switched buffers**: two switched buffers per shard; no head or tail. A refusal seen
   by the hint burns nothing; an overshoot burns a position in a buffer that is already full,
   and that position is the count.
5. **Delivery**: the agent's thread; triggers: synchronize hooks (2 ms gap), a 2 ms record
   timer, 20 / 200 ms, optionally in the synchronize call, exit; budget `E` records per pass
   under queue credit; effect on the application and latency unmeasured (C4).
6. **Policy when full**: keep the oldest, drop the new, in stage one for every map.
7. **Loss channel**: reason-split cumulative status words on the map's own fd; in-band LOSS and
   STATE frames; `dropped_after` per record frame.
8. **Ordering**: per (producer, shard) by (epoch, index), late records flagged; nothing across
   shards, producers or per thread.
9. **Consumer API**: status lookups (standard `bpf()`), a batch poll under a new symbol, the old
   symbol as a per-record shim; `perf_buffer` later; requirement 5 in the meaning of 7.6.
10. **Record size**: fixed slots of `value_size`; a record may be shorter (its size travels in
    the commit word); multiples of 8 only.
11. **Type**: a new declared type (1534, free in the enum: [verified]
    `P/runtime/include/bpftime_shm.hpp:150-158` ends the series at 1533); 1527 untouched.

---

## 10 Fit with bpftime

### 10.1 Files that change (line numbers at 004216068)

| file | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-158` | `BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 32` (1534) |
| `P/attach/nv_attach_impl/trampoline/gpu_recstream_layout.h` (new) | the only definition of the block, the reservation word, the commit word, staging and frames, for host, device text, kernels and pass |
| `P/runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.{hpp,cpp}` (new) | the shared object: header, producer slots, queues, status lookup, the polls, claims |
| `MH` | one case in each of the ten switch sites (`F/delivery.md` c3); attributes: key 4, value a multiple of 8 in 8..1,024, the byte cap of 2.1 |
| `MM` | a third registered kind with its own module (switch and scan kernels as sm_70 PTX text) and `broken` flag; the pass of 4.2 with the in-flight state in `deliver_locked`; the counters-only registration; the exit passes; staging |
| `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737` | a pre-pass beside `prepare_device_hash_copies`: claim a producer slot, `cuMemAlloc`, zero, register, write PRODUCERS_REFUSED on failure; never under the binding guard |
| `P/attach/nv_attach_impl/recstream/` (new, as `devhash/`) | `__bpftime_recstream_emit` and `__bpftime_recstream_count` built at sm_70 and shipped as text |
| `RT` and its header | 10.2 |
| `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055` | a descriptor list for 1534; the pass runs when only a stream map exists |
| `TR:71-95, 529-585`, regenerated `trampoline_ptx.h` | the type number; the counted refusal of 3.4; a 64-bit `atomicAdd` shim |
| `P/runtime/syscall-server/syscall_server_main.cpp:744-758`, `syscall-server.version`, `syscall_context.cpp`, `P/runtime/src/bpftime_shm.cpp`, `bpftime_shm_internal.cpp:1775-1794` | the new poll symbol and its chain; the old symbol dispatches on the map type |
| tests | routing tests on PTX text with ptxas; a device test module with a stall between W2 and W4; child-process cases with a consuming child |

### 10.2 What is common to any design and was checked in the code (the buildability judge's eight facts)

1. Helper 25 is skipped by the pass today ([verified] `RT:1099`, `RT:1325`: ids outside 1-3 are
   copied unchanged) and `constant_fd` reads param0 only ([verified] `RT:537-538`). New: accept
   id 25; read the map from **param1** (a register whose single definition is a `mov` of a
   decimal that is the fd of a stream map; never the zero register `ctx` and `flags` share);
   read the size from param4; pass param3's register through.
2. The text insertion is tied to one counter and one blob ([verified] `RT:1840-1851`: the devhash
   functions); a second text needs its own condition at the same place.
3. The pass does not run unless a 1530-1533 map exists ([verified]
   `P/attach/nv_attach_impl/nv_attach_impl.cpp:1054-1055`); one more descriptor list makes it
   run for the new type alone.
4. The trampoline's device-only build has only a 32-bit `atomicAdd` shim ([verified] `TR:25-29`).
5. The old poll symbol ends in a typed accessor for 1527 ([verified]
   `P/runtime/src/bpftime_shm_internal.cpp:1785`).
6. A delivery that hits its deadline is dropped and launched again later ([verified]
   `MM:679-682`); the in-flight state of 4.2 P0 is implemented once.
7. The child-process harness lives in the devhash test and has no consuming child
   (`P/runtime/unit-test/cuda/test_gpu_devhash_device.cpp:2946-3027`, as read by the judge); a
   consumer child is added once.
8. 1534 is free in the enum ([verified] `P/runtime/include/bpftime_shm.hpp:150-158`).

### 10.3 `map_info`, and when the block exists

`map_info` gives a map one pointer, one 64-bit number and three ints (40 B per fd,
`F/delivery.md` c5): `map_type` 1534, `value_size` = `S`, `max_entries` = `E`, `extra_buffer` =
the block's device address (0 = refused, 6.5), `max_thread_count` = `CAP` | log2 `NSH` << 24 |
has-buffers << 32. Every routed immediate follows from these five fields and the layout header;
no further constant memory is used (24,568 B remain, [verified]
`R/step0-checks-20261115/README.md:115`). Routed code carries the
base as an immediate and `map_info` is written once per library load, so the block is made in the
pre-pass, before any CUDA link exists (the 1533 rule, `F/delivery.md` design consequences).

### 10.4 Registers

Known: 32 / 255 / 56 / 32 registers for rms_norm / mul_mat_q / mul_mat_vec_q / RoPE-K with the
model and 48 / 8 / 36 / 48 warps per SM (`F/delivery.md` c8). Not known: the register count of
any kernel with a helper-25 probe (`F/delivery.md` gap 4). The routed call passes three 64-bit
values where today's passes five; a six-argument routed call left mul_mat_vec_q at 56 registers
([verified] `R/hash-build-20261127/s0/S0.2-result.md:22-24`); mul_mat_q is at the limit with 60
spills either way. Checked before building (C2).

### 10.5 Build and test order, and size

The order of the 1533 round: layout header and layout test; the device functions with fault
variants in child processes; then, unlike 1533, the two reader kernels with multi-pass child
tests, because the reader keeps state on the device (stall variant, the launch-error row R); the
segment object, queue and polls with a consuming child; the `MM` kind, credit, in-flight state
and exit passes; routing with ptxas on the assembled module; the trampoline branch; end to end
with `pt_rec`. Size [estimate, from the buildability judge's figures for the two base designs]:
0.7-1.0 of the 1533 round. The writer and the routing change are the smallest of the six
designs; the switch kernel's table and the CPU pass protocol are the large items.

---

## 11 Stage one against later

### 11.1 Stage one (the smallest thing that meets A1-A9 as far as they can be met)

- Type 1534 with fixed slots; geometry from the declaration, `map_extra` and two server settings;
  `NSH` 1 or 8; two buffers per shard; `NP` producer slots.
- The device functions; routing of constant-map, constant-size helper-25 calls by a
  three-argument call; the counted trampoline refusal; negative errno results.
- The switch and scan kernels on the delivery thread; the close, scan, reopen cycle; staging by
  the rule of 4.6; the per-producer queue with credit-gated seals; the in-flight state;
  SYNCS_COVERED only on a complete pass; a pass on every due trigger; the exit passes.
- Counters-only blocks; the fail-closed refusal written by the pre-pass.
- Status keys through `bpf_map_lookup_elem`; the old poll symbol as a shim; the batch poll if C8
  allows it.
- Keep the oldest; one consumer per map.

### 11.2 Later, each with what would trigger it

- **Inline hint and refusal** (W0, W1, F1 before the call): if C2 shows the four kernels keep
  their warps per SM with it and C5 shows it saves at least 0.006 ns per attempt (the rule of
  hash round 1, [verified] `R/hash-round1-20261126/README.md:45-47`).
- **A third reader kernel** that reopens a closed shard in the same pass: if C6 or the field
  shows BLOCKED_PASSES above 1% without an injected stall.
- **More than two buffers with writer-driven advance**: more of the device memory usable between
  two passes, and overwrite-oldest as a policy; first if C4 lands in its branch (b).
- **The per-slot claim** (`single-ring`'s acquire compare-and-swap of the slot word) as the reuse
  edge: only by C1's rule.
- **A lane key** ((SM, lane) or a lane's own word, `lane-slot-owned`'s 0.417 ns pair) as a
  declared option for every-thread tools: if C5 shows 8 SM words above 3 ns per record and more
  than 1.0 ns above the lane's own word (the cost judge's rule).
- **A pool with a bound on the sum** (`chunk-pool`'s idea) if a tool's load proves skewed across
  SMs beyond the 1.5 allowance; it needs the exhaustive exploration that design asked for.
- **The libbpf `perf_buffer` presentation** through an adapter in the consumer's interposed
  `epoll_wait` (the hook exists, `P/runtime/src/handler/perf_event_handler.cpp:740-766, 800-804`,
  `F/consumers.md` 1.3): if C8 shows 1.74M records/s on one core.
- **A companion ARRAY** mirror of the status words (the 1533 binding), for loaders that want a
  separate map.
- **Abandoning a stuck slot** (commit by compare-and-swap, quarantine); several consumers;
  variable record sizes; helper 130; a warp-level reservation with a constructed mask; scanning
  straight into the registered segment (rests on a reading, so only as a checked path).
- **Payload in registered host memory** (`host-payload`): only after its own first check 1 (the
  same routed writer, both placements), and then only in copy mode.

### 11.3 Out of scope

Changing 1527; draining inside a launch; anything that samples or thins records in the tool;
blocking when full; a GPU reader in another process; multi-GPU; `cudaDeviceReset` or a destroyed
context under the delivery (not handled, as for 1531, `F/delivery.md` gaps).

---

## 12 Risks, and what would falsify the design

### 12.1 Weakest points, most serious first

1. **The combination of 2.3, 4.4 and 4.5 was reviewed by nobody.** Lap bits in the reservation
   word, the take by compare-and-swap and the `done == n` quiet test come from this synthesis.
   Falsifiers: a counterexample in C3; any of TAKE_FAULT, CHAIN_FAULT, UNACCOUNTED_MAX above 0 in
   C6 or in the field.
2. **The reuse chain has two composed links** (5.3 a, b). If a reviewer judges (a) a reading, the
   writer needs a per-slot claim (one more atomic per record); if (b), no storage may be reused
   inside a run and two buffers are not enough. C1.
3. **The writer's cost on a real kernel is unmeasured**: a value-returning `atom.acq_rel.add`
   contended by shard was never timed there (its SASS adds `CCTL.IVALL`, `F/basis.md` 4.3), and
   every figure in 3.5 is a sum of parts. Falsifier: C5 above 10 ns per lane-0 record or 2 ns
   per every-thread record.
4. **The drop path is A3's hot path** and its 0.060-0.068 ns is a sum of three figures measured
   separately; each 0.01 ns is 1.15% of A3. Even as estimated A3 is 7-10% below the probe alone.
   Falsifier: C5 above 0.10 ns per attempt.
5. **No pass that moves records was ever timed**, and nothing shows that a timer-driven pass
   completes inside a tg128 graph replay. If passes complete only per replay, A2's kept share at
   the default is 10-12%, A7 is buffer-limited, and designs with more usable capacity per byte
   (a single ring, a pool) would have done better. Falsifier: C4 branch (b).
6. **One word for the whole device** (the provisional `NSH` = 1) is the worst contention key
   (up to 128 warps within 1 us on p32, `F/shardload.md` C.2). If C5 moves the default to 8
   shards, A1's memory rests on an allowance and the per-process total order is gone.
7. **Half of the device memory is usable between two seals** (2.6).
8. **A writer that never commits** degrades its shard for the life of the process, and two close
   it for good (4.5). Counted, visible, not repairable in stage one. A milder form may be common:
   the first scan follows its seal by microseconds, so under load some slots reserved just
   before the seal may not be committed (or not visibly so) yet; their buffer then stays retired
   for a pass and DROP_FULL_PENDING grows. Falsifier: BLOCKED_PASSES above 1% without an injected
   stall (C6, C4). Candidate remedy, judged by nobody: scan the buffer sealed by the previous
   pass before sealing the next, which gives every buffer one pass period to quiesce at the
   price of one period of latency.
9. **A killed process, or a pass that never completes,** leaves a class that is visible and
   bounded for records but not counted (6.4). Only in-call delivery shrinks it.
10. **Readings shared with 1531-1533**: the driver's `cuStreamQuery` edge (D9); one memory
    synchronization domain (read at start-up). The staging alias is removed by 4.6.
11. **The fail-closed route** leaves a whole fatbin unprobed, including probes on other maps
    (6.5), and the late attach path was not read.
12. **The kept records are a biased sample** (6.3).
13. **One delivery thread per process**: a long stream pass delays the same process's 1531 and
    1533 deliveries (one stream, one mutex, `F/delivery.md` a4).
14. **A queue of two buffers** holds a shard as soon as the consumer is about 1.3 buffers behind
    [computed for dense 16-B frames: a dense buffer takes 2/3 of its worst-case reservation];
    `consumer-first` asked for four. C8's rule.

### 12.2 What is deliberately not better than today

A tool whose map or size is not constant at patch time gets counted refusals, not records. One
consumer per map. Stage one's record path is a bpftime-only poll.

### 12.3 Estimates in this file that no first check replaces

The build size (10.5); the in-call cost of a record-moving pass on tg128 (C4 measures thread
mode; in-call is run only if the user wants it as a default).

### 12.4 Figure ledger: what I verified, and what is untraced

Opened by me for this file (path and line are in the text, tagged [verified]): the compiled
atomic forms (grep over `P/attach/nv_attach_impl/devhash/devhash.cu`, `P/runtime/src/bpf_map/gpu`,
`W/step0b/*/build`, `R/hash-round1-20261126/c3/forms.ptx`: no `exch` with a written semantics
other than `.relaxed`, no `atom.acquire...add`; `atom.acq_rel...add` 74 times; `atom.acq_rel...cas`
once; `atom.release...cas` 46 times; `atom.relaxed...cas` 176 times); `devhash.cu:132`;
`syscall_context.cpp:911, 969-970`; `MM:493-507, 679-682, 751-755`; `RT:479, 537-538, 822-837,
1099, 1325, 1838-1853`; `nv_attach_impl.cpp:1054-1055`; `TR:25-29`;
`bpftime_shm_internal.cpp:1785`; `bpftime_shm.hpp:150-158`;
`P/runtime/src/bpf_map/gpu/README.md:168`; `R/map-model-proto-20261116/README.md:38, 218-221`;
`R/hash-round1-20261126/README.md:45-47`; `R/hash-build-20261127/s0/S0.2-result.md:22-24`;
`R/rec-current-20261128/README.md:46-48, 54, 57-59, 110-112, 117, 134-135, 157, 159-161,
194-195, 210, 217, 245, 250-252`;
`R/step0-checks-20261115/README.md:84, 98, 115`. All `F/...` references are to the readers' reports,
which I read in the digest and, for `basis.md`, in full for sections 1-6.

Untraced (taken from a design or a judgement; I did not open the source):
- the buildability judge's size of the 1533 round (35 files, 11,799 inserted lines) and the
  ratios derived from it (10.5);
- `MM:101-116, 143-147, 207-209, 275, 424, 433-437, 459-463, 468-488, 612-619, 689-709, 889-894,
  977, 986-996, 1296-1304, 1419-1437` and `TR:71-95, 265-277, 529-585`, cited by the designs and
  by `F/delivery.md`;
- `nv_attach_impl.cpp:1250-1264, 2580-2588` (what a throw of the pass leaves behind) and
  `test_gpu_devhash_device.cpp:2946-3027`, from the buildability judge;
- `R/step0-checks-20261115/README.md:39` (2.5 ms stalls) and
  `R/hash-round2-20261127/README.md:9-28` (the precheck argument), cited through `F/basis.md`;
- "C5 table row 5" for a copy ordered after its writer, from the correctness judge and BRIEF
  section 3;
- the rule "a one-lane instruction costs about 32 times the per-thread figure", from the cost
  judge, supported here only by the two fence figures of `F/basis.md` 4.3;
- 720,896 threads as llama.cpp's largest launch and "one stream", from `F/shardload.md` C.4 and
  its gap 7 as cited by `lane-slot-owned`;
- figures quoted from the designs' own arithmetic and not rechecked: `host-payload`'s 13-26%
  stored share at its default pool and 14.3-28.6 ms publication delay; `lane-slot-owned`'s
  20.0 MiB default; `chunk-pool`'s A3 at 9-15% below the probe alone (the cost judge's
  re-pricing); `switched-buffers`' 8.55 MiB with one missed pass (the cost judge's figure);
  `consumer-first`'s 10.52 MiB default and its minimum queue of four buffers;
- `W/proto/rec/pt_rec.bpf.c:133` (the tool-side count of return codes), `kernelretsnoop.c:89-111`
  and `pt_loader_rec.c:268-330` (the callers of the old poll symbol), from `consumer-first` and
  `F/consumers.md`;
- `R/step0-checks-20261115/e6-drain/README.md:28-42` (about 7M records/s through `bpf()`), from
  `F/consumers.md`.

---

## Rejected, and why

### R.1 Designs not taken as the base

- **`host-payload` (payload in the registered segment).** (1) In-place consumption lets the tool's
  process read GPU-written memory on inference I1, which no fetched text states; the design
  itself says a strict rule 1 means copy mode, and then "no second copy" is not delivered. (2)
  The host read needs a completion proof from launch hooks; `cuGraphLaunch` and
  `cuLaunchKernelEx` are hooked nowhere today (my grep over `P/attach/nv_attach_impl/*.cpp` finds
  neither name), 99.2% of tg128's kernels run in graph replays (`F/delivery.md` a3), and the
  proof delays publication by 14.3-28.6 ms there, so its default pool stores 13-26% of A2 (its
  own arithmetic). (3) It has no rule for a turn whose wait reaches the deadline; the
  correctness and buildability judges both constructed the interleaving in which two shards hand
  out slots of one chunk. (4) Its routed immediates do not fit `map_info`. (5) A 44-bit count
  with a dead reader. Kept from it: the bit order of the shard word, ATTEMPTS as a published
  word, and its placement check as a later, separate question (11.2).
- **`lane-slot-owned` (one in-order head/tail ring per lane slot).** In-order publication: a
  reservation left open by one kernel's lane withholds the committed records of other kernels
  behind it in that ring without bound (its case I5), which BRIEF section 3 and `F/basis.md`
  section 6 item 9 rule out; the damage is bounded only by measured residency (no two warps on
  one (SM, warp slot) within 471.8 us), which no document promises. The ring length is one
  number per map and cannot follow lane usage (a factor of up to 32 between a lane-0 tool and an
  every-thread tool); the default allocates 20.0 MiB; SYNCS_COVERED is written unconditionally;
  with a full queue its counters stop advancing; its protocol does not move to a coarser key.
  Kept from it: device staging with a stream-ordered copy (4.6), the reader's thread-to-storage
  map fixed by launch constants (4.3, 4.4), the adaptive pass size (4.2 P3).
- **`chunk-pool` (shared pool of chunks).** The chunk change (claim, open, publish, undo, free)
  is argued by hand over three shared words, with two unconditional exchanges whose precondition
  cannot be checked at run time and a claim scan that is lock-free, not wait-free (a watchdog
  exit inside an application kernel); the design itself asks for an exhaustive exploration that
  has not run. The commit is a count per chunk, so one stalled lane withholds up to 63 committed
  records of others and they cannot be delivered partially at exit. Two shared read-modify-writes
  per kept record and three loads on the drop path (A3 9-15% below the probe alone, the dearest
  of the six by the cost judge's table). Its refusal counter is one array per module, not
  attributable to a map, and needs a registry that does not exist. Kept from it: "a launched pass
  is never abandoned", status words advanced by deltas, the consumer check's rule (C8), and the
  bound on the sum as a later option.
- **`single-ring` as the default** (kept as the fallback protocol of C1). Two read-modify-writes
  per kept record (the device-wide add and the slot claim); a scan and a CPU walk proportional to
  the ring at every delivery; a gate that opens into slots the scan has not freed yet; "no scan
  while staging holds records" freezes every drop counter exactly when the consumer is absent
  (the reader-side judge's confirmed break); an unconditional free; an uncounted -ENODEV. Kept
  from it: a burst known from the grid (the provisional single shard), the self-check word, the
  rule "no pass earlier than 4 times the last pass's duration", the loss callback's shape.

### R.2 Break ledger: every break and must-fix against the two kept designs and the grafts

| judge, design | break or must-fix | answer |
|---|---|---|
| correctness, `switched-buffers` | records gathered into staging and never consumed are in no term | declared and bounded: IN_FLIGHT, IN_FLIGHT_BOUND, READER_STATE (6.2, 6.4) |
| | `atom.acquire...add` and `atom.acq_rel...exch` never compiled | the writer uses the shipped `atom.acq_rel...add` (3.2); the exchange is checked first, with a compiled compare-and-swap fallback (C2) |
| | the commit tag carries no lap; no run-time net for the inferred chain | lap bits in the reservation word and the commit word; CHAIN_FAULT (2.3, 5.4) |
| | a lane that never commits retires its buffer for good | kept as the stated policy of stage one, visible (4.5); decision 9 |
| | the position sits below the selector | COUNT in the high bits (2.3) |
| correctness, `consumer-first` | a carry of the 32-bit count selects the other buffer; detection only | 48-bit COUNT above the selector; clamp by compare-and-swap in every state; the [inferred] bound of 5.5 |
| | taken-stamp collision after an epoch wrap | no taken stamp: the take writes 0 and `done` counts takes (4.4, 5.4) |
| | one stuck slot stops the whole producer when `NSH` = 1 | the close, scan, reopen cycle (4.3 B2, O1; 4.5) |
| | an outstanding delivery that never completes | as the first row |
| correctness, grafts | `single-ring`'s unconditional free rests on an unprotected inference | the take is a compare-and-swap; a failed take is counted and never raises `done` (5.4) |
| | staging alias (D5 against D6) | the rule of 4.6 |
| cost, `switched-buffers` | the call is missing from the drop price; lane-0 low ends have no source | 3.5 uses the judge's table |
| | A2's 16.4M/s assumes a completed pass every 2 ms | two branches in section 8; C4 |
| | power-of-two capacity times headroom 2; 8.55 MiB with one missed pass | no rounding; one shard needs no headroom: 3.78 MiB (2.6) |
| | a 1 ms synchronize gap doubles the passes | 2 ms, plus the 4-times guard (4.1) |
| | closed mode is in no case figure | conceded: not priced (12.1 item 8) |
| cost, `consumer-first` | no record timer; A2's "60% accepted" | 2 ms record timer (4.1); two branches |
| | 10.52 MiB default, 6 MiB of it queue | floor 32,768 and `QB` = 2: 3.78 MiB; the disagreement on `QB` goes to C8 and decision 11 |
| | the scan launches one thread per slot of `CAP` | strided scan with an adaptive thread count (4.2 P3) |
| | "all delivered" on A4 | restated for a two-buffer queue (8, A4) |
| buildability, `switched-buffers` | the fail-closed rule has no hook where it was put | the pre-pass writes the refusal word; the pass throws only for a refused map (6.5) |
| | queue size needs the SM count, which the server does not have | `NSH` comes from the declaration (2.1) |
| | `L` in `map_flags` bits 0-2 overlaps uapi bits | `map_extra` (2.1); no lane groups in stage one |
| | lookup shape; a non-plain block must go to the trampoline | 7.2; 3.1 |
| | a counters-only process needs a delivery registration | 6.5 |
| buildability, `consumer-first` | a non-plain block both throws and is counted | never a throw (3.1) |
| | PRODUCERS_REFUSED cannot be set from the pass | written by the pre-pass (6.5) |
| | the consumer wake needs the suppression scope | 4.2 P5 |
| | the drop path sits behind a call | stated for stage one; the inline form has a rule (11.2, C5) |
| | "size differs" forces declaration changes | size at most `S`, carried in the commit word (3.1) |
| reader side, `consumer-first` | SYNCS_COVERED written while covered records are still on the device | only on a complete pass (4.2 P6) |
| | the perf view's 4-byte update and status keys 0-5 share numbers | status keys from 0x40000000; the queue format is not declared final for that view (7.2, 7.6) |
| | the split of DROP_FULL is by interval | exact and placed for the overshoot part; by interval only for the hint part, stated (6.2) |
| reader side, `switched-buffers` | a non-owner's pass sums only one column | it sums every row (2.5, 6.5) |
| | no rule for a successor owner's counts | deltas; the dead owner's totals folded into map-level words (6.4) |
| | the budget has no default; the per-pass cap binds before the consumer | server floor with a byte cap (2.1); stated in A7 |
| | one in-call pass rechecks at most 64 late slots | no late area: a rescan covers the whole buffer; in-call passes repeat (4.2); A9 conditional on SYNCS_COVERED |
| reader side, all | counters must keep advancing with a full queue and at exit | a pass on every due trigger; counting pass at exit (4.2 P1, 6.4) |
| | no time window may be claimed for the kill class | none is (6.4) |

Dropped without replacement: lane groups per SM in the declaration (`switched-buffers`); the
`todo` bitmap and the 64-entry late area (`switched-buffers`; replaced by rescans); the
per-process directory default of four slots (`single-ring`; `NP` is the user's decision 10); the
stats symbol named after gpu_ext's (`chunk-pool`; the struct's definition was never found,
`F/consumers.md` gaps).

---

## 13 First checks, with decision rules written now

Ordering principle: first what can replace the protocol (C1-C3), then what sets parameters every
acceptance case depends on (C4, C5), then what confirms on the GPU and sizes the defaults (C6-C8).
None needs a bpftime build: C1 is a review; C2 needs ptxas, PTX dumps and three attribute reads;
C3 and C8 run on the CPU; C4-C7 use standalone harnesses or the PTX override directories
(`BPFTIME_CUDA_PTX_OVERRIDE_DIR`, `F/delivery.md` c9), with the block borrowed from a large 1531
map's device copy. Timed checks follow the rec-current rules (two passes, zero point `none`,
resolution stated). None of these was run for this document.

- **C1, the two composed links of 5.3, decided on the text before any run.** (a) Does a release
  exchange synchronize with a later acquiring add whose read reaches it only through other
  writers' adds (P43, P45, P46)? (b) Do P48, P47, P48 order an earlier reader kernel's acquires
  before a later reader kernel's exchange?
  - Both accepted as compositions of quoted clauses: the design as written (one shared
    read-modify-write per record).
  - (a) rejected: the per-slot claim. After W2 the writer claims its slot with
    `atom.acquire.gpu.global.cas.b64` from the free value, and the reader's take becomes
    `atom.release.gpu.global.cas.b64` (both forms compiled); the claim reads the take's write
    directly (P44). One more read-modify-write per record (the pair cost 0.417 ns per thread on
    the lane's own slot, `F/basis.md` 4.1); everything else stands.
  - (b) rejected: no design here may reuse storage inside a run. Reuse waits for an API edge from
    the writers' kernels; two buffers are not enough. Stop and re-plan with the user.
- **C2, forms, registers, call shape and board facts (no timing).**
  - Forms, assembled inside a `.func` at `.version 7.0` for sm_87, SASS read:
    `atom.acq_rel.gpu.global.exch.u64` (in no compiled text). Accepted: as written. Refused: the
    seal becomes a bounded loop of `atom.acq_rel.gpu.global.cas.b64` on the peeked word (still
    one read-modify-write on the word): 4 tries, then the row is treated as HOLD and counted, so
    the reader never spins on writers. If no semantics-qualified exchange or compare-and-swap is
    accepted for the seal: C1's per-slot claim.
  - Registers: ptxas on the four llama.cpp kernels with the three-argument call. Warps per SM
    stay 48 / 8 / 36 / 48: go. A kernel loses a step: geometry from the block's header (two
    arguments), repeat; still lost: report the kernel before building. The same run with W0, W1,
    F1 inline decides whether the inline form of 11.2 is allowed at all.
  - Call shape with the pass switched on: every helper-25 dump so far comes from builds in which
    the pass did not run (buildability judge). Dump a `pt_rec` build that also declares a 1530
    and a 1531 map, and the surveyed tools. Call block 25 still has a single-definition decimal
    `mov` for param1 and param4 and passes the plain-block test: constant-map routing is the
    normal path. Otherwise the pass learns the new shape first.
  - Board: memory synchronization domain count is 1, else the type is refused (6.5);
    `cuMemAllocHost` host pointer against `cuMemHostGetDevicePointer`: equal selects pinned
    staging, different selects device staging (4.6).
- **C3, exhaustive interleaving exploration on the CPU.** The control-word state machine of 3.2,
  4.2-4.4 as C11 atomics: 3 writers (one that never commits), 1 reader, `CAP` 2, COUNT narrowed
  to 3 bits and LAP to 2 so that wraps are reachable; the rows R, B1, B2, O1, O2; a pass left in
  flight; a full queue; an absent consumer; exit. Invariants: one writer per slot per lap; **a
  slot is taken at most once per lap**; the reader copies only slots whose commit word of that
  lap it read; a buffer is offered only when `done == n`; every attempt ends in exactly one
  count; the identity is exact at quiescent points; SYNCS_COVERED moves only on a complete pass;
  the drop words advance with a full queue and at exit. Rule: a counterexample that needs a wait
  or a new drop exit to repair removes the design; any other is fixed and the exploration rerun.
  Zero counterexamples is the entry condition for C4-C7. (A sequentially consistent explorer
  cannot test the links of C1; it tests the bookkeeping, which is where this synthesis is new.)
- **C4, a pass that moves records, inside llama-bench** (no result exists, `F/delivery.md` gap 1).
  The two reader kernels over synthetic full buffers, staging and the CPU copy as a preload shim
  in the style of step 0 e3; pp512 and tg128; 16,384 / 32,768 / 65,536 records per pass; timer
  1 / 2 / 5 ms against synchronize-triggered only; pinned staging against device staging with
  the ordered copy. Report loss against no shim, the distribution of pass completion time inside
  graph replays, completed passes per token, pass opportunities per 9.4 ms RoPE-K gap.
  - (a) 2 ms timer passes cost at most 2% on tg128 and 1% on pp512 and at least 80% complete
    within 2 ms: the defaults stand; A2 and A7 are stated with branch (i).
  - (b) passes complete mostly at replay ends (median above 10 ms on tg128): branch (ii) is the
    statement; A2's kept share is `E` per replay; writer-driven advance over more buffers moves
    to the top of 11.2, and the user is told that a single ring would hold twice the burst per
    device byte.
  - (c) any RoPE-K gap without a completed pass: A1's memory is stated for two launches
    (3.78 MiB); otherwise 1.91 MiB.
  - (d) cost above (a)'s limits: the default period becomes the shortest one that meets them, and
    section 8 is restated for it.
  - (e) staging variants: 4.6.
- **C5, the writer and the drop path on real kernels** (never timed, `F/basis.md` section 7). PTX
  override of helper 25's body. (i) Drop path with a pre-filled word on tg128 mul_mat_vec_q,
  every thread and lane 0: inside the function, and inline. (ii) Kept path on rms_norm p32 every
  thread and RoPE-K pp512 lane 0: one word, 8 SM words, and the lane's own word as a reference;
  `acq_rel` against a relaxed control (never shipped); SASS read for a merged `ATOMG` and for
  `CCTL.IVALL`.
  - Drop path at most 0.07 ns per attempt inside the function: A3 stands as estimated. 0.07 to
    0.10: A3 is reported at 8-12% below the probe alone and stage one proceeds. Above 0.10: the
    inline form if C2 allows it and it saves at least 0.006 ns; otherwise stop and take it to the
    user.
  - `NSH`: one word costs at most 0.5 ns more per every-thread record and at most 1.0 ns more per
    lane-0 record than 8 SM words: `NSH` = 1 stays. Otherwise `NSH` = 8, the per-process total
    order is not a consequence any more, and C7 becomes required.
  - Kept path above 10 ns per lane-0 record or 2 ns per every-thread record: report before
    building. `acq_rel` more than 0.3 ns per record above the relaxed control: report (no
    documented substitute exists).
- **C6, the protocol on the GPU under stress** (standalone harness, a child process per case):
  two streams, a second process forcing time slices, a sleep between W2 and W4 on a fraction of
  lanes, one lane that never commits, reader passes at random phases, at least 10^8 attempts,
  records carrying thread, per-thread sequence, lap and a check word. Rule: 0 torn, 0 duplicated,
  0 records of another lap, TAKE_FAULT = CHAIN_FAULT = TAG_MISMATCH = UNACCOUNTED_MAX = 0, the
  identity exact at every quiescent point, and with the never-committing lane every other
  committed record still delivered: go. One violation by the protocol: stop, the design is wrong.
  Controls that must fail, or the harness proves nothing: commit by a relaxed store with a
  relaxed scan load; reopening without the `done == n` test; take by a plain store with scan
  kernels on two streams (duplicates expected; the compare-and-swap take must show none in the
  same setting); a separate selector word without a seal. A relaxed W2 is not expected to fail
  measurably and decides nothing. BLOCKED_PASSES above 1% without an injected stall: the third
  reader kernel moves into stage one.
- **C7, RoPE-K's burst and the synchronize calls per launch gap**: one raw record run on RoPE-K
  lane 0 with today's path (2,162,688 records, 34.6 MB, `F/shardload.md` F.9), synchronize times
  logged. For either `NSH`: a launch gap without an application synchronize means A1 leans on
  the timer alone (C4 c). For `NSH` = 8 only: per-SM maximum per launch at most 1.1 times the
  even spread (2,253): the allowance falls to 1.25; up to 1.5 times: 1.5 stays; above: 8 shards
  cannot state A1's memory, use one shard.
- **C8, the consumer over the queue format** (CPU only): a producer thread writing frames; the
  batch poll with a light callback; the per-record shim; later the perf adapter with an
  unmodified libbpf consumer. Batch poll at least 43.6M 16-B records/s idle: format accepted.
  Batch below 1.5 times the shim: stage one ships the old symbol and the status keys only. Perf
  adapter at least 1.74M records/s on one core: the presentation is built later; below:
  requirement 5 stays "status through `bpf()`, records through the bpftime poll". Queue size,
  with a consumer throttled to 19M records/s against a 16.4M/s producer: HELD_PASSES above 1% of
  passes means `QB` = 4 becomes the default.

Tests of the build, not checks before it (each needs the prototype): a forced wait deadline and a
failed scan launch (nothing lost or duplicated, no pass enqueued behind an unfinished one); an
absent consumer from start to normal exit (status words equal the tool's own attempt count);
SYNCS_COVERED with a queue too small and with a second stream holding an uncommitted slot;
`kill -9` during tg128 (DIED within one poll, records lost within the stated bound); two
application processes on one map; the status lookup on a 56-B value; the fail-closed route.

---

## 14 Decisions that are the user's

Each with its options; the first option is the recommended one.

1. **A new declared type or a changed 1527.** (a) New type 1534, 1527 untouched as the measured
   baseline, the old poll symbol serving both. (b) Change 1527 in place. Recommended (a):
   `max_entries` changes meaning, lookups on the map return status, return codes change.
2. **What `max_entries` means, and the server-side floor.** (a) Records per buffer for the whole
   device and one producer, with a floor of 32,768 and a byte cap of 64 MiB as server settings.
   (b) The same without a floor. (c) A floor of 65,536, which makes the consumer the limit at a
   2 ms pass (7.53 MiB). Recommended (a): migrated declarations carry 4-288 entries with a
   per-thread meaning and would otherwise drop nearly everything, counted.
3. **Policy when full.** (a) Keep the oldest, drop the new, for every map in stage one, with the
   bias of 6.3 stated to tool authors. (b) Overwrite the oldest buffer, as a map flag, which
   needs the later writer-driven advance. Recommended (a).
4. **Loss channel.** (a) Reason-split cumulative status words on the map's own fd, plus in-band
   LOSS and STATE frames and `dropped_after` per record frame. (b) Add a companion ARRAY as 1533.
   (c) `lost_cb`, which exists only with the later perf presentation and carries one number
   without a reason. Recommended (a) now, (b) when a loader asks for it.
5. **Ordering promise.** (a) Reservation order per (producer, shard) by (epoch, index), late
   records flagged; nothing across shards, producers or per thread. (b) A total order per
   process, which fixes `NSH` = 1 whatever C5 shows. Recommended (a): with one shard the total
   order holds as a consequence, and the promise survives a move to 8 shards.
6. **Consumer API, and the meaning of requirement 5.** (a) Status lookups through `bpf()`, a batch
   poll under a new symbol, the old symbol as a shim; `perf_buffer` later if C8 allows; no
   `ring_buffer`, no record pulls through `bpf()`. (b) The standard presentation first.
   Recommended (a), with requirement 5 accepted in the meaning of 7.6.
7. **Return codes.** (a) Negative errno on the new type (-28, -11, -7, -95, -105), as the uapi
   text and 1533. (b) Today's 0-3. Recommended (a); tools that return or count the helper's
   result will see the difference.
8. **Record size.** (a) Any multiple of 8 up to `value_size`, the size carried in the commit
   word; tools whose value is larger than the record keep working and pay the slot size. (b)
   Exactly `value_size`, else a counted drop. Recommended (a).
9. **A writer that never commits.** (a) Its buffer stays retired, the shard runs the close, scan,
   reopen cycle, everything is counted, nothing is reclaimed while the process lives. (b) Hold
   instead of closing, which delays the other buffer's records. (c) Reclaim after a hooked
   context synchronize with no launch since, which needs a commit by compare-and-swap and a
   quarantine. Recommended (a) for stage one, (c) as later work.
10. **A second application process.** (a) `NP` = 1 by default: it gets a counters-only block and
    every attempt is DROP_NORING in the map-level words; `NP` up to 16 by `map_extra`. (b)
    `NP` = 4 by default, each with its own queue (8.32 MiB instead of 3.78 MiB at the default
    floor). The reader-side judge prefers (b), memory argues for (a). Recommended (a).
11. **Defaults of the delivery.** Record timer 2 ms, synchronize gap 2 ms, queue of two buffers,
    in-call delivery off. Alternatives: a queue of four buffers (`consumer-first`'s minimum;
    5.28 MiB at the default floor); in-call delivery as the default for end-of-run completeness
    at an unmeasured price. Recommended as listed, each subject to its rule in C4 and C8.
12. **The classes that are visible but not counted**: a killed process and a pass that never
    completes (6.4). (a) Accept them as declared. (b) Require in-call delivery to bound them.
    Recommended (a).
13. **Whether A3 at 7-10% below the probe alone [estimate] is "near" enough** if C5 confirms the
    drop path, or whether a cheaper drop path (the inline form) must be shown first.
    Recommended: accept, with the inline form as the first later step.
14. **Calls the pass cannot route.** (a) A counted refusal. (b) A second, weaker write path in
    the trampoline, which would rest on the `fence.sc` reading. Recommended (a).
15. **The outcome of C1.** Whether the two composed links of 5.3 are accepted as compositions of
    documented clauses is a judgement on the text; it decides between this protocol, the
    per-slot claim, and no reuse inside a run. Recommended: accept both. Link (a) is the argument
    round two's hash precheck already rests on (`F/basis.md` step 5); link (b) is P47 and P48
    applied to two kernels on the agent's one in-order stream.
