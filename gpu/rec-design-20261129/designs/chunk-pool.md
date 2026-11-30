# Record stream on a shared pool of fixed-size chunks (design, 2026-11-29)

Design only: nothing built, nothing run. Starting point given to this designer: one pool of
fixed-size chunks in device memory under one explicit budget; hardware position used only as a hint.

Paths: `R` = `/home/jetson/src/results/gpu`; `P` = `/home/jetson/src/bpftime-proto-70f7`;
`W` = `/home/jetson/src/bpftime-gpu-work`; `F` = `W/proto/recdesign/facts`. Quote numbers (P14, G12,
D1, ...) are those of `F/basis.md` section 1. Tags: [estimate] = my figure, not measured;
[inferred] = my derivation from quoted text; [reading] = the text supports it but does not say it.

Names used here (all plain):
- **chunk**: CAP record slots of SLOT bytes plus a 64-byte header; **pool**: the NCHUNK chunks of a map.
- **life** of a chunk: from being opened by a writer to being freed by the reader.
- **reservation cursor** `res[c]`, **commit count** `cc[c]`: the two shared words of chunk c.
- **hint** `H[s]`: per shard s = (SM, lane), the chunk that lanes at this position try first.
- **pass**: one run of the delivery kernel plus the copy of what it took into the shared segment.
- **chunk queue**: the byte queue in the shared segment that the consumer process reads.

## 1 Summary

- **Storage.** One device-memory block per map: 256 hint words, a free bitmap with a use count,
  drop counters per reason, and NCHUNK chunks. Memory = budget, whatever the grid and however many
  shards are touched. A shard holds nothing unless a lane wrote there.
- **Writer (helper 25, routed).** Load the hint, pre-check and `atom.acquire.add` the chunk's cursor,
  store the record in 8-byte words, `atom.release.add` the chunk's commit count. Two atomics per
  record, both on words of the shard's current chunk. A returned position below CAP is a slot of
  whatever life the chunk is in at that instant; nothing else decides validity, so a stale hint is
  harmless.
- **Chunk change.** A lane that finds its chunk closed takes a right from the use count, claims a
  bitmap bit, opens the chunk (cursor := 1, slot 0 is the opener's) and publishes it by CAS on the
  hint. A loser undoes its open if nobody touched the chunk and joins the winner; otherwise it keeps
  slot 0 of the chunk it holds. No lock, no wait, no retry loop that ends in a drop. The only drop
  exits of a routed call are: pool exhausted, record larger than the slot.
- **Reader.** A delivery kernel on the agent's stream, one thread per chunk: seal an open chunk with
  `atom.exch` (the returned value is its exact reserved count), acquire-load the commit count, and
  take the chunk only if commits = reserved. Incomplete chunks are skipped and revisited; the reader
  never waits. A taken chunk is copied to pinned staging and freed with `atom.release.and`.
- **CPU side.** The agent copies staging into a chunk queue in the shared segment; the number of
  chunks a pass may take is set from the queue's free space before the launch, so delivery never
  drops. A slow or absent consumer fills the queue, then the pool, and the loss appears as counted
  pool-exhausted drops at the writers.
- **Exact:** slot ownership, the reserved count of a life, the commit count, every drop counter, the
  delivered count. **Not exact / not promised:** order across chunks, which shard a record came from,
  records and counts after the last pass of a process that is killed.
- **Expected cost [estimate, nothing measured in combination]:** 4-10 ns per lane-0 record and
  0.3-1.5 ns per record when every lane writes (today 87.7-124 and 54 ns,
  `R/rec-current-20261128/README.md` sections 2, 4); a dropped attempt 0.11-0.13 ns with an inline
  pre-check (today 8.8-16.4 ns).
- **Where the starting point is weaker than a plain ring, with numbers:** section 12.

## 2 Layout

### 2.1 Geometry

| symbol | value | rule |
|---|---|---|
| NSH | 256 on the Orin | 32 x pow2(SM count), as 1531 (`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp:1400-1415`) |
| SLOT | value_size rounded up to 8 | one record size per map (section 9, axis 10) |
| CAP | max(8, min(64, pow2floor(4096 / SLOT))) | 64 for SLOT <= 64 B, 32 for 80-128 B, 8 for 1,024 B |
| NCHUNK | ceil(record capacity / CAP), rounded up to a multiple of 64 | record capacity = `max_entries` of a new type, default 131,072 |
| NW | NCHUNK / 64 | bitmap words |
| SEAL | 2^62 | any cursor value >= CAP means "closed" |

### 2.2 Device memory (one `cuMemAlloc` per map, in the owning process, zero-filled)

All-zero is a valid initial state, so the allocation is a memset as for 1531
(`nv_gpu_model_maps.cpp:1419-1437`): hint 0 = none, bitmap bit 0 = free, `used` 0, cursor 0 = never
opened (no hint can name such a chunk).

| offset | name | size | written by | meaning |
|---|---|---|---|---|
| 0 | `used` | 8 | writers, reader (atomics) | claims minus frees; leads claims, lags frees |
| 8 | `openseq` | 8 | writers (atomic add) | number of chunk opens; label only |
| 16 | `scan` | 8 | reader (relaxed store) | bitmap word where the reader last freed; hint |
| 24 | `fault` | 8 | writers (red) | claim watchdog trips; must stay 0 |
| 32..511 | reserved | 480 | | |
| 512 | `H[NSH]` | NSH x 8 = 2,048 | writers (CAS) | 0 = none, else chunk index + 1; hint only |
| 2,560 | `D[8][NSH]` | 8 x NSH x 8 = 16,384 | writers (red) | counters by row and shard (2.3) |
| 18,944 | `bm[NW]` | NCHUNK / 8 | writers, reader (atomics) | bit set = chunk in use |
| HDR | `hdr[NCHUNK]` | NCHUNK x 64 | | per chunk, below |
| DATA | payload | NCHUNK x CAP x SLOT | writers (plain 8-byte stores) | slot (c, p) at DATA + (c x CAP + p) x SLOT |

Chunk header (64 B): `+0 res` cursor (writers, reader: atomics); `+8 cc` commit count, cumulative
over all lives, never reset (writers: atomic add; reader: acquire load); `+16 label` = opener's shard
<< 48 | open sequence (opener, relaxed store); `+24 dcc` commits of all delivered lives
(reader-private); `+32 rs` sealed mark and count of the current life (reader-private); `+40..63`
unused.

**Device bytes = 18,944 + NCHUNK / 8 + NCHUNK x (64 + CAP x SLOT).**

### 2.3 Counter rows `D[row][shard]`

0 POOL_EMPTY, 1 TOO_BIG, 2 UNROUTED (trampoline fallback), 3 CLAIM_FAULT, 4 ATTEMPTS (only in
check builds), 5 PUBLISH_LOST (statistic), 6 ORPHAN (statistic: a loser kept its own chunk),
7 spare. Rows 0-3 are drop reasons; 5-6 are not drops.

One more device buffer exists outside the pool: in every patched module, a module-scope `.global`
array of NSH x 8 = 2,048 B in the trampoline text, zero at module load, for NO_DEVICE_COPY drops of
all record maps of that module (sections 6.2 and 10). It needs no allocation by the agent, so it
exists even when the pool does not.

### 2.4 Host memory

- **Staging** (pinned, `cuMemAllocHost`, sized once at registration as 1531/1533,
  `nv_gpu_model_maps.cpp:1296-1304`): K_max entries of (64 + CAP x SLOT) bytes, then NCHUNK x 8 B of
  commit-count snapshots, NCHUNK bytes of chunk states, 16 x 8 B of counter sums. Default
  K_max = NCHUNK.
- **Shared segment** (the map object): 32 status words (section 6), queue header (head, tail, size),
  queue bytes Q, default 2 x NCHUNK x (32 + CAP x SLOT). An entry is a 32-byte header
  {entry bytes, record count, chunk, opener's shard, open sequence, pass} and count x SLOT payload
  bytes; an entry never wraps (a pad entry fills the end, the rule of
  `P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:352-373`).

### 2.5 Value for A1 (RoPE-K lane 0, 16-B records, CAP 64, chunk = 1,088 B)

One launch is 16,384 records (BRIEF A1). Chunks a burst needs = sum over shards of
ceil(n_s / CAP) <= N / CAP + (shards touched) = 256 + 8, **for any placement**: the bound is on the
sum, not on the busiest shard. The 8 holds because a lane-0 record has `%laneid` 0 and `%smid` is
documented to lie in 0..`%nsmid`-1 (`W/step0b/c5-guarantees/docs/text/ptx-isa.txt` L46306), so with
a `%laneid` filter at most 8 hints are reachable. With a thread-index filter (gpu_ext's form) the
figure is observed (lane == tid % 32 in every record, `F/shardload.md` C.0), not documented; the
bound is then N / CAP + 256.

Free chunks needed for zero drops = M x 256 + 8 + O + L + E, where
- E = 8 for every pass that runs while a burst is being written: sealing closes the part-filled chunk
  of each touched shard, and the shard then opens another.
- M = launches between the ends of two passes. RoPE-K launches start 9,463 us apart
  (`F/shardload.md` C.4). A pass follows an application synchronize after a 2 ms gap, or the 20 ms
  timer (`nv_gpu_model_maps.cpp:1282-1293`). pp512 made 859 synchronize calls per item against 132
  RoPE-K launches (`F/delivery.md` a3; `F/shardload.md` C.1c), so M = 1 is expected [inferred, not
  traced per launch]; under the timer alone M = 3 (20 ms + longest measured pass 4.1 ms,
  `R/map-model-proto-20261116/README.md:218-219`, against 9.46 ms).
- O = chunks kept by losers of a publish race (row 6, counted). L = chunks held for a few
  instructions by lanes inside the slow path; at most one per lane in the helper, so <= 384 for a
  lane-0 tool on this board [structural bound, assumes one warp per warp slot].

| case | NCHUNK | device bytes | note |
|---|---:|---:|---|
| one burst, allowance O + L + E = 56 [estimate] | 320 | 367,144 (358.5 KiB) | minimum for A1 |
| three bursts (timer only), same allowance | 832 | 924,264 (902.6 KiB) | |
| default capacity 131,072 records | 2,048 | 2,247,424 (2.14 MiB) | covers M = 3 with O + L + E up to 1,272 |

Default total at 16 B: device 2.14 MiB + staging 2.14 MiB + queue 4.13 MiB = 8.4 MiB [computed].
For comparison (payload only, `F/shardload.md` C.4m): a global ring 256 KiB; (SM, warp slot) rings at
the 1.50 allowance 384 KiB with the per-launch upper end unmeasured; (SM, lane) rings sized alike
8,192-16,384 KiB. The pool's minimum is 1.4 x the global ring and holds without knowing the
placement.

## 3 Writer path

Routed code for a helper-25 call whose map fd and size are constants (the form of all seven surveyed
tools, `F/consumers.md` 3.1-3.2). All addresses are `B + constant`, B and the geometry are immediates
(as 1531/1533 routing, `P/attach/nv_attach_impl/nv_thread_local_routing.cpp:761-804, 937-962`). Every
access to a control word is a strong 64-bit `.gpu` `.global` operation on one address
(`F/basis.md` section 2). `rec` is the generic address of the record in the probe's local depot
(`%SP + constant`, `F/consumers.md` 3.2).

Patch-time checks (no code emitted for the write): SZ > SLOT -> the block becomes
`red.relaxed.gpu.global.add.u64 [D1 + 8s], 1; retval = -7 (E2BIG)`.

```
W1  mov.u32 %sm, %smid ; mov.u32 %ln, %laneid
    s = ((%sm & (NSH/32 - 1)) << 5) | %ln
W2  ld.relaxed.gpu.global.u64 %h, [H + 8s]              // hint: 0 none, else chunk + 1
    if %h == 0 goto S0
    c = %h - 1 ; hc = HDR + 64c
W3  ld.relaxed.gpu.global.u64 %r0, [hc]                 // pre-check
    if %r0 >= CAP goto S0
W4  atom.acquire.gpu.global.add.u64 %p, [hc], 1         // reserve; acquire pairs with the open (S4)
    if %p >= CAP goto S0
W5  a = DATA + (c*CAP + %p) * SLOT
    SZ/8 times:        ld.u64 %w, [rec + 8i] ; st.global.u64 [a + 8i], %w      // weak stores
    (SLOT-SZ)/8 times: st.global.u64 [a + 8i], 0                               // zero-extend
    (a size that is not a multiple of 8: the last word is masked with an immediate)
W6  atom.release.gpu.global.add.u64 %x, [hc + 8], 1     // commit: this lane's own release
    retval = 0
```

Slow path (the chunk is closed, or there is no hint):

```
S0  ld.relaxed.gpu.global.u64 %h2, [H + 8s]             // somebody may have installed already
    if %h2 != %h and %h2 != 0: W3-W4 on chunk %h2-1; a position < CAP -> W5.  %h = %h2
S1  ld.relaxed.gpu.global.u64 %u, [used]
    if %u >= NCHUNK goto DROP                           // loads only on the drop path
S2  atom.relaxed.gpu.global.add.u64 %u, [used], 1       // take a right
    if %u >= NCHUNK { atom.relaxed.gpu.global.add.u64 %x, [used], -1 ; goto DROP }
S3  w = ld.relaxed [scan] mod NW
    loop: ld.relaxed.gpu.global.u64 %v, [bm + 8w]
          while %v != all-ones:
              b = a clear bit of %v (lowest at or after s mod 64)
              atom.acquire.gpu.global.or.b64 %o, [bm + 8w], 1<<b
              if (%o & 1<<b) == 0 { n = 64w + b ; goto S4 }     // claimed: exclusive owner of n
              %v = %o
          w = (w + 1) mod NW                            // no drop exit here: a clear bit exists (5.4)
          (watchdog: after 65,536 words -> give the right back, red.add [D3 + 8s], 1, retval = -11)
S4  hn = HDR + 64n
    atom.relaxed.gpu.global.add.u64 %q, [openseq], 1
    st.relaxed.gpu.global.u64 [hn + 16], (s << 48) | (%q & (2^48 - 1))   // label
    atom.release.gpu.global.exch.b64 %x, [hn], 1        // open: cursor := 1, slot 0 is mine
S5  atom.relaxed.gpu.global.cas.b64 %g, [H + 8s], %h, n + 1         // publish
    if %g == %h { c = n ; p = 0 ; goto W5 }
    red.relaxed.gpu.global.add.u64 [D5 + 8s], 1         // lost the publish (statistic)
S6  atom.relaxed.gpu.global.cas.b64 %y, [hn], 1, SEAL   // undo the open if nobody touched n
    if %y != 1 { red.add [D6 + 8s], 1 ; c = n ; p = 0 ; goto W5 }   // touched: I must fill slot 0
S7  // n is closed, empty and still mine. Try the winner's chunk once.
    if %g != 0: W3-W4 on chunk %g-1; a position < CAP -> { S8 ; goto W5 on that chunk }
    // the winner's chunk is already full: reopen mine and keep slot 0 (no drop)
    atom.release.gpu.global.exch.b64 %x, [hn], 1
    atom.relaxed.gpu.global.cas.b64 %z, [H + 8s], %g, n + 1         // best effort, result unused
    red.add [D6 + 8s], 1 ; c = n ; p = 0 ; goto W5
S8  atom.release.gpu.global.and.b64 %x, [bm + 8(n/64)], ~(1 << (n%64))   // free n
    atom.relaxed.gpu.global.add.u64 %x, [used], -1
DROP red.relaxed.gpu.global.add.u64 [D0 + 8s], 1 ; retval = -28 (ENOSPC)
```

Returns: 0 written; -28 pool exhausted (counted, row 0); -7 record larger than the slot (row 1);
-95 from the trampoline fallback (row 2); -11 watchdog (row 3, a fault indicator, not a design exit).
Check builds add `red.add [D4 + 8s], 1` at W1.

Who installs: any lane that finds the chunk closed; the hint CAS picks one. What losers do: S6-S7;
a loser ends with a slot in the winner's chunk or with slot 0 of its own chunk, never with a drop.
Position: emitted as a call of one device function `__bpftime_rec_emit(B, rec, SZ, SLOT, CAP, NCHUNK)`
(sm_70 text, section 10), preceded inline by W1-W3 + S1 + DROP so that an attempt that cannot succeed
costs three loads and one sharded `red` and no call (needed for A3, section 8).

## 4 Reader and delivery path

**Who and when.** The agent's existing delivery thread and stream
(`nv_gpu_model_maps.cpp:422-457, 847`): relaxed capture mode, never a synchronize, `cuStreamQuery`
polling (`:493-507, 828-845`). Triggers unchanged: the five replaced synchronize functions and the
timers 2 ms / 20 ms / 200 ms (`F/delivery.md` a3, a4); with `BPFTIME_GPU_DELIVERY_AT_SYNC` the pass
runs on the application's thread inside its synchronize call (`:468-488, 967-980`). A third snapshot
module (own PTX at sm_70, own `broken` flag, as the hash snapshot `:433-437`).

**Before the launch (CPU).** free = Q - (tail - head) of the chunk queue, less one maximum entry
(the pad entry at the queue's end may cost that much);
K = min(K_max, pass budget, floor(free / entry bytes)); window = [lo, lo + K) mod NCHUNK, lo advances
by K each pass. The application's synchronize count is read before the enqueue (`:612-619`).

**Delivery kernel**, thread c for chunk c (all NCHUNK chunks, every pass):

```
R1  ld.relaxed.gpu.global.u64 %rs,  [hdr(c) + 32]       // reader-private
    ld.relaxed.gpu.global.u64 %dcc, [hdr(c) + 24]
R2  if %rs == 0:
        ld.relaxed.gpu.global.u64 %r, [hdr(c)]
        if %r < CAP and c outside the window -> state OPEN, snapshot cc as in R3, return   // left open
        if %r < CAP:                                    // an open life in the window: close it now (flush)
            atom.relaxed.gpu.global.exch.b64 %r, [hdr(c)], SEAL
            if %r == 0  -> state IDLE, snapshot cc, return      // never opened
            if %r < CAP -> reserved = %r ; %rs = MARK | %r ; st.relaxed [hdr(c) + 32], %rs
            else           reserved = CAP               // it filled between the load and the exchange
        else reserved = CAP                             // closed: a full life, or a free chunk
    else reserved = %rs & ~MARK
R3  ld.acquire.gpu.global.u64 %v, [hdr(c) + 8]          // commit count
    st.u64 [stage.cc + 8c], %v
    d = %v - %dcc
    if d == 0 and %rs == 0 -> state IDLE, return        // free, or a full life with no commit yet
    if d != reserved       -> state INCOMPLETE, return  // a reserved slot is not committed: skip, never wait
R4  if c outside the window -> state READY, return      // complete; over this pass's budget
R5  e = stage entry (c - lo) mod NCHUNK
    reserved*SLOT/8 times: ld.global.u64 %w, [DATA(c) + 8i] ; st.u64 [e + 64 + 8i], %w
    st.u64 [e], {pass, c, reserved, label}
R6  st.relaxed.gpu.global.u64 [hdr(c) + 24], %dcc + reserved
    st.relaxed.gpu.global.u64 [hdr(c) + 32], 0
    atom.release.gpu.global.and.b64 %x, [bm + 8(c/64)], ~(1 << (c%64))     // free
    atom.relaxed.gpu.global.add.u64 %x, [used], -1
    st.relaxed.gpu.global.u64 [scan], c/64
```

Every return path stores the chunk's state byte and its commit-count snapshot in staging, so the CPU
never reads a staging word this pass did not write. Sixteen more threads sum the counter rows over the
shards with `ld.relaxed.gpu.global.u64` (the 1533 snapshot's form, `nv_gpu_model_maps.cpp:314-338`)
and copy `used`, `openseq`, `fault`.

**After a successful stream query (CPU).** For each window entry whose header carries this pass
number: append header + payload to the chunk queue (it fits: K was computed with the pad entry
subtracted, and the consumer only frees space meanwhile); one release store of
the tail; add the counter deltas to the status words; store SYNCS_COVERED; release-increment
DELIVERIES (`:689-709`).

**Reserved-uncommitted slots.** Never read. Their chunk fails `d == reserved` and stays INCOMPLETE; it
is neither delivered nor freed, and is looked at again in the next pass. Its committed records are
delayed, not lost. The count of such chunks is a status gauge.

**Part-filled chunks.** Only chunks inside the window are sealed, so a pass never closes a chunk it
cannot take. With the default window (the whole pool) every open chunk is flushed at every pass, which
is what a pass that covers a synchronize needs. When the queue cuts the window, records in open chunks
outside it wait for the window to come round (at most NCHUNK / K passes).

**The order of R2 and R3 is not needed for safety.** Commits never exceed reservations, so a commit
count equal to the final reserved count proves all of them committed whenever it was read; sealing
first only avoids a needless INCOMPLETE.

**Reuse.** A chunk returns to the bitmap only in R6, after the acquire in R3 and the payload loads in
R5 of the same thread.

**Budget.** Pool bytes (the map's capacity); bytes per pass (default the pool); passes per second
(the existing gap and period settings). A pass never takes more than the queue can hold.

**A launched pass is never abandoned.** The kernel frees chunks before the CPU has copied them, so
if the stream wait reaches its deadline the pass stays "launched": the thread keeps querying, the
staging buffer is not reused, and no further pass of this map is launched until this one has been
copied. At exit the handler waits its bounded time; a pass still launched then sets status
IN_FLIGHT_AT_EXIT, and the records it took (at most K x CAP) are the "in transit at exit" class of
section 6.

**Cost floor.** One launch plus two 50 us polls: 113-196 us with the GPU free, 565-682 us behind
application kernels (`F/delivery.md` b5); the CPU copy about 0.19 ms per MiB (6.0 ms per 32 MiB,
`R/map-model-proto-20261116/README.md:222`) [computed].

## 5 Memory-model argument

Conditions shared by every step: `F/basis.md` section 2 (strong, mutual `.gpu` scope, one device
address, 64-bit, sm_70+, one synchronization domain). P14: `.gpu` "also includes other kernel grids
invoked by the host program on the same compute device", so two kernels on two streams and the
delivery kernel are all inside one scope.

### 5.1 Step by step

| step | guarantee | basis |
|---|---|---|
| W4 unique positions | each `atom.add` returns the old value and stores old + 1 as one step; two atomics are atomic to each other when each scope includes the other | P75, P78, P64-P67, P27; documented, no reading |
| W4 validity by value | the cursor is < CAP only between an open (S4/S7, sets 1) and its CAP-th add or a seal (R2). A returned p < CAP therefore names a slot handed to nobody else in the life that is open at that instant | [inferred] from RMW atomicity of all cursor operations (P78) |
| W5 payload | weak stores, visible only through "synchronization ... established by other means" | P81; W6 supplies it |
| W6 commit | `atom.release` is a release operation on `cc[c]`; it covers this thread's earlier stores only, so every lane issues its own | P9, P29, P30, P33 |
| R3 complete test | `ld.acquire` is an acquire operation. Observation order runs through the chain of atomic adds (P43-P45), so a load that returns dcc + reserved follows every commit of this life, and the release of each synchronizes with it (P46). Then all payload stores precede R5's loads in causality order and no older value can be read (P70) | documented; this is C4's completer argument and round two's "precheck is exact" (`F/basis.md` step 5) |
| R2 seal | `atom.exch` against adds is atomic; the returned value counts exactly the adds before it, and every later add sees >= SEAL | P79, P78; count [inferred] |
| R5-R6 one thread | acquire, payload loads and the freeing release are one thread in program order, so the release covers the loads | P33, P54 |
| reuse chain | old store -> (po) old commit release -> (sync) R3 acquire -> (po) R5 loads -> (po) R6 `atom.release.and` -> (sync, P46 through the bitmap word's RMW chain) S3 `atom.acquire.or` -> (po) S4 `atom.release.exch` -> (sync through the cursor's RMW chain) W4 `atom.acquire.add` of every writer of the new life -> (po) new store | P54-P57, P41; this is the chain `F/basis.md` step 2 requires |
| reader-private words | written and read only by delivery-kernel threads of different passes on one stream: completion of a task synchronizes with the start of the next, kernel start/end with its threads | P47, P48, G2 |
| hand-over to the CPU | end of threads -> end of kernel -> successful query | P48, P50, P52; that `cuStreamQuery` carries the edge is a [reading] (D9), shared with 1531/1533 |
| staging read | pinned memory written through its device pointer, read through the host pointer after the query | P53 plus the guide's example; whether the two pointers are equal on this board is not recorded (`F/basis.md` step 6): [reading], shared with 1531/1533 |
| segment queue | CPU release store of the tail, consumer acquire load | no NVIDIA text; CPU memory model (C5 claim 8) |

The initial state reaches writers through the allocation's synchronized memset before the base is
published (API edges P49, P50).

Not relied on: `%smid` / `%warpid` uniqueness or stability (P87-P89, G14); progress of another
kernel's thread (G12); concurrency or latency of the delivery kernel (G1, G3); a DtoH copy against
running writers; `membar.gl` as a release; `%globaltimer`.

### 5.2 A writer stalled 2.5 ms (or any time) between two of its steps

| stalled between | what the others can do meanwhile | outcome |
|---|---|---|
| W2 and W3/W4 (holds a hint) | the chunk fills, is delivered, freed, claimed and reopened anywhere | the add returns >= CAP -> slow path; or < CAP -> a valid slot of the new life, and the acquire in W4 has synchronized with that life's open. The record is delivered with that chunk. No loss, no shared slot |
| W3 and W4 | the chunk fills or is sealed | add returns >= CAP -> slow path. The overshoot is one add per lane in this window, so the cursor is bounded by SEAL + (lanes alive), far below 2^63 |
| W4 and W5, W5 and W6 | reader passes run | the life has reserved > commits: INCOMPLETE, not delivered, not freed, nobody else can get this slot. After W6 it completes |
| S2 and S3 (holds a right) | others claim and free | `used` counts the right; a clear bit stays available (5.4) |
| S3 and S4 (owns n, not opened) | reader sees n closed with no new commit: IDLE | n is out of the pool until the lane resumes |
| S4 and S5 (opened, unpublished) | reader may seal n (exchange returns 1: reserved = 1, marked); a lane with a stale hint to n may reserve in it | on resume S5 publishes or fails; in S6 the undo CAS fails if anything touched n and the lane fills slot 0; the marked life completes with that commit |
| S5 and W5 (published, slot 0 unwritten) | other lanes fill slots 1.. | the life is incomplete until slot 0 commits |
| S6 and S7/S8 (undone, n closed and empty) | nothing can reserve in n | n is out of the pool until the lane frees or reopens it |
| S8's two instructions | a claimer may take the bit before `used` is decremented | `used` over-counts by one for that time: a lane may see "exhausted" one chunk early (6.3) |

A lane that never resumes (its kernel is destroyed) leaves at most one chunk INCOMPLETE or out of
the pool for good; the gauges INCOMPLETE and `used` show it. Nothing waits for it.

### 5.3 Other interleavings considered

- **Two kernels on two streams, one shard.** Same hints, same chunks; W4 and W6 are atomic across
  kernels (P14). No busy word, no writer excludes another.
- **Reader at any point.** It touches writers only through `exch` on the cursor (against adds, the
  open exchange and the undo CAS: all atomics on one word), the acquire load of `cc`, and
  `and`/`add` on the bitmap and `used`. Cases checked: seal lands between W3 and W4 (writer overshoots);
  seal lands right after an open (life of 1 record, opener's later undo CAS fails and it fills slot 0);
  reader loads an open cursor, the opener undoes and frees, another lane reopens, the reader's exchange
  then seals that new life with its own exact count; reader loads an open cursor, the opener undoes,
  exchange returns SEAL -> reserved = CAP with no new commit -> IDLE.
- **Closed and unmarked means full or free.** A life ends below CAP only by the reader's seal (marked
  in `rs`) or by the opener's undo, which succeeds only from cursor = 1 with slot 0 unwritten, so no
  commit exists. Hence "closed, unmarked, d > 0" implies reserved = CAP. [inferred]
- **Undo CAS ABA.** For `res[n]` to return to 1 after a change, the life would have to end and a new
  one open; it cannot end while slot 0 (the stalled opener's) is uncommitted. So a successful
  CAS 1 -> SEAL proves nobody reserved and nobody sealed. [inferred]
- **Hint CAS ABA.** An installer stalled between loading the hint and S5 can replace a chunk that was
  reinstalled at the same shard and is open. The replaced chunk stays open and unpublished until the
  next pass seals it. Waste of capacity only: no exactness argument uses the hint.
- **One chunk reachable from two shards.** A stale hint in shard s1 may name a chunk now open for
  s2. Lanes of both write into it, each in its own slot. Consequence: a delivered chunk has no shard
  identity; the label is the opener's shard and nothing more (section 7).
- **Bitmap.** A set bit is cleared only by its owner or the reader; a claim succeeds only if the
  returned old value had the bit clear: no ABA, no version tag (step0b C2 measured the untagged
  free-list stack failing 17.7-148.5M times, `R/step0b-checks-20261116/README.md` C2).
- **Label.** Stored by the opener before its own commit; slot 0 is in every non-empty life, so R5's
  load follows it causally.
- **A reserved count of zero** (never-opened chunk sealed by the first pass) is IDLE, not "complete":
  otherwise R6 would free a free chunk.

### 5.4 Why the claim scan has no drop exit

Let F = clear bits, R = lanes between S2 and their successful `or`, Pf = freers between their `and`
and their decrement, U = failed takers between their two adds. Every step keeps
`used = NCHUNK - F + R + Pf + U`. A right is granted only when the old `used` < NCHUNK, so F >= R at
all times: every right holder has a clear bit. A lane leaves a bitmap word only after observing it
full, and each lost `or` is another lane's success. [inferred from P78; to be model-checked, K2]

### 5.5 Wrap of every counter

| word | width | bound |
|---|---|---|
| `res[c]` | 64 | W3 limits overshoot to lanes between W3 and W4; SEAL = 2^62 |
| `cc[c]`, `dcc[c]` | 64 | one per committed record; never reset; 2^64 records |
| `used` | 64, signed use | between -(freers in flight) and NCHUNK + (lanes in S2) |
| `openseq`, `D[][]`, pass number, queue head/tail (bytes) | 64 | counts of real events |
| `H[s]` | 64 | holds 0 or chunk + 1 <= NCHUNK; written only by S5/S7 |

No value is compared across a wrap, no counter is 32-bit, and no sequence number carries a
correctness argument.

## 6 Accounting

### 6.1 Identity

For one process's device counters, at any instant:

**attempts that have returned = sum of cc[c] + POOL_EMPTY + TOO_BIG + UNROUTED + NO_DEVICE_COPY + CLAIM_FAULT**

since every path of section 3 ends in exactly one of W6 or one `red` (W6 is the only exit after a
reservation; S6-S7 never abandon a reserved slot). Then

- sum of cc = DELIVERED_RECORDS + records still in device memory (complete and waiting, incomplete,
  or in a launched pass);
- DELIVERED_RECORDS = CONSUMED_RECORDS + records in the chunk queue.

### 6.2 Where each term is counted and how the reader sees it

| term | counted | exact? | reader sees |
|---|---|---|---|
| committed | `cc[c]` (device) | yes, P64-P67 | COMMITTED_TOTAL = sum of the snapshots of R3, per pass |
| POOL_EMPTY, TOO_BIG, UNROUTED, CLAIM_FAULT | `D[row][shard]`, `red` adds | yes | status words, cumulative |
| NO_DEVICE_COPY | a 2-KiB `.global` array in the trampoline of each patched module (no agent allocation needed), added by the fallback; its address is given to the delivery kernel | yes | status word |
| delivered | CPU, by the agent when it appends a chunk | yes | DELIVERED_RECORDS, DELIVERED_CHUNKS |
| consumed | CPU, by the poll | yes | CONSUMED_RECORDS |
| incomplete / ready chunks | chunk states from the pass | gauge | INCOMPLETE_CHUNKS, READY_CHUNKS |
| attempts (optional) | `D[4]` in check builds | yes | ATTEMPTS, to verify the identity |

Status words also carry DELIVERIES, EXIT_DELIVERY, OWNER_PID, SYNCS_COVERED, SYNCS_AT_EXIT,
LAUNCHES_AFTER_LAST_SYNC (as 1531, `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:46-70`),
UNDELIVERED_AT_EXIT, IN_FLIGHT_AT_EXIT, PASSES_CUT_BY_QUEUE, PASSES_CUT_BY_BUDGET, PUBLISH_LOST,
ORPHAN, and the geometry. Counters in the segment are cumulative and are advanced by atomic adds of
deltas, so a second owner does not reset them (unlike 1531, `F/delivery.md` a7). Each chunk header in
the queue carries its pass number; the drop totals as of a pass are the status words read after it.

Counter reads of one pass are not one consistent cut while kernels run. They are exact together when
the pass covers a synchronize after which nothing was launched (SYNCS_COVERED = synchronize count and
LAUNCHES_AFTER_LAST_SYNC = 0); then INCOMPLETE_CHUNKS = 0 and the identity can be checked to the
record.

### 6.3 What "pool exhausted" means exactly

The count is exact. The condition is: this lane's chunk was closed and `used` >= NCHUNK when loaded.
It does not say that no slot was free anywhere: open chunks of other shards are not searched.
By 5.4, `used` >= NCHUNK means F - R <= Pf + U: the chunks not already spoken for number at most the
freers between their two instructions plus the lanes between the two adds of a failed take. In A1
neither exists while hundreds of chunks are free, so the condition cannot arise there.

### 6.4 Exit and kill

- **Exit through `exit`/return from main.** The existing atexit handler
  (`nv_gpu_model_maps.cpp:895-963`) runs passes until nothing is READY, the queue is full or its
  deadline ends, then stores UNDELIVERED_AT_EXIT = COMMITTED_TOTAL - DELIVERED_RECORDS and
  EXIT_DELIVERY. Best effort: CUDA after main is undefined (`:889-894`). The documented content is
  that of the last in-process pass.
- **Kill, crash, or an exit handler that could not run.** Records in device memory and in staging,
  and every count after the last pass, are gone and cannot be counted by anyone. The reader sees:
  OWNER_PID no longer alive (checked by the poll), EXIT_DELIVERY = 0, and the last pass's
  COMMITTED_TOTAL - DELIVERED_RECORDS as a lower bound; the upper bound for records is the pool
  capacity plus K x CAP. This class is visible and bounded but not counted. In-call delivery
  (AT_SYNC) shrinks it to what happened after the last synchronize.
- The chunk queue lives in the shared segment and stays readable after the owner is gone.

## 7 CPU view

- **Consumer API (stage one).** The existing symbol, unchanged signature:
  `bpftime_syscall_server__poll_gpu_ringbuf_map(mapfd, ctx, fn)`
  (`P/runtime/syscall-server/syscall_server_main.cpp:744-758`); `fn(record, SLOT, ctx)` once per
  record; returns the record count. Cost of an idle poll: one acquire load of the tail, independent of
  the grid (today 90 us to 10.75 ms, `R/rec-current-20261128/README.md` section 5). A second symbol
  hands over whole chunks: `fn2(const struct chunk_info *, const void *records, ctx)` with shard
  label, open sequence, pass and count.
- **Loss channel.** Status words by `bpf_map_lookup_elem(fd, &i, &u64)` on the map (the map has no
  other keyed content), the same words in a companion ARRAY if one is declared (1533's binding,
  `P/runtime/src/bpf_map/gpu/README.md:44-71`), and `bpftime_syscall_server__get_gpu_ringbuf_stats`
  (the name gpu_ext's loaders already look up, `F/consumers.md` section 2).
- **Ordering promise.** Inside a chunk, slot order is the order of the reservations on that chunk's
  cursor; one lane's records that share a chunk are in its program order. Nothing across chunks, no
  per-thread order across chunks, no shard identity. Each chunk carries its open sequence (the order
  of opens, exact) and its pass; the poll hands a pass's chunks over in open order. Tools that need
  time order sort by a field of their own (kernelretsnoop already records the timer).
- **Several processes.** One owner (the process whose kernels write) per map, as 1531; one poller at
  a time (a pid-stamped try-lock word; a second poller gets -EBUSY). A second application process
  gets no pool: its calls take the trampoline fallback and are counted as NO_DEVICE_COPY by its own
  delivery thread into the same cumulative status words.
- **Slow consumer.** The queue fills, K shrinks, complete chunks stay READY, the pool is exhausted,
  writers count POOL_EMPTY. PASSES_CUT_BY_QUEUE tells the reader that the consumer was the limit.
  The application pays the drop path only.
- **Absent consumer.** The same, with K = 0 after the queue has filled; passes continue on the timer
  for the counters.
- **Standard libbpf consumers** are a later stage (section 11): they need a map that reports type 4
  or 27 and a per-record CPU feeder limited to 2.5M-6.1M records/s [computed in `F/consumers.md` 1.7].

## 8 Acceptance cases

Cost model [estimate], from parts measured separately:
- lane-0 record: C4's gpu-scope row (32-B record by lane 0, gpu release, one counter atomic)
  3.2-4.5 ns per warp record (`R/step0b-checks-20261116/c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md:28-45`)
  + a value-returning `atom` 0.63-1.57 ns per warp on an uncontended word, 1.3-5.6 ns when the 48
  warps of an SM share it (`F/basis.md` 4.1) + two strong loads about 0.07 ns
  (`R/hash-round1-20261126/README.md:43-52`): **4-10 ns**.
- every lane writes: 16 B of stores 0.06-0.17 ns per lane (`F/basis.md` 4.4), gpu fence 1.0 ns per
  warp = 0.03 per lane (4.3), two atomics on (SM, lane) words 0.02-0.4 (real-kernel `red`
  0.010-0.015, empty-kernel `atom` 0.057-0.195), a call 0.2-0.9 if not inlined
  (`R/rec-current-20261128/README.md:117`): **0.3-1.5 ns**.
- dropped attempt, inline pre-check: three strong loads and one sharded `red`: **0.11-0.13 ns**; through
  the call only: 0.23-0.87 ns (same line).
- **not in these ranges:** the chunk change, once per CAP records: about 6 atomics for the opener and
  about 8 more for every lane that loses the publish, several of them on pool-wide words (`used`,
  `openseq`, a bitmap word). On A1 the lanes of up to 48 warps meet at each 64-record boundary.
  0.02-0.5 ns per record at CAP 64 if one to three lanes lose per chunk [estimate]; PUBLISH_LOST per
  chunk is the figure to watch (K3, K4).

Attempts per run: tg every thread 3,137,339,392 (`F/shardload.md` C.4, census), lane 0 one 32nd of
it, 98,041,856 [computed]; pp lane 0 22 launches x 16,384 = 360,448; p32 705,536 (BRIEF A4).

| case | what happens | expected [estimate unless a path is given] |
|---|---|---|
| A1 pp lane 0 | 16,384 records per launch into 8 hot shards, 264 chunks; flushed and delivered by the pass after the launch; zero drops by the sum bound of 2.5 (default pool: 2,048 chunks) | 360,448 records per run x 4-10 ns on top of the probe alone (0.2089-0.2107 s, `R/rec-current-20261128/analysis-llama.txt:56`): 2,399-2,424 tokens/s against 2,113-2,115 today, 2,430-2,451 probe alone. Memory 358.5 KiB minimum, 2.14 MiB default |
| A2 tg lane 0 | 98.0M attempts per run. Kept = what passes and the consumer carry: at 500 passes/s x 131,072 records the pool allows 65M/s, so the consumer decides (19M/s loaded -> about 58% kept). The rest: POOL_EMPTY, counted per shard. Kept records cluster after each pass | a drop 0.11-0.13 ns (today 8.8-16.4); 34-43 tokens/s against 9.7 today, 45.9-46.7 probe alone |
| A3 tg every thread | 3.14e9 attempts per run, about 2% kept, the rest POOL_EMPTY through the inline pre-check; identity exact at the covered synchronize | 39.8-41.4 tokens/s (12-15% below the probe alone 46.7-47.0); with a call per attempt 23-37, so the inline pre-check is part of stage one |
| A4 p32 every thread | 705,536 records per run, 256 shards, 256-512 chunks per launch (48-96 records per shard per launch, `F/shardload.md` C.1a); demand 29.8M records/s [computed] | 1,294-1,340 tokens/s against 513-519 today, 1,350.6-1,353.6 probe alone. Zero drops only if the consumer carries 29.8M/s; the default pool holds 4.4 ms of this demand |
| A5 two streams | both kernels reserve on the same cursors; no busy word | 0 uncounted, 0 torn, 0 drops while the pool has chunks (today 19.1% / 48.0% busy drops) |
| A6 no silent class | thread index: not used. Size: TOO_BIG counted; smaller records zero-extended to SLOT. Map size: capacity is the pool, exhaustion counted. Slow/absent consumer: POOL_EMPTY + PASSES_CUT_BY_QUEUE. Non-constant fd or block the pass cannot route: UNROUTED. No pool in this process, or none when the module was patched: NO_DEVICE_COPY. Two call sites of different sizes: each as above. Exit: UNDELIVERED_AT_EXIT; kill: visible, bounded, not counted (6.4) | |
| A7 consumer is the limit | parameters with defaults: record capacity (131,072), bytes per pass (the pool), gap after a synchronize 2 ms, periods 20 / 200 ms, queue bytes (2 x pool). Idle consumer: one load per poll. Idle pass: one small kernel per 200 ms | pass floor 113-196 us free, 565-682 us busy (`F/delivery.md` b5) |
| A8 memory | 18,944 + NCHUNK/8 + NCHUNK x (64 + CAP x SLOT) device bytes, the same again in staging, Q in the segment; no term contains the grid or the thread count | default 8.4 MiB at 16 B (today 8,268 MiB for kernelretsnoop at RoPE-K) |
| A9 end of run | with AT_SYNC: the pass inside the last synchronize takes every chunk (all writers have ended, so none is INCOMPLETE) unless the queue is full. Default mode: the thread's pass within 2 ms, else the exit handler | documented: content of the last in-process pass. Best effort: the exit pass. Counted: UNDELIVERED_AT_EXIT |

## 9 The eleven axes

1. **Payload:** device memory; moved by the delivery kernel into pinned staging, then by the agent
   into the segment. Storing straight into the registered segment is a later check.
2. **Shard key:** (SM, lane), as a hint for which chunk to try. Lane-0 tools touch 8 hints; the
   lanes of a warp normally go to 32 different chunks, so no 32-lane collision on one word (stale
   hints of several shards can name one reopened chunk; they share it until it fills); unused shards
   cost nothing. Contention left: the lanes of up to 48 warps of one SM on one chunk's two words.
3. **Reservation and commit:** per lane, value-returning acquire add on the chunk cursor; per lane
   release add on the chunk's commit count. The reader skips a chunk with a reserved, uncommitted
   slot and comes back.
4. **Buffers that are switched:** chunks, handed over whole. A drop is detected before any
   reservation (pool exhausted) and burns nothing; a late reservation on a closed cursor burns a
   cursor value only, which is why the cursor is pre-checked.
5. **Delivery:** existing triggers (synchronize hooks, timers), existing thread and stream; budget
   in chunks per pass from the queue's free space; latency <= period + pass.
6. **When full:** new records are dropped (pool exhausted). Overwriting the oldest is a later option
   and would be the tool's choice.
7. **Loss channel:** reason-split cumulative status words (bpf lookup, companion array, stats symbol).
8. **Order:** slot order inside a chunk; chunks labelled with open sequence and pass; nothing else.
9. **Consumer API:** today's poll symbol plus a chunk-wise one; standard consumers later through a feeder.
10. **Record size:** fixed slots of value_size; a smaller record is zero-extended, a larger one is a
    counted drop; the callback gets SLOT.
11. **Type:** a new declared type (1534 = the next free number, `F/delivery.md` c1), `max_entries` =
    record capacity. Changing 1527 in place is possible (capacity then comes from the default or the
    environment, because 1527's `max_entries` is per thread).

## 10 Fit with bpftime

| file | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-156` | type number |
| `P/runtime/src/handler/map_handler.cpp` | one case in each of the ten switch sites (`F/delivery.md` c3); attributes: key 4, value a multiple of 8 |
| new `P/runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.{hpp,cpp}` | segment object: status words, chunk queue, poll, lookup of status keys |
| `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp` | third registered kind, delivery kernel PTX, staging, the pass and its "never abandoned" state |
| `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737` | allocation in the pre-pass (as 1533), so the pool exists before any module is patched |
| new `P/attach/nv_attach_impl/trampoline/gpu_recpool_layout.h` | the only definition of offsets and geometry (as `gpu_devhash_layout.h`) |
| new `P/attach/nv_attach_impl/recpool/` | `__bpftime_rec_emit` built at sm_70 and shipped as text (as `devhash/Makefile:15, 31-38`) |
| `P/attach/nv_attach_impl/nv_thread_local_routing.{cpp,hpp}` | accept helper id 25 (`:1324-1328`); constant fd from param1, size from param4, data from param3 (`F/consumers.md` 3.2); emit the inline pre-check and the call; insert the text before the first function (`:1834-1853`) |
| `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055, 2509-2527` | descriptor list; run the pass when only this type exists; register the NO_DEVICE_COPY global |
| `P/attach/nv_attach_impl/trampoline/default_trampoline.cu:529-537` | fallback branch (below); regenerate `trampoline_ptx.h` |
| `P/runtime/syscall-server/*`, `bpftime_shm*.cpp` | poll chain for the new type; chunk-wise poll and stats symbols in `syscall-server.version` |

- **Routing pass, not trampoline, for the write path:** it needs `.acquire` / `.release` forms, which
  the sm_61 trampoline may not contain (`P/CLAUDE.md:2487-2490`).
- **`map_info` (40 B):** `extra_buffer` = B (0 = no pool in this process); `max_thread_count` =
  NCHUNK | CAP << 32 | NSH << 48; `value_size` = SLOT; `max_entries` = record capacity. Everything
  else follows from the layout header. No constant memory beyond `map_info` is used.
- **sm_61-legal fallback** (non-constant fd or size, non-plain block, no pool in this process or none
  yet when the module was patched): no write. One generic `atomicAdd` (compiles to a relaxed `.gpu`
  atomic) on `D[2][s]`, or on the module's own NO_DEVICE_COPY array when `extra_buffer` is 0; returns
  -95. Exact by P78; no `.sem` form needed. The agent learns the array's address where it writes
  `map_info` (`cuLibraryGetGlobal`), hands it to the delivery kernel as a parameter, and must drop it
  when the module is unloaded [not traced: where an unload is seen]. A process without a pool still
  registers the map with the delivery thread, for these counters only.
- **Registers:** the call passes six 64-bit values; the inline pre-check needs about five temporaries.
  mul_mat_q is at 255 registers with 60 spills (`R/map-model-proto-20261116/ptx/ptxas_check-final.txt:2-9`);
  check K5 decides per kernel whether the inline part is emitted.

## 11 Stage one against later

**Stage one:** the type; pool, hints, counters; routed writer (call plus inline pre-check); counted
fallback; delivery pass through staging; chunk queue; the two poll symbols; status words; drop new;
one owner, one poller; check build with ATTEMPTS.

**Later, in this order of expected value:**
1. A standard perf-buffer view (the only one with `lost_cb`) through a feeder, for rates below
   2.5M records/s, or a batch producer.
2. Delivery kernel storing straight into the registered segment (removes the CPU copy, the dearer
   half of large deliveries, `F/delivery.md` b5).
3. A per-chunk mask of void slots: lets a lane give a reserved slot back, which allows several
   record sizes per map and delivery of the committed part of an incomplete chunk at exit.
4. Overwrite-oldest as a declared policy (drop whole queued chunks, counted from their headers).
5. A second shard function (SM, (lane + warp slot) mod 32) if K3 shows the 8-shard contention.
6. Several owner processes; a wake-up for the consumer; forwarding record words instead of loading
   them back from the stack.

Out of scope: warp-level reservation, blocking when full, a reader in another process.

## 12 Risks, and what would falsify the design

Where the chunk pool loses to simpler layouts (conceded):
- **Every-lane tools with sparse launches.** With 256 active shards each holds one part-filled chunk.
  p32 puts 48-96 records per shard per launch (`F/shardload.md` C.1a): 256-512 chunks = 256-512 KiB
  of payload for 256 KiB of records, against 393 KiB for fixed (SM, lane) rings sized to the measured
  maximum and 256 KiB for a global ring. The pool wins only where load is skewed or unknown (8 of 256
  shards for lane-0 tools; 288 of 384 warp slots for mul_mat_vec_q).
- **The zero-drop bound has a term the grid does not give:** orphan chunks from publish races (row 6).
  Each strands up to CAP - 1 slots until the next pass. Expected single digits per launch
  [estimate]; falsified if ORPHAN per launch approaches the allowance (56 at the A1 minimum).
- **Two contended atomics per record** where a ring with a per-slot commit store has one. If K3/K4
  show the commit add dominating, the per-slot stamp wins on cost and the commit count's only
  remaining advantage is a wrap-free, single-load complete test.
- **More interleavings than a ring** (claim, open, publish, undo, seal, free). The argument of
  section 5 is by hand; K2 must find no counterexample.

Risks shared with any device-memory design:
- Four instruction forms were never compiled (K1). Each record carries a `CCTL.IVALL` (the acquire)
  and a `MEMBAR.ALL.GPU` (the release) (`R/step0b-checks-20261116/c4-batch-fence/README.md:61-62`);
  their effect on a real kernel's own loads is unpriced (K4).
- A chunk with a slot that is never committed is held for good (one chunk per such lane).
- A pass waits behind application kernels (longest 15.9-16.3 ms on tg128,
  `R/map-model-proto-20261116/README.md:218-219`); the pool must hold what arrives meanwhile or
  count drops.
- The readings of 5.1 (driver query edge, staging alias, one synchronization domain) are those of
  1531/1533; the domain count should be read at start-up.
- Kept records under overload cluster in time after each pass; a tool that wants an unbiased sample
  does not get one.

## 13 First checks, with decision rules written now

- **K1 forms (ptxas + SASS, no run).** `atom.acquire.gpu.global.add.u64`,
  `atom.release.gpu.global.exch.b64`, `atom.acquire.gpu.global.or.b64`,
  `atom.release.gpu.global.and.b64` at `-arch=sm_87`, text at `.version 7.0`. Rule: a refused form is
  replaced by its `.acq_rel` variant (compiled for add, `c4-batch-fence/src/kernels.cu:121`); if that
  is refused for `or`/`and`/`exch`, the claim and the open become `atom.acquire.gpu.global.cas`
  (compiled, `R/hash-round1-20261126/c3/forms.ptx:17`) plus `st.release`; if no literal acquire form
  compiles for the reservation add, stop.
- **K2 protocol on the CPU (no GPU).** The section 3 and 4 steps as C11 atomics under an exhaustive
  interleaving explorer: 3 writers, 1 reader, 2 chunks, CAP 2. Invariants: one owner per slot per
  life; "complete" implies every reserved slot committed; a free chunk is closed; F >= R; every
  attempt ends in exactly one commit or one counter. Rule: any counterexample -> fix and rerun;
  one that needs a wait or a drop exit to fix -> stop.
- **K3 empty-kernel cost** (step 0 e2's shapes, hand-written): the whole writer path at the real CAP
  (chunk changes and publish races included, PUBLISH_LOST and ORPHAN per chunk reported) against the
  same with relaxed forms, lane 0 and every lane. Rule: lane 0 <= 10 ns and every lane <= 1.5 ns per
  record over the whole path -> go on;
  lane 0 in 10-15 -> repeat with the rotated shard function; above -> report that the pool's two
  shared atomics do not pay and compare a per-slot commit store.
- **K4 real kernels through the PTX override directory** (no bpftime build; pool memory = a large
  1531 map's zero-filled device copy; no reader, so the pool is finite; real CAP, chunk changes
  included). Rules, against the probe
  alone of `analysis-llama.txt`: p32 every thread >= 1,300 tokens/s (<= 1.5 ns per record);
  pp lane 0 >= 2,390 (<= 10 ns); tg every thread with the pool exhausted >= 41 tokens/s through the
  inline pre-check. If the call-only form also reaches 41, drop the inline pre-check. If the acquire
  and release forms cost more than 2 ns per lane-0 record over the relaxed control, report it as the
  price of rule 1; there is no documented way around it on sm_87.
- **K5 registers.** ptxas on the four llama.cpp kernels with the routed forms. Rule: warps per SM by
  registers stay 48 / 8 / 36 / 48; a kernel that loses occupancy gets the call-only form.
- **K6 correctness on the GPU** (standalone, as C2/C4): two kernels on two streams, passes as fast as
  they go, a second process forcing 2.5 ms gaps, pools of 64-128 chunks, records with thread,
  per-thread sequence and check word, 10^9 attempts. Rule: tool-side attempts = delivered + drops to
  the record, 0 duplicates, 0 torn, CLAIM_FAULT = 0, and the controls (plain commit add, free before
  the complete test) fail. Any violation -> stop.
- **K7 pass price.** Duration and application cost of passes moving 64 / 512 / 2,048 chunks at
  2 ms. Rule: llama-bench loses <= 2% (pp512) and <= 3% (tg128) at 1 MiB per 2 ms (step 0 e3 part B
  measured 0.3% / 0.6% for 1 MiB per 1 ms with a DtoH copier); otherwise lower the default bytes per
  pass.
- **K8 synchronize calls between RoPE-K launches** (the hooks' own counts). Rule: at least one
  between every two launches -> M = 1 in 2.5; else M = 3 and the default stands.
- **K9 consumer over the chunk queue** (CPU only). Rule: at least 43.6M 16-B records/s idle (today's
  callback); below 19M/s, look for the cause before anything else.

Not needed by this design: the per-launch busiest-shard run on RoPE-K (`F/shardload.md` F.9); the
bound of 2.5 does not use it.

## 14 Decisions that are the user's

1. New type 1534 or a changed 1527 (axis 11); with it, whether `max_entries` means record capacity.
2. Policy when full: drop new (stage one) or also overwrite oldest.
3. Loss channel: status keys on the map, companion array, stats symbol, or all three.
4. Ordering promise: as in section 7, or a stronger one bought with a field in every slot.
5. Consumer API: the bespoke symbols first, a standard view later; or the standard view first.
6. Record size: one size per map with zero-extension and SLOT handed to the callback, or a size
   word per slot (8 B more per record) to keep today's `size` argument.
7. Return codes: negative errno (as 1533) or today's 0/1/2/3.
8. Defaults: record capacity (131,072), delivery in the synchronize call or by the thread.
9. No pool in a process: counted fallback (this design) or refusing to attach the program.
10. Whether ATTEMPTS is counted in normal builds (one more `red` per call).
