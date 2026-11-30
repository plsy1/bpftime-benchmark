# Record chunks with the payload in host-readable memory (design, 2026-11-29)

Starting point given to this designer: the payload stays where the reader can get it without a second
copy; control words (cursors, commit state, drop counters) in device memory.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`P` = `/home/jetson/src/bpftime-proto-70f7`, `F` = `W/proto/recdesign/facts`,
`T` = `W/step0b/c5-guarantees/docs/text` (the local document copies). Quote numbers (P1-P91,
G1-G18, D1-D9, X1-X2) are those of `F/basis.md` section 1. Tags: [estimate] = my arithmetic on cited
proxies, not a measurement; [reading] = the text supports the step but does not state it;
[inference] = my conclusion. Nothing was built or run for this document.

Names used here (all plain, defined once):
- **chunk**: a fixed block of `C` record slots in the shared segment. All chunks of a map form its **pool**.
- **shard**: one reservation word in device memory. A shard has at most one chunk **installed** at a time.
- **turn**: one run of the delivery: a small kernel on the agent's stream that hands shards fresh chunks
  and reads counters, followed by CPU work of the agent thread.
- **commit proof**: the turn kernel has acquire-loaded commit counts equal to the reserved count of a chunk.
- **completion proof**: the agent thread holds an API edge from the end of every kernel that could have
  written into a chunk.

---

## 1. Summary

**What it is.** A record map whose payload is a pool of fixed-size chunks inside the CUDA-registered
shared segment and whose control words are in device memory. A probe reserves a slot with one
value-returning atomic add on its shard's word, stores the record in 8-byte words straight into the
chunk, and adds 1 to a per-(chunk, lane) commit word with release semantics. A turn exchanges the shard
word (which seals the old chunk and installs a free one in the same atomic step) and never touches
payload. A sealed chunk is handed to the consumer as a descriptor (chunk, shard, sequence, count) once
it has both proofs. Drops are counted on the device, by reason, and reach the reader as status words
and as loss entries in the stream.

**Does the starting point hold? Plainly:**

1. **As a speed argument it does not win.** The copy it avoids is not on the application's path at the
   rates a consumer can take. One consumer takes 19-43.6M 16-B records/s (`R/rec-current-20261128/README.md`:210,
   250-251) = 0.30-0.70 GB/s [computed]; the prototype's CPU copy loop runs at 5.2-5.9 GB/s and its
   snapshot kernel reads about 19 GB/s (`F/delivery.md` b5). A DtoH copier moving 1 MiB per ms (1 GB/s)
   cost llama-bench 0.3% / 0.6% (`R/step0-checks-20261115/README.md`:84). So the delivery saving is at
   most that order.
2. **On the writer side it is a tie for warp-leader records and a small loss for every-thread records.**
   Hand-written stores: one 32-B record per warp 1.61 ns (registered) against 1.50 (device); a store of
   8 B per lane followed by a gpu-scope fence 2.124 against 2.060 ns per warp; 32-B records from every
   thread 2.99 against 0.748 ns (`R/step0-checks-20261115/README.md`:49, 72-73;
   `R/step0b-checks-20261116/c3-costparts/real-run/run-20261116-001331/summary.md` section d). For 16-B
   every-thread records I expect 0.12-0.56 ns per record more than device payload [estimate, section 8
   A4]; for 56-B every-thread records 1.5-6.9 ns more [estimate].
3. **It loses documented delivery while the writing kernel still runs.** A device-payload design reads
   the payload on the GPU through the writers' own address after an acquire, which is literal in the PTX
   model (`F/basis.md` step 4). Here the host must read the writers' bytes through an alias, and the
   only literal route for that is an API edge from the end of the *writing* kernel (PTX 8.9.4 P48, P50,
   P52, P53; the guide's registered-memory example, `F/basis.md` step 6). So stage one publishes a chunk
   only after its writers' kernels have ended. Publishing on the turn kernel's own completion while a
   writer still runs is a [reading] and is left out of stage one (section 11).
4. **"The reader process consumes in place" rests on one inference no NVIDIA text states** (I1, section
   5.9). With it: zero copies. Without it: the agent copies each published chunk once on the CPU
   (copy mode), which is the second copy the starting point wanted to avoid. Which one is the default
   is the user's decision (section 14).
5. **What it does win:** one copy of the capacity instead of three (device ring, pinned staging, shared
   queue: the `hist` precedent, 3 x 32 MB, `R/map-model-proto-20261116/README.md`:33); a turn whose cost
   does not grow with the records moved; published records that survive the death of the application;
   and the same writer and turn protocol works unchanged with a device-memory pool, so the placement is
   one immediate plus one delivery step (section 12, "placement switch"). The head-to-head of the two
   placements with the same routed writer is first check 1.

**The three known costs of today's path, in this placement.**
- *Byte copy* (39.4-40.1 of 54 ns, `R/rec-current-20261128/README.md`:114): gone. The routed writer moves
  8-byte words. [inference from the same figures: 40 ns over 24 byte stores is about 1.7 ns per
  scattered store in registered memory; a per-thread ring makes every lane's store its own transaction.]
- *System fence* (1.0-2.1 ns in the helper, 6.9 ns per warp alone): gone. Nothing is published to the
  CPU while the writer runs, so no `membar.sys`. The only fence is the gpu-scope one inside the release
  add; after a registered-memory store its measured part is 0.03 ns per warp against 0.98 after a
  device-memory store (c3 summary.md, rows `st_lane32 reg/dev membar.gl`).
- *Address translation* (the 238-241 ns in 128-B slots, cause not measured): the pool is one contiguous
  range of a few MiB and a warp's 32 records are adjacent, where today one store instruction touches 32
  rings spread over 215 KB to 1.21 MB (`R/rec-current-20261128/README.md`:145-148). Whether that removes
  the cost is first check 1; it is the largest unknown of this placement.

---

## 2. Layout

### 2.1 Parameters

| name | meaning | source | A1 value |
|---|---|---|---|
| `S` | slot size in bytes, a multiple of 8 | map `value_size` | 16 |
| `R` | record size at a call site, a multiple of 8, `R <= S`; `Wn = R/8` words | constant `param4` of the call (`F/consumers.md` 3.2) | 16 |
| `C` | record slots per chunk, 1..2^20 | `max(max_entries, BPFTIME_GPU_REC_CHUNK_RECORDS)`; the setting is read by the server at map creation, default 128 | 128 (the cell declares 16) |
| `N_c` | chunks in the pool, at most 2^20 - 2 | `floor(pool bytes / (C*S))`; pool bytes from `BPFTIME_GPU_REC_POOL_MB` read by the server at map creation, default 4 | 1,152 used in the A1 figure (see 2.5) |
| `N_s` | shards | chosen by the agent: the finest key with `N_c >= 2*N_s` among (SM, warp slot) = 8 x 48 = 384, (SM) = 8, one | 384 |
| `NW` | warp slots per SM used in the key | 48 on sm_87 (`R/step0-checks-20261115/README.md`:36); a hint only | 48 |
| owners | application processes with a status slot | fixed 4; stage one gives the whole pool to the first | 1 |

The server makes no CUDA call (as for 1530-1533, `F/delivery.md` c2), so it knows `S`, `C`, `N_c` and
nothing about SMs; the agent picks `N_s` and writes it into the status words.

`max_entries` cannot be `C` by itself. In 1527 it is records per *thread* ring, and the measured cells
declare 16 (pp and tg) and 288 (p32) (`W/proto/rec/build_rec.sh`:21-35, `run_rec.sh`:64-99); a hardware
shard takes the records of every thread that passes through it. So the declared value is a lower bound
and a server-side setting supplies the rest, as `BPFTIME_MAP_GPU_THREAD_COUNT` sizes 1527 today. The
tool's source is not touched for it.

### 2.2 Shared segment (CPU-visible, registered with CUDA by the agent)

The whole segment is already registered (`P/runtime/src/bpftime_shm_internal.cpp`:1557-1621,
`cuMemHostRegister` with DEVICEMAP | PORTABLE); the pool's device pointer comes from
`cuMemHostGetDevicePointer` as 1527 does (`P/runtime/src/bpf_map/gpu/nv_gpu_ringbuf_map.cpp`:37).

| part | size | written by | read by |
|---|---|---|---|
| header: geometry (`S`, `C`, `N_c`), record size word `REC_SIZE` (set once by the first routed call site), mode, consumer claim | 4,096 B | server at creation; agent once | all |
| status slots, 4 owners x 64 words (section 6.3) | inside the header page | each owner's agent thread (relaxed stores, then a release increment of `DELIVERIES`) | the reader, with `bpf_map_lookup_elem` |
| chunk table, `N_c` x 32 B: state, owner, shard, sequence, reserved count, commit sum | 32 `N_c` | agent thread; consumer never | agent; a later owner at takeover |
| descriptor ring, `N_d` = power of two >= 2 `N_c` entries x 32 B, plus `head` (consumer) and `tail` (agent) on separate lines | 32 `N_d` + 128 | agent writes entries then release-stores `tail`; consumer release-stores `head` | consumer acquire-loads `tail`; agent acquire-loads `head` |
| pool: `N_c` chunks x `C` slots x `S` bytes, page aligned, slot `i` of chunk `c` at `pool + (c*C + i)*S` | `N_c*C*S` | GPU probes (weak 8-byte stores through the device pointer) | agent (copy mode) or consumer (in-place mode), only for PUBLISHED chunks |

A slot holds the record's `R` bytes and nothing else: no header, no size word, no stamp. Bytes `R..S-1`
of a slot are never written.

In copy mode half of the chunks are *delivery chunks* that only the agent's CPU thread writes; GPU
probes use the other half (section 4.5).

### 2.3 Device memory (per application process, one `cuMemAlloc`, zeroed on a private stream before its address is published, as `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`:1419-1437)

| word | count | size | accesses |
|---|---|---|---|
| `TB[(sm & 7) << 5 | lane]`: attempts refused because the record is larger than the slot | 256 | 2,048 B at offset 0 | `red.relaxed.gpu.global.add` (probes), `ld.relaxed.gpu.global` (turn) |
| `K[s]`: shard word, bits 63..20 = `n` = attempts since this chunk was installed, bits 19..0 = chunk id (0xFFFFF = none) | `N_s`, one per 64-B line | 64 `N_s` at offset 4,096 | `ld.relaxed.gpu.global` (probe precheck, turn), `atom.acquire.gpu.global.add` (probe), `atom.release.gpu.global.exch` and `atom.relaxed.gpu.global.cas` (turn) |
| `DF[s][lane]`: prechecked drops, chunk full | 32 `N_s` | 256 `N_s` | `red.relaxed.gpu.global.add` (probe), `ld.relaxed.gpu.global` (turn) |
| `DN[s][lane]`: prechecked drops, no chunk installed | 32 `N_s` | 256 `N_s` | same |
| `CM[c][lane]`: commits into chunk `c` since it was installed | 32 `N_c` | 256 `N_c` | `atom.release.gpu.global.add` (probe), `st.relaxed.gpu.global` = 0 and `ld.acquire.gpu.global` (turn) |

Every access to these words is strong, 64-bit, `.gpu` scope, through the one `cvta.to.global` address
(the six conditions of `F/basis.md` section 2). No CPU thread and no copy touches them once the block's
address is published. Before that, on the private stream that zeroes the block, the agent writes the
initial shard words with one `cuMemcpyHtoDAsync` and synchronizes that stream: shard `s` starts with
chunk `s` installed and `n` = 0 (in a process without a pool: the "none" id), so the first launch
already has a chunk in every shard.

The count sits in the high bits of `K` on purpose: an overflow of `n` carries out of bit 63 and cannot
change the chunk id, so a wrapped count can never send a store into another chunk (bound in 5.8).

### 2.4 Other memory

- **Pinned in/out block** (per process, `cuMemAllocHost`, as the prototype's staging,
  `nv_gpu_model_maps.cpp`:1297-1304): in `repl[N_s]` u32 (replacement chunk id or KEEP), `pend[N_c]` u32;
  out `kold[N_s]`, `cmsum[N_s]`, `full[N_s]`, `nochunk[N_s]`, `clamp[N_s]` u64, `flag[N_s]` u32,
  `pendsum[N_c]` u64, `toobig`, `refused` u64, and the scalars (`close`, counts). Size
  `48*N_s + 12*N_c + 64` B.
- **Per patched module**: `.global .align 8 .b8 __bpftime_rec_refused[8192]` (1,024 u64, indexed by map
  fd) in the trampoline text: the counter for call sites that cannot run the protocol (section 3.4). It
  exists in every patched module without any allocation by the agent (appended globals load and are
  found by `cuLibraryGetGlobal`: `R/step0-checks-20261115/README.md`:114).

### 2.5 Total memory

```
segment = 4,096 + 32*N_c + 32*N_d + 128 + N_c*C*S
device  = 4,096 + 64*N_s + 512*N_s + 256*N_c
pinned  = 48*N_s + 12*N_c + 64
module  = 8,192 per patched module
```

**A1** (RoPE-K, lane 0, 16-B records; `N_s` = 384, `C` = 128, three chunks per shard so `N_c` = 1,152,
`N_d` = 4,096):
- segment 4,096 + 36,864 + 131,072 + 128 + 2,359,296 = 2,531,456 B
- device 4,096 + 24,576 + 196,608 + 294,912 = 520,192 B
- pinned 18,432 + 13,824 + 64 = 32,320 B
- **total 3,083,968 B = 2.94 MiB** in in-place mode [computed], plus 8,192 B in each patched module;
  copy mode adds a second 2,359,296 B of delivery chunks: 5.19 MiB.
- Why `C` = 128 and three chunks per shard: section 8, A1. The smallest configuration that still holds
  one launch at the x1.50 allowance (`C` = 64, `N_c` = 768, `N_d` = 2,048) is 1,330,368 B = 1.27 MiB
  [computed].
- With the default 4 MiB pool `N_c` = 2,048 at this `C` and `S`; the figure above is what A1 needs, not
  the default.

Today's layout at RoPE-K's 524,288 threads: 204 MiB at 16 B x 16 entries, 8,268 MiB for kernelretsnoop's
declaration (`R/rec-current-20261128/README.md`:194, 217).

---

## 3. Writer path (helper 25, routed)

The routing pass replaces the call block of `_bpf_helper_ext_0025` when the map fd (`param1`), the size
(`param4`) and the data address (`param3` = `%SP` + constant) are constants in the forms of
`F/consumers.md` 3.2, the size is a multiple of 8, and this process has a control block. `ctx` and
`flags` are ignored, as today. The body is a call of one device function inserted before the module's
first function (the S7 rule, `F/delivery.md` c7), built at sm_70 like the devhash text:

`__bpftime_rec_put(ctl, pool, geom, w0 .. w(Wn-1))`, with `ctl` (device address of the control
block), `pool` (device pointer of the pool) and `geom` (`C`, `S`, `N_s`, key kind) as immediates. The
record words are the registers the probe stored to its `.local` depot when the pass can forward them
(the existing `stack_slot` / `forwarded_key` matchers), else `ld.local.u64` loads placed before the call.

### 3.1 Steps (each lane runs them for itself; no warp collective, no mask)

```
// 0. shard hint; never trusted for exclusivity (P87-P89, G14)
mov.u32   %sm, %smid;   mov.u32 %wp, %warpid;   mov.u32 %ln, %laneid;
mad.lo.u32 %s, %sm, NW, %wp;              // (SM, warp slot) key; (SM) key: %s = %sm; one shard: %s = 0
min.u32   %s, %s, N_s-1;                  // any id value stays inside the table
and.b32   %ln, %ln, 31;
ka = ctl + 4096 + 64*%s                   // cvta.to.global once; all control words use this form

// 1. precheck: a hint that keeps certain drops off the shared word
ld.relaxed.gpu.global.u64  %v, [ka];
c = %v & 0xFFFFF;   n = %v >> 20;
if (c == 0xFFFFF) goto drop_nochunk;
if (n >= C)       goto drop_full;

// 2. reserve: one value-returning add; the result is the only thing trusted
atom.acquire.gpu.global.add.u64  %o, [ka], 0x100000;
c = %o & 0xFFFFF;   n = %o >> 20;
if (c == 0xFFFFF) return -ENOSPC;         // counted by K itself (no-chunk overshoot)
if (n >= C)       return -ENOSPC;         // counted by K itself (full overshoot)

// 3. payload: weak 8-byte stores through the pool's device pointer
pa = pool + (c*C + n)*S
st.global.u64 [pa + 0], %w0;  ...  st.global.u64 [pa + 8*(Wn-1)], %w(Wn-1);

// 4. commit: this lane's release for this lane's stores
ca = ctl + CM_OFF + (c*32 + %ln)*8
atom.release.gpu.global.add.u64  %t, [ca], 1;     // result unused
return 0;

drop_full:     red.relaxed.gpu.global.add.u64 [ctl + DF_OFF + (%s*32 + %ln)*8], 1;  return -ENOSPC;
drop_nochunk:  red.relaxed.gpu.global.add.u64 [ctl + DN_OFF + (%s*32 + %ln)*8], 1;  return -ENOSPC;
```

- **Step 1** is a strong load, morally strong with every write of `K` (P11, P21-P23), so it returns one
  whole committed value (P63). It may be stale. A stale "has room" sends the lane to step 2, whose
  result decides; a stale "full" drops a record that would have fitted after a turn, and the drop is
  counted. No ordering is claimed from this load.
- **Step 2** is the reservation (P75). `.acquire` is there for slot reuse, not for exclusivity (5.3).
  Positions handed out on one chunk are disjoint and `n` counts every add (P64-P67, P27).
- **Step 3** stores are weak (P81, P83) and all 8 bytes wide, the width every other access to the
  payload uses, so no mixed-size race can arise (P26).
- **Step 4** is a release operation (P29, P30: "`atom.release [M]`"). It covers only this lane's earlier
  stores (P33). The word is per (chunk, lane), so 32 lanes of a warp never share it.

### 3.2 Returns

| outcome | return | where it is counted |
|---|---|---|
| stored | 0 | `K` (as an attempt with `n < C`) and `CM` |
| chunk full, seen at the precheck | -ENOSPC | `DF[s][lane]` |
| chunk full, found by the add | -ENOSPC | `K` (`n >= C`) |
| no chunk installed, seen at the precheck | -ENOSPC | `DN[s][lane]` |
| no chunk installed, found by the add | -ENOSPC | `K` of the no-chunk generation |
| record larger than the slot (`R > S`, known at patch time: the pass emits only the counter) | -E2BIG | `TB` |
| call site not routable, or no control block | -EOPNOTSUPP | `__bpftime_rec_refused[fd]` in the module (3.4) |

Negative errno values follow the helper's uapi text and 1533 (`F/consumers.md` 1.5); today's 1527
returns 0/1/2/3 and two existing tools look at the value, so the codes are a user decision (section 14).

### 3.3 Cost of the steps, nearest measured figures

No value-returning add contended by shard has been timed on a real kernel (`F/basis.md` section 7), so
every row is a proxy.

| step | proxy | figure |
|---|---|---|
| 1 precheck | a strong load of a header word with compare, tg128 mul_mat_vec_q, real kernel | 0.034-0.037 ns per thread (`R/hash-round1-20261126/README.md`:43-52) |
| 2 reserve, every lane of a warp on one word | `atom_warp_all`, device, empty kernels | 0.275 / 0.465 / 0.445 ns per thread (`F/basis.md` 4.1) |
| 2 reserve, lane 0 only | atom by lane 0 on a per-warp word, device, empty kernels | 1.57 ns per warp at R = 1, 0.634 steady (`F/basis.md` 4.1) |
| 2 the `.acquire` | acquire against release form of a counter add (adds `CCTL.IVALL`) | +0.09 to +0.14 ns per warp record (`F/basis.md` 4.3); never timed on a real kernel |
| 3 stores, 8 B per lane, registered | `st_lane32 reg` | 2.096 ns per warp, device 1.084 (c3 summary.md section d) |
| 3 stores, one 32-B record by lane 0, registered | step 0 e2 | 1.61 ns per warp, device 1.50 |
| 4 commit add on an uncontended (x, lane) word | `red.global.add` into (SM, lane) shards, tg128, real kernel | 0.010-0.015 ns per thread (`R/probe-cost-20261117/README.md`:203) |
| 4 its gpu fence after a registered store | `st_lane32 reg membar.gl` minus `none` | 0.03 ns per warp (0.98 after a device store) |
| the call | "the call alone" | 0.87 / 0.23 ns per record, within resolution (`R/rec-current-20261128/README.md`:117) |
| nearest whole: registered 32-B record by lane 0 + gpu release + device counter add | C4 `nosys`, w32 | 3.2-4.5 ns per warp record (`.../c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md`:28-45) |
| a prechecked drop | steps 1 + one `red` | 0.044-0.052 ns per thread [estimate: sum of the two real-kernel rows] |

### 3.4 Call sites that cannot be routed (the sm_61-legal fallback)

A non-constant fd or size, a size that is not a multiple of 8, a call block that is not plain, a
process without a control block (allocation failed, or the module was patched before the block
existed): the call stays with the trampoline. Its new branch for this type may use only sm_61 forms, so
it cannot run the protocol (no `.acquire` / `.release`, `F/delivery.md` c7). It does one thing:

```
atomicAdd(&__bpftime_rec_refused[map & 1023], 1ull);   // generic atom.add.u64: relaxed, .gpu (P76, P77)
return (uint64_t)-EOPNOTSUPP;
```

The counter is a module global, so it needs nothing from the agent. The agent learns its device address
per loaded module (`cuLibraryGetGlobal`, where it already writes `map_info`,
`P/attach/nv_attach_impl/nv_attach_impl.cpp`:2509-2527) and the turn kernel sums the registered addresses
with `ld.relaxed.gpu`. A routable site whose block is not plain must fall back to this branch rather
than throw: today a malformed block leaves the whole module unprobed (`F/delivery.md` c6), which would
be a silent class.

---

## 4. Reader and delivery path

### 4.1 Who and when

The existing delivery thread of the process (`drain_loop`, one non-blocking stream, relaxed capture
mode, never a synchronize: `F/delivery.md` a1-a2), with the existing triggers: after an application
synchronize (at most once per `BPFTIME_GPU_DELIVERY_SYNC_GAP_MS`, 2 ms), every 20 ms while counts
change, every 200 ms otherwise, inside the application's synchronize call when
`BPFTIME_GPU_DELIVERY_AT_SYNC` is set, and at exit. A turn never waits on a writer and never blocks the
application outside the in-call mode.

### 4.2 Chunk states (chunk table, CPU side)

```
FREE -> INSTALLED(shard) -> SEALED(shard, seq, r, epoch) -> PUBLISHED -> FREE
                                   \-> HELD_AT_EXIT (counted)        \-> (copy mode: copied, GPU chunk FREE at once)
QUARANTINED: was INSTALLED or SEALED when its owner died; never reused
```

Exactly one state per chunk; the descriptor ring has more entries than chunks plus loss entries can
fill (if it is full the agent publishes nothing this turn and tries again), so it is never a drop site.

### 4.3 One turn

**CPU, before the kernel.**
1. Reclaim: acquire-load the consumer's `head`; every chunk whose descriptor is below `head` becomes FREE.
2. For each shard write `repl[s]` = a FREE chunk id, or KEEP when none is free (shards are served
   round-robin from where the last turn stopped, so a short pool is shared). Write `pend[]` = SEALED
   chunks that have no commit proof yet.
3. Enqueue the turn kernel on the agent's stream.

**The turn kernel** (sm_70 PTX string in its own module with its own `broken` flag, as the hash
snapshot; one thread per shard, one per pending chunk, a few for the refused counters):

```
shard thread s:
  r = in.repl[s]
  v = ld.relaxed.gpu.global K[s];   n = v >> 20;   c = v & 0xFFFFF
  out.full[s]    = sum over 32 lanes of ld.relaxed.gpu.global DF[s][l]      // cumulative
  out.nochunk[s] = sum over 32 lanes of ld.relaxed.gpu.global DN[s][l]
  if (r == KEEP || (n == 0 && c != NONE && !in.close)) {        // nothing to hand over
      if (n > 2^40) {                              // wrap guard: only when the count ran far past C
          m = (c == NONE) ? 0 : C
          if (atom.relaxed.gpu.global.cas K[s], v, (m << 20 | c) returns v)  { out.clamp[s] = n - m;  v = m << 20 | c }
      }
      out.kold[s] = v;  out.flag[s] = KEPT;  return
  }
  for l in 0..31:  st.relaxed.gpu.global CM[r][l] = 0          // before the release, same thread
  old = atom.release.gpu.global.exch K[s], r                   // n = 0, chunk r installed, old chunk sealed
  out.kold[s] = old;  out.flag[s] = EXCHANGED
  c0 = old & 0xFFFFF
  if (c0 != NONE)  out.cmsum[s] = sum over 32 lanes of ld.acquire.gpu.global CM[c0][l]
pending thread j:
  out.pendsum[j] = sum over 32 lanes of ld.acquire.gpu.global CM[in.pend[j]][l]
```

A shard with a full chunk and no free replacement keeps its chunk: attempts on it are prechecked FULL
drops. A shard is never switched to "none" to free its chunk earlier; "none" is installed only at exit
and in a process that has no pool. A shard with zero attempts keeps its chunk (no empty chunk is
published), except in a *closing* turn (`in.close`, `repl[s]` = none for every shard): it exchanges
every shard, so that no chunk stays installed and a late writer finds "none"; a chunk sealed with
`r0` = 0 goes straight back to FREE.

**CPU, after the stream query succeeds** (`wait_stream`, 50 us polls, deadline; P52).
4. Accounting from `out` (section 6). For each exchanged shard: `n0 = old >> 20`, `r0 = min(n0, C)`;
   the old chunk becomes SEALED with the shard's next sequence number, `r0`, and the current *epoch*
   (the turn's number).
5. Commit proof: a SEALED chunk has it when a turn kernel reported `cmsum == r0` for it (in the turn
   that sealed it, or later through `pend[]`).
6. Completion proof for the epoch (4.4).
7. Publish, per shard in sequence order, every SEALED chunk that has both proofs (4.5). A chunk that
   lacks either stays SEALED and is looked at again in the next turn. Nothing waits.
8. Write the status words, then increment `DELIVERIES` with release.

### 4.4 Completion proof: the writers' kernels have ended, known in the agent's own thread

A kernel can hold a reservation in a chunk sealed by turn `e` only if it executed its add before the
exchange, so it was enqueued before that turn kernel completed. The agent proves that all such kernels
have ended through events on the application's streams:

- The launch hooks already record one event per stream after every probed launch
  (`probed_launch_activity::note`, `P/attach/nv_attach_impl/probed_launch_activity.cpp`:16-47). Changed
  and added: (a) an `inflight` counter incremented before the original launch call and decremented
  after `note`; (b) per stream a small ring of events (8) in place of the single event that is recorded
  again at every launch: `note` records into the next slot that is not *pinned*, and one slot always
  stays unpinned; (c) hooks on the launch paths that are not noted today: `cuGraphLaunch` (graph replays
  are 99.2% of tg128's kernels, `F/delivery.md` a3) and `cuLaunchKernelEx`.
- After the turn kernel of epoch `e` completed, the agent waits (bounded, 100 us, else its next
  wake-up) until it reads `inflight == 0`, and under the event mutex pins, for every known stream, the
  event recorded last. With `inflight == 0` no hook stands between its launch and its `note`, so that
  event was recorded after every launch enqueued on the stream so far, hence after every kernel that
  could hold a reservation in a chunk sealed by epoch `e` or earlier (streams run in enqueue order, G2).
- A pinned event is not recorded again until the agent releases it. Without this the proof could
  starve: an event seen "not ready" would be recorded again by the next launch before it was ever seen
  complete, and under back-to-back graph replays that could go on without end.
- The agent queries its pinned events (`cuEventQuery`, non-blocking) at its wake-ups. When every pinned
  event of epoch `e` has returned success, `e` and all earlier epochs have their completion proof and
  the pins are released. Nothing blocks.
- An event that cannot be queried (an error, another context) **holds** the epoch; it is never taken
  as complete. (`any_running` today counts such an event as complete, which suits the host-call watcher
  and would be wrong here.) A held epoch is visible as OLDEST_SEALED_EPOCH.
- When seven events of a stream are pinned, a new epoch pins nothing there and shares the next pin that
  becomes possible.
- In the in-call mode the delivery runs on the application's thread after its synchronize returned and
  makes the same queries there. They succeed at once when no probed launch is running on any stream
  (always after a context synchronize; after a stream synchronize only if the other streams are idle).

The unit of this proof is a launch, and for graph replays a whole replay: on tg128 one token's graph,
14.3 ms (`F/shardload.md` C.4). A turn that falls inside replay `k` pins the event behind replay `k`
and gets its proof when that replay ends; if launch `k+1` was noted before the agent pinned, the proof
comes at the end of replay `k+1`. So records are published one launch after they were written, and
under graphs **one to two replays (14.3-28.6 ms on tg128)**; chunks sealed meanwhile stay SEALED (pool
sizing: section 8, A2).

A launch path that no hook covers leaves its kernel invisible to this proof. The commit proof still
holds a chunk back while such a kernel has a reserved, unwritten slot, so records are never published
torn; what is lost in that case is the literal documented status (5.6), not integrity.

### 4.5 Publication

- **Copy mode.** The agent memcpy's the chunk's first `r0 * S` bytes, read through its own mapping, into
  a FREE delivery chunk, pushes a descriptor that points at the delivery chunk, and frees the GPU chunk
  at once. If no delivery chunk is free the chunk stays SEALED; the back-pressure reaches the device as
  FULL drops, so the CPU side has no drop site of its own. A per-turn byte limit
  (`BPFTIME_GPU_REC_COPY_KB_PER_TURN`, default 1,024) bounds the copy in turns triggered by timers and
  by synchronize calls in the default mode; chunks over the limit stay SEALED for the next turn. In-call
  and exit turns are exempt from the limit.
- **In-place mode.** The descriptor points at the GPU-written chunk; the chunk is FREE again only when
  the consumer's `head` has passed its descriptor.
- A descriptor is `{u32 kind; u32 shard; u32 chunk; u32 count; u64 seq; u64 batch}`. With each shard's
  chunk the agent also pushes a LOSS entry when that shard's drop counts grew since its previous entry
  (`kind` = LOSS, count per reason).
- The agent writes the entries, then release-stores `tail`.

### 4.6 Reserved, uncommitted slots

The reader never sees one. A chunk is read by a CPU only in state PUBLISHED, which needs `cmsum == r0`
(every reserved slot committed) and the end of every kernel that could have written it. A writer that
stalls 2.5 ms between its add and its commit delays its own chunk (and later chunks of the same shard,
to keep the shard's order) by that long; the shard keeps writing into its new chunk meanwhile. At exit
a chunk still without both proofs is counted HELD_AT_EXIT with its `r0`.

### 4.7 Storage reuse

A chunk id is written into `repl[]` only when the chunk is FREE: published and consumed (in-place), or
copied (copy mode). The turn kernel zeroes its commit words and then installs it with the release
exchange; writers reach its slots only through the acquire add on `K`. The chain is in 5.3.

### 4.8 Budget

- A turn's kernel work is fixed: `N_s` threads with about 100 loads and 40 stores each, plus one
  thread of 32 loads per pending chunk. It does not grow with the records delivered.
- Measured for deliveries of this size class (1531 `lat`, 2,080 B): 113-196 us with the GPU not busy,
  565-682 us behind application kernels; averages 0.61-0.65 ms (pp512) and 0.30-0.31 ms (tg128); in-call
  0.14-0.15 ms per synchronize on tg128, +4.6 to +4.7 points, +0.7 to +1.0 on pp512 (`F/delivery.md` b5).
- Delivered records per second are bounded by `flipped shards * C / turn period`, by the pool (chunks
  in flight) and by the consumer. Pool bytes, `C` and the three periods are the first-class parameters
  of A7.

---

## 5. Memory-model argument

Conditions shared by every GPU-side step: section 2 of `F/basis.md` (strong operations, mutual `.gpu`
scope, one address, complete overlap, sm_70 or later, one memory synchronization domain: G9 says the
count is 1 below compute capability 9.0; read it at start-up, first check 6).

### 5.1 Reservation (step 2)

- Documented: P75 (old value returned atomically), P78 and P64-P67 (atomic with respect to every other
  atomic on the word whose scope includes it), P27 (also with mixed sizes), P14 (`.gpu` scope "also
  includes other kernel grids invoked by the host program on the same compute device").
- [inference, as `F/basis.md` step 1] All adds and the exchange on one `K` are pairwise morally strong
  writes, so coherence order relates each pair (P61) and each reads the write just before it. Between
  two exchanges the returned `n` values are 0, 1, 2, ... without gap or repeat, and the exchange returns
  exactly the number of adds since the previous one. So `r0 = min(n0, C)` slots were handed out, each to
  one thread, and `n0 - r0` attempts were refused.
- Two kernels on two streams: the same sentences; no stream or launch order is used.
- The hardware ids only pick the word (P87-P89, G14). Two warps on one shard, or one thread seeing two
  different shards on two calls, changes nothing above.

### 5.2 Commit and commit proof (step 4, turn kernel)

- Each lane's `atom.release.gpu.add` on `CM[c][lane]` is a release pattern on that word (P29, P30)
  covering its own payload stores (P33). The turn's `ld.acquire.gpu` of the same word is an acquire
  pattern (P35, P36). When the load reads a value produced by a chain of adds, each add's write precedes
  the load in observation order (P43-P45), so each of those releases synchronizes with the load (P46);
  the payload stores of those lanes then precede everything the loading thread does next (P54-P56).
- **Why `cmsum == r0` means all.** The 32 words were set to 0 by the turn thread before its release
  exchange installed the chunk; every writer of this generation acquired that exchange (5.3), so its add
  follows the zeroing in causality order and hence in coherence order (axiom 8.10.1, [ptx-isa L7575]:
  "If a write W precedes an overlapping write W' in causality order, then W must precede W' in
  coherence order."). Exactly `r0` adds of 1 are made in this generation (one per handed-out slot). Each
  loaded value is at most the word's final value, and the loads sum to `r0`, which is the sum of the
  final values; so every loaded value is final and every add was observed. [inference from the quoted
  axioms; the same shape as "why the precheck is exact", `R/hash-round2-20261127/README.md`:9-28.]
- A load cannot return a count from the chunk's previous use: the zeroing was done by an earlier task
  on the same stream or earlier in the same thread (P47, P54), at the same address, so P70 excludes
  older values.
- What this proof alone gives: every reserved slot's payload precedes the turn thread's later
  operations *in the GPU's view*. It says nothing yet about a host read (5.5).

### 5.3 Slot reuse (why the reservation is an acquire)

Two weak stores to one slot by different threads, W1 (earlier use of the chunk) and W2 (later use), are
a data race unless related in causality order (P25, P61, P62; `F/basis.md` step 2). The chain that
relates them:

W1 -> (program order) release add on `CM` -> (P46) turn's acquire load -> ... -> PUBLISHED -> consumed or
copied -> chunk FREE -> the agent writes `repl[]` and enqueues the next turn kernel (P49: "Start of a
CUDA API call to enqueue a task synchronizes with start of the task") -> turn thread zeroes `CM`, then
`atom.release.gpu.exch` on `K` (a release pattern, P29-P30, covering what the thread did before, P33)
-> (P46, through the chain of adds, P45) the new writer's `atom.acquire.gpu.add` on `K` (an acquire
operation, P35-P36) -> (program order) W2.

- A relaxed add would give observation order only, which enters causality order as a first step and
  does not compose after a base-causality path (P59, P60: "For some operation Z, X precedes Z in
  observation order, and Z precedes Y in proxy-preserved base causality order"). So the acquire is
  required, and it must be on the atomic whose result names the
  chunk; an acquire on the precheck load would not cover a turn that lands between the load and the add.
- The middle of the chain crosses CPU threads and, in in-place mode, a second process. Those hops are
  CPU atomics (release store of `head`, acquire load by the agent): outside the PTX text, the CPU's
  memory model (X1, X2; C5 claim 8 calls this class P). Every design that frees storage on a consumer's
  progress has this hop; in copy mode it is inside one process.

### 5.4 The exchange against everything else

- An add lands before the exchange (counted in `old`, belongs to the sealed chunk) or after (belongs to
  the installed chunk); never both, never neither (P64-P66).
- "Which chunk" and "which slot" come from one word changed by one RMW, so there is no window between
  selecting a buffer and reserving in it, and no two-word handshake that would need `fence.sc`
  (`F/basis.md` step 5, P72).
- The wrap-guard CAS either replaces exactly the value the thread loaded or does nothing; when it wins,
  `n - C` attempts leave `K` and are reported in `out.clamp`, so no count is lost.

### 5.5 From the GPU to the host: what is literal and what is not

- **Literal (stage one's rule).** For each writer kernel X: its threads' ends synchronize with X's end
  (P48); X's completion synchronizes with the start of the event record that follows it on its stream
  (P47; [ptx-isa L7495] "recording or waiting on a CUDA event in a stream ... enqueues tasks in the
  associated streams"); [ptx-isa L7503] "Completion of the most recently queued matching event record
  task, if any, synchronizes with return from cudaEventSynchronize."; "Returning cudaSuccess from an API to query a CUDA handle,
  such as a stream or event, behaves the same as return from the matching synchronization API" (P52);
  these mechanisms "also participate in proxy-preserved base causality order" (P53). The agent thread
  that received the successful query then reads the pool through the host pointer. This is the guide's
  own registered-memory example (kernel writes through `devA`, synchronize, host reads `a`:
  `T/cpg-understanding-memory.txt` L500-523, quoted in `R/step0b-checks-20261116/c4-batch-fence/README.md`).
- Readings inside it, shared with the prototype's staging read: the driver's `cuEventQuery` /
  `cuStreamQuery` carry the edge the text states for the runtime calls (D1, D9; `F/basis.md` step 6);
  how a CPU load maps onto the model's operations is not specified (C4's H1 a).
- **Not literal, and not used in stage one:** reading the pool when only the *turn* kernel has ended.
  The path writer store -> release -> turn's acquire -> turn's end -> query -> host load is a base
  causality path, but the store and the host load are aliases (P17, P18; the host pointer differs from
  the device pointer on this board, `F/basis.md` section 2.3), and the proxy-preserved clause needs "an
  alias proxy fence along the base causality path" (P58) or the reading that an API edge of a *different*
  kernel supplies it. C4's control `nosys` shows why this matters: with gpu-scope synchronization only,
  the host saw stale records 76 and 32 times (`F/basis.md` 4.6). A device-payload design does not have
  this gap, because its reader kernel loads the payload through the writers' own address (P57).

### 5.6 Interleavings considered

| case | what happens |
|---|---|
| a lane stalls 2.5 ms between precheck and add | its hint is stale; the add's result decides; if a turn passed in between it reserves in the new chunk and has acquired that chunk's release (the add is the acquire) |
| stalls between add and stores, or between stores and commit | the slot is counted in `r0`; `cmsum < r0`; the chunk stays SEALED, is checked again each turn, is never read; its kernel has not ended either |
| stalls after the commit | nothing depends on it |
| the turn kernel runs between any two writer steps | covered by the two rows above; the exchange is atomic against the add (5.4) |
| the turn kernel itself stalls or waits behind application kernels (G1, G3) | the turn is late; chunks fill; FULL drops are counted; no correctness effect |
| two kernels on two streams on one shard | disjoint slots (5.1); both commit into the same `CM` words; the proofs need both kernels' ends |
| a kernel that never ends | its chunks never get the completion proof: held, visible as `SEALED_CHUNKS` and oldest epoch, counted at exit (limit of stage one, section 11) |
| a writer of a sealed chunk commits after the chunk was reused | impossible: reuse needs PUBLISHED, which needs all `r0` commits |
| a consumer reads a chunk while a probe writes it | impossible: a PUBLISHED chunk is not installed, and it is installed again only after the consumer released it (5.3) |
| a launch through an unhooked path | 4.4 last paragraph |
| the precheck never sees the full count (no clause bounds visibility in time, `F/basis.md` step 4) | every attempt reaches the add and is counted in `K`; cost rises, counts stay exact; bound in 5.8 |

### 5.7 Hand-over inside and across processes

- `repl[]` and `pend[]` (host to kernel): written before the enqueue call; P49 and P53; the same guide
  example covers this direction (the kernel reads what the host stored through `a`).
- `out` (kernel to host): written by the turn kernel, read after its stream query succeeded
  (`F/basis.md` step 6, class D for the synchronizing thread).
- Copy mode, agent to consumer: the consumer reads only bytes the agent's CPU stored, after an acquire
  of `tail`: ordinary CPU shared memory (`F/basis.md` step 7). No alias assumption at all.

### 5.8 Wrap of every counter

- `n` in `K`: 44 bits. It grows only by attempts on one shard between two exchanges or clamps. Once the
  count passes `C`, lanes that see it stop adding (precheck). Worst case that the model allows (no
  lane ever sees it): 2^44 attempts on one shard; at the whole GPU's peak rate of 2,490M attempts/s
  (`R/rec-current-20261128/README.md`:245) on a single shard that is 7,065 s without a turn [computed];
  turns run at least every 200 ms and clamp at 2^40. If it did wrap, slots of the *same* chunk would be
  handed out twice (that chunk's records and counts would be wrong); it cannot redirect a store,
  because the chunk id is below the count (2.3).
- `CM` words: at most `C` per use, zeroed at each install. `DF`, `DN`, `TB`, refused: 64-bit cumulative,
  never reset; 2^64 attempts.
- Sequence numbers, epochs, ring indices: 64-bit on the CPU.

### 5.9 The reader process consuming in place: inference I1

In in-place mode the consumer process reads GPU-written bytes through its own mapping of the segment.
After the completion proof the documents promise those bytes to the *agent thread's* loads. The step to
another process needs:

> **I1** [inference, not in any fetched NVIDIA text]: once an in-process host thread is guaranteed to
> read the GPU's stores through the registered mapping, a load of the same shared-memory pages through
> any other mapping, ordered after a CPU release/acquire edge from that thread, reads the same bytes.

- For it: both mappings are shared mappings of one POSIX object; the guarantee to the agent's load is a
  statement about what CPU loads of those pages return; no GPU write to the chunk is in flight (it is
  sealed and its writers have ended).
- Against it: every PTX scope is "in the current program" (P14, P15), so a second process is in no
  scope; C5 claim 8 classes "a reader in another process" as P; neither the CPU architecture manual nor
  POSIX was fetched.
- It is much weaker than what today's 1527 poll relies on (the CPU's mapping counting as the GPU's
  address *while the kernel runs*, H1 b), but it is an assumption, not a documented guarantee.
- A run-time check exists, at a price: the agent computes a 64-bit sum of the chunk's words through its
  own mapping and puts it in the descriptor; the consumer recomputes it before the callbacks and counts
  a mismatch (reason UNVERIFIED, the chunk is skipped after three tries). Then I1 is "measured-only
  behaviour checked at run time with a counted fallback" (rule 1). The agent must read every payload
  byte, so what is left of the saving against copy mode is the second pool and the write half of the
  copy [estimate]. Without that pass no check can catch a stale cross-process read, and in-place mode is
  an assumption mode. I say so in section 14.

---

## 6. Accounting

### 6.1 The identity

Per owner process, cumulative from map creation. An *attempt* is one helper-25 call on the map.

```
attempts = stored + drop_full + drop_nochunk + drop_toobig + refused

attempts     = sum(n0 of every exchange) + sum(clamp) + sum(n of the shard words now)   [K]
               + sum(DF) + sum(DN) + sum(TB) + sum(refused words of the fd)
stored       = sum(min(n0, C) over exchanged real chunks) + sum(min(n, C) over installed real chunks)
drop_full    = sum(DF) + sum(n0 - min(n0, C) over exchanged real chunks) + sum(clamp of real chunks)
               + sum(n - min(n, C) over installed real chunks)
drop_nochunk = sum(DN) + sum(n0 and clamp of the "none" id) + sum(n of shards with "none" installed)
stored       = published + sealed_waiting + installed_now + held_at_exit
published    = consumed + queued (+ unverified, checked in-place mode only)
```

After the exit turn (all shards exchanged to "none", nothing installed):

```
attempts = consumed + queued + drop_full + drop_nochunk + drop_toobig + refused + held_at_exit (+ unverified)
```

### 6.2 Where each term is counted

- On the device, by atomics whose sums are exact (5.1, `F/basis.md` step 5): `K`, `DF`, `DN`, `TB`, the
  module's refused words. A drop costs one `red` (prechecked) or is already in `K` (overshoot); no drop
  burns a slot.
- On the CPU by the agent thread from the `out` block: all sums above, the chunk states.
- By the consumer: `consumed` (a relaxed add in the status slot after the callbacks of a chunk).

### 6.3 How the reader sees it

- `bpf_map_lookup_elem(fd, key = max_entries + 64*owner + i)` returns status word `i` of an owner (the
  1531/1532 precedent, `F/consumers.md` section 4; legal because the type is new). Words: ATTEMPTS,
  STORED, PUBLISHED, CONSUMED, DROP_FULL, DROP_NOCHUNK, DROP_TOOBIG, REFUSED, HELD_AT_EXIT, UNVERIFIED,
  INSTALLED_CHUNKS, SEALED_CHUNKS, OLDEST_SEALED_EPOCH, FREE_CHUNKS, DELIVERIES, SYNCS_COVERED,
  EXIT_DELIVERY, OWNER_PID, OWNER_STATE, REC_SIZE, C, S, N_S, N_C, KEY_KIND, MODE.
- The reader acquire-loads DELIVERIES first; the words are cumulative, so two reads bracket a period.
- In the stream: LOSS entries per shard (4.5), delivered to the version-2 callback in the shard's order,
  so a tool sees "after chunk q of shard s, L records were dropped". Totals are exact; the position is
  exact to one turn (prechecked counters are read near the exchange, not in the same atomic step).

### 6.4 Process exit and kill

- **In-call at the last synchronize** (documented route): when no probed launch is running on any
  stream at that call (always so after a context synchronize; after a stream synchronize only if the
  other streams are idle), every record reserved before the call has both proofs inside the call and is
  published before it returns, as far as the consumer has left room (free descriptor entries; in copy
  mode free delivery chunks). What cannot be published stays SEALED with both proofs and goes out in a
  later turn. If another stream still runs a probed kernel, that epoch publishes nothing in this call.
- **`atexit` turn** (best effort, CUDA after main is undefined, `F/delivery.md` a6): a closing turn; it
  exchanges every shard to "none", publishes what has both proofs and room, counts the rest HELD_AT_EXIT with their `r0`, sets
  EXIT_DELIVERY.
- **Kill, or an exit handler that could not run:** the device words are gone. The reader sees
  OWNER_STATE = dead (pid liveness, or the open-file-description lock 1533 uses) with EXIT_DELIVERY = 0.
  Chunks already published stay readable: they need nothing from the dead process. Unknown and declared
  as such: the attempts and drops after the last DELIVERIES increment, and the records in chunks that
  were INSTALLED or SEALED, at most `(INSTALLED_CHUNKS + SEALED_CHUNKS) * C` records, both numbers
  visible in the last status. Those chunks are QUARANTINED. This is the one class that ends as "visible
  with a bound" rather than as a count; no design with control words in device memory can do better.

---

## 7. CPU view

### 7.1 Consumer API (stage one)

- **Today's symbol keeps working on the new type:**
  `bpftime_syscall_server__poll_gpu_ringbuf_map(mapfd, ctx, fn(const void *rec, uint64_t size, void *ctx))`:
  one call per record, `rec` pointing into the chunk (in-place) or the delivery chunk (copy), `size` =
  REC_SIZE. The existing loaders keep their code; what changes is the type number in the tool's map
  declaration (and the type test in `W/proto/rec/pt_loader_rec.c`:265-270).
- **Version 2, batches and loss:**

```c
struct bpftime_gpu_rec_batch {
    uint32_t kind;        /* RECORDS, LOSS, END (owner finished or died) */
    uint32_t owner, shard, count, rec_size, stride;
    uint64_t seq;         /* chunk sequence within (owner, shard) */
    uint64_t batch;       /* turn number */
    uint64_t lost_full, lost_nochunk;   /* LOSS entries */
    const void *data;     /* count records, stride bytes apart */
};
int bpftime_syscall_server__poll_gpu_records(int mapfd, void *ctx,
        int (*fn)(void *ctx, const struct bpftime_gpu_rec_batch *b), uint32_t max_batches);
```

- A poll acquire-loads each owner's `tail`, walks descriptors from `head`, and release-stores `head`
  after each chunk. An idle poll is one load per owner slot: it does not depend on the grid or on `N_s`
  (A7). Today: 90 us at 16,384 threads, 10.75 ms at 720,896 (`R/rec-current-20261128/README.md`:191-195).

### 7.2 Loss channel

Status words through `bpf()` (6.3) and LOSS batches in the stream. The old per-record symbol shows no
loss; a tool using it reads the status keys.

### 7.3 Ordering promise

- Within one (owner, shard): records arrive in reservation order (chunk sequence, then slot index).
  If kernel A ended before kernel B was enqueued, A's records in a shard precede B's in that shard
  [inference: A's adds precede B's in causality order through the API edges, so in coherence order].
- Across shards: none. Hardware positions changed between consecutive launches for 81.0% of thread
  indices (`F/shardload.md` C.3), so one thread's records are spread over shards; a tool that needs a
  per-thread or global order puts its own sequence or time in the record and merges, as today.
- `%globaltimer` is the tool's label, not the design's order (P90).

### 7.4 Several processes

- **Several application processes:** each has its own control block, in/out block, status slot and
  delivery thread (device memory cannot be shared; no CUDA IPC). Stage one gives the pool to the first
  owner. Any other process runs the same writer with "none" installed in every shard: every attempt is
  a counted DROP_NOCHUNK under its own status slot. A fifth process finds no slot: its agent adds 1 to
  `UNSLOTTED_OWNERS` in the header and its call sites take the refused branch (counted on its device,
  never delivered). An owner slot whose pid is dead is taken over by the next process; the dead owner's
  INSTALLED and SEALED chunks stay QUARANTINED.
- **Several consumers:** one consumer claim per map (an open-file-description lock, released by the
  kernel at exit or kill); a second consumer gets EBUSY.

### 7.5 Absent, slow or dead consumer

- The application never waits. Chunks stop coming back; shards keep their chunks; the pool holds at most
  `N_c * C` records; further attempts are prechecked FULL drops at one `red` each (3.3). Status words
  keep advancing, so the loss is visible to `bpf()` even if nobody polls.
- A consumer that dies: its claim is released; published chunks stay queued; the next consumer starts at
  `head`. The chunk it was working on is delivered again from its first record (at-least-once across a
  consumer restart, exactly once otherwise).

---

## 8. Acceptance cases

Every cost below is [estimate] from the proxies of 3.3 unless marked measured; the combination has
never been run.

**A1, pp lane 0 (RoPE-K, 16,384 records per launch, zero drops).**
- A chunk must hold everything its shard receives between two exchanges, not one launch. A 512-token
  run lasts about 203 ms (512 / 2,509-2,521 tokens/s) with 859 / 6 = 143 synchronize calls, one per
  1.42 ms on average [computed]; a turn follows a synchronize at most every 2 ms and took 0.61-0.65 ms
  on pp512 (longest 3.9-4.1 ms); RoPE-K launches start 9.46 ms apart (`F/shardload.md` C.4). So about
  three turns fall between two launches, and normally each chunk sees one launch.
- Per launch a (SM, warp slot) shard receives 42.7 records on an even spread, at least 45 in some
  launch (measured floor), 64 at the x1.50 allowance; the upper end is unmeasured (`F/shardload.md` C.1c).
  `C` = 128 holds two launches at the allowance, i.e. one missed turn. If two turns in a row miss (no
  synchronize for more than 18.9 ms; the 20 ms timer then fires), a third launch overflows and the
  overflow is counted DROP_FULL: not silent, but not zero. `C` = 256 covers four launches at twice the
  memory.
- `C` = 128 is the server-side default; the measured cell declares 16 entries, and with `C` = 16 every
  launch would overflow (45 or more per slot). Rule 2 is kept: nothing in the tool changes but the type.
- Chunks: one installed, up to two in flight (sealed or published, not yet consumed) per shard: 3 x 384.
  The consumer must release a chunk within about two turns, which at 16,384 records per 9.46 ms
  (1.7M records/s [computed]) is far below its rate.
- Memory: 2.94 MiB in all, 2.25 MiB of it payload (2.5). First check 5 measures the per-launch maximum;
  rule there.
- Cost per record: the C4 `nosys` figure 3.2-4.5 ns per warp record plus the reservation by lane 0,
  0.6-1.6 ns: 4-6 ns [estimate], against 87.7-92.0 ns today. 360,448 records per run [computed: 22 launches x 16,384] x 5 ns = 1.8 ms on
  203 ms: about 1% under the probe's own zero point [estimate]; today 2,113-2,115 tokens/s against
  2,509-2,521 base.

**A2, tg lane 0 (52M records/s average, 77.8M/s peak).**
- Loss is certain. What is kept: per shard and per turn, the first `C` records after the exchange
  (oldest kept, newest dropped), contiguous in the shard's order. mul_mat_vec_q uses 288 slots; with `C`
  = 128 and a turn every 2 ms at most 288 x 128 / 2 ms = 18.4M records/s can be stored [computed], 35%
  of the average, about what the loaded consumer took (19M/s). A larger `C` moves the limit to the
  consumer and the pool.
- The cell declares 16 entries; `C` is the default 128.
- Publication waits one to two graph replays (4.4): 14.3-28.6 ms, 7 to 14 turns, so 2,016 to 4,032
  chunks are SEALED at once at that rate, plus 288 installed and about 288 with the consumer: `N_c` =
  2,592 to 4,608, a pool of 5.1 to 9.0 MiB [computed]. In general the pool must hold the stored byte
  rate times (proof latency + consumer latency). With the default 4 MiB pool (2,048 chunks) only 105 to
  210 shards find a replacement per turn, shards without one keep their full chunk, and the stored rate
  is 6.7M to 13.4M records/s, 13-26% of the average [computed].
- Counted: DROP_FULL (prechecked in `DF`, overshoot in `K`), per shard, in the status words and in LOSS
  entries.
- A dropped attempt: precheck and one `red` by lane 0, about 1-2 ns [estimate from `st_lane1` 0.99 ns
  and `red` by lane 0 0.23-0.93 ns per warp, empty kernels]; today 8.8-16.4 ns. A stored record 4-6 ns.
- Application, with the pool large enough for a 35% stored share: 765,952 attempts per token
  [computed: 24,510,464 / 32, `F/shardload.md` C.4] x (0.35 x 5 + 0.65 x 1.5 ns) = 2.1 ms on a 21.6 ms token:
  about 42 tokens/s [estimate] against 45.9-46.7 for the probe alone; today 9.7.

**A3, tg every thread (1,668M attempts/s, 15.7 billion per process).**
- Almost every attempt is a prechecked drop: 0.044-0.052 ns [estimate, sum of two real-kernel figures].
  24.51M attempts per token x 0.048 ns = 1.2 ms on 21.3 ms: about 44.4 tokens/s, 5% under the probe
  alone (46.7-47.0) [estimate]; today 0.80-0.84. Stored records (at most 18.4M/s at the default `C` = 128,
  1.1% of attempts; the cell declares 16) add about 0.02 ns per attempt on average.
- If the precheck were left out, every attempt would pay the contended add: 0.28-0.47 ns per thread on
  empty kernels, 24-35% at face value. First check 3 decides whether the precheck holds its figure.
- Every attempt is in `K`, `DF` or `DN`; the identity of 6.1 is exact at any DELIVERIES value.

**A4, p32 every thread (rms_norm, 705,536 attempts per timed run).**
- Per record: reservation with 32 lanes on one word 0.28-0.47, precheck 0.03, two word stores 0.26-0.75
  (per 64-B line a registered store cost 0.5-1.5 ns: 2.096 ns per warp over 4 lines, and 2.99 ns per
  thread with adjacent 32-B slots, 16 lines per store instruction,
  `R/step0-checks-20261115/e2-cost/src/kernels.cu`:224-238; a 16-B stride puts 8 lines under each store), commit 0.02-0.06,
  call 0.2-0.9: **0.8-2.2 ns [estimate]** against 54 ns today. 705,536 x 0.8-2.2 ns = 0.6-1.6 ms on a
  23.7 ms run: 1,269-1,321 tokens/s against 1,350.6-1,353.6 with the record built but not sent
  [estimate]; today 513-519.
- The same writer with a device pool: stores 0.14-0.19 ns [estimate from 0.27-0.37 ns per line]. So
  this placement costs 0.12-0.56 ns per record more here, 0.4-1.7% of the run. This is the case where
  the starting point loses on the writer and gains nothing that matters on delivery (11.3 MB per run).
- The cell declares 288 entries, so `C` = 288. All delivered needs `C` to cover a shard's records
  between exchanges. At the census pace the busiest slot receives 1,216 records per 10 ms and the
  median slot 32 per launch (`F/shardload.md` C.1a, C.1d); with an exchange about every 2.65 ms (2 ms
  gap plus a 0.65 ms turn [assumption: synchronize calls come that often on p32]) that is 322 for the
  busiest slot and about 118 for the median [computed]. So with the declared 288 the busiest slots
  lose up to a tenth of their records as counted DROP_FULL and the others nothing [estimate]; with the
  server setting at 512 no drop is expected. Pool at three chunks per shard: 5.1 MiB (`C` = 288),
  9.0 MiB (`C` = 512) [computed].

**A5, two streams through one shard.** Disjoint slots and exact counts by 5.1; no busy word, so the
19.1% / 48.0% busy drops become stored records while the chunk has room. Nothing is torn: a slot has
one writer per use, and a chunk is read only with both proofs for both kernels.

**A6, no silent class.**

| class | ends as |
|---|---|
| thread index | not used by the design; no such class |
| record larger than the slot | DROP_TOOBIG (`TB`), decided at patch time |
| record size not a multiple of 8, non-constant fd or size, block not plain | REFUSED (module counter) |
| a second call site with another size on the same map | REFUSED (REC_SIZE is fixed by the first) |
| map too large for the segment | creation fails with ENOMEM, as today; pool smaller than two chunks: every attempt DROP_NOCHUNK |
| chunk full, pool empty, slow or absent consumer | DROP_FULL |
| a process without a pool | DROP_NOCHUNK under its own status slot |
| no control block, module patched before the block existed | REFUSED (module counter) |
| normal exit | delivered, or HELD_AT_EXIT |
| kill | declared with a bound (6.4) |

**A7, the consumer is the limit.** Parameters with defaults: pool 4 MiB, `C` = max(`max_entries`, 128), turn gap
2 ms, timers 20 / 200 ms, copy limit 1 MiB per turn (copy mode). A cheaper write produces more attempts;
the stored share is `min(consumer, flipped shards x C / period, pool)` over the attempt rate, and the
rest costs one `red` each. An idle consumer costs one load per owner.

**A8, memory.** Section 2.5: bounded by `N_c * C * S` (explicit) plus words per shard and per chunk
(hardware: 384 shards). A1: 2.94 MiB. Nothing scales with the grid.

**A9, end of run.** Delivered for certain: with in-call delivery, every record reserved before the
application's last synchronize, when no probed launch is running on any stream at that call and the
consumer has left room (6.4); cost 0.14-0.15 ms per synchronize on tg128, measured for a delivery of
this size class. Best effort: the turn that follows the last synchronize in the default
mode (it needs the process to live about 2 ms plus one turn) and the `atexit` turn. Otherwise
HELD_AT_EXIT, or the declared kill class.

---

## 9. Positions on the eleven axes

1. **Payload:** the registered shared segment, in chunks. Moved by nobody in in-place mode; by one CPU
   memcpy of the agent in copy mode. Evidence and limits: sections 1, 5.5, 5.9. If first check 1 fails,
   the same design with a device pool and a copying turn kernel.
2. **Shard key:** (SM, warp slot), 384 shards, so that a warp's 32 records are adjacent (coalesced
   stores are what registered memory needs) and one warp at a time contends on the word (no two warps
   on one slot closer than 471.8 us, `F/shardload.md` C.2); lane-0 records load all 384 shards evenly.
   The key degrades to (SM) or to one shard when the pool is small. A lane in the key would scatter a
   warp's stores, the pattern that costs today.
3. **Reservation and commit:** per lane; `atom.acquire.gpu.add` on the shard word, weak 8-byte stores,
   `atom.release.gpu.add` on a per-(chunk, lane) word. The reader never reads a chunk with an
   uncommitted slot and never waits for one (4.6).
4. **Structure:** chunks that are switched, not a head/tail ring. A drop is detected by the precheck or
   by the returned count; counted in `DF`/`DN` or in `K`; it never burns a slot.
5. **Delivery:** the agent's delivery thread, triggered by application synchronize calls and timers;
   fixed kernel cost per turn; publication after the writers' kernels ended; latency one launch, or one
   to two graph replays under graphs (14.3-28.6 ms on tg128), plus one turn.
6. **Policy when full:** keep the oldest, drop the new (within a chunk and when the pool is empty).
   Overwrite-oldest is possible later at chunk granularity only (discard a SEALED chunk and count its
   `r0`); the choice is the user's.
7. **Loss channel:** status words on the map's own fd through `bpf()`, by reason and per owner; LOSS
   entries per shard in the stream.
8. **Order:** per (owner, shard) in reservation order; nothing across shards (7.3).
9. **Consumer API:** today's dlsym'd poll kept, plus a version-2 batch symbol; status through standard
   `bpf()` lookups. A standard perf-buffer view is a later stage (section 11).
10. **Record size:** fixed slots of `value_size`; one record size per map.
11. **Type:** a new declared type (1534, the next free number [inference, `F/delivery.md` c1]); 1527
    stays as the measured baseline until the user retires it.

---

## 10. Fit with bpftime

**Files that change** (`P/`):
- `runtime/include/bpftime_shm.hpp`: the enum value. `attach/nv_attach_impl/trampoline/default_trampoline.cu`
  :71-95 and `attach/nv_attach_impl/nv_attach_impl.cpp`:1021-1044: the hand-copied number.
- `runtime/src/handler/map_handler.cpp`: one case in each of the ten switches (`F/delivery.md` c3);
  `check_map_attr`: key 4, `value_size` a non-zero multiple of 8, `max_entries` <= 2^20.
- new `runtime/src/bpf_map/gpu/nv_gpu_record_chunk_map.{hpp,cpp}`: the segment object (header, status,
  chunk table, descriptor ring, pool), the consumer's poll, the status lookup.
- `runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`: a third registered kind with its own turn module and
  `broken` flag; the turn of 4.3; the exit path.
- `runtime/src/attach/bpf_attach_ctx_cuda.cpp`: a pre-pass that allocates the control and in/out blocks
  before any module is patched (as `prepare_device_hash_copies`, never under the binding guard), and the
  `map_info` fill.
- new `attach/nv_attach_impl/recchunk/`: `gpu_recchunk_layout.h` (the only definition of the offsets,
  for the host, the device function, the turn kernel and the pass), the device function built at sm_70
  and shipped as text (the devhash Makefile pattern).
- `attach/nv_attach_impl/nv_thread_local_routing.{cpp,hpp}`: accept helper id 25; read the fd from
  `param1`, the size from `param4`, the data slot from `param3`; never take the shared zero register of
  `ctx`/`flags` for the fd; emit the call; insert the text before the first function; a block that is
  not plain falls back instead of throwing. `nv_attach_impl.cpp`:1054-1055: run the pass when only this
  type exists.
- `attach/nv_attach_impl/probed_launch_activity.{hpp,cpp}`, `nv_attach_impl.cpp`:480-543,
  `nv_attach_impl_frida_setup.cpp`: `inflight`, event rings with pins, hooks for `cuGraphLaunch` and
  `cuLaunchKernelEx`.
- `default_trampoline.cu` (helper 25's refused branch and the module global), `gpu_helper_protocol.h`,
  regenerated `trampoline_ptx.h`; `nv_attach_impl.cpp`:2509-2527 to register each module's counter
  address.
- `runtime/syscall-server/syscall_server_main.cpp`, `syscall-server.version`, `syscall_context.cpp`,
  `runtime/src/bpftime_shm.cpp`, `bpftime_shm_internal.cpp`: the version-2 symbol; the old symbol
  dispatching on the type.
- tests: `runtime/unit-test/cuda/` (child-process harness, with a consumer process added),
  `attach/nv_attach_impl/test/` (routing on PTX text with ptxas).

**Routing pass or trampoline:** the protocol lives in routed code only, because it needs `.acquire` and
`.release` forms (sm_70); the trampoline holds the counted refusal.

**`map_info`:** `map_type` = the new number, `value_size` = `S`, `max_entries` = the effective `C`, `extra_buffer` =
the control block's device address (0 if none), `max_thread_count` = the pool's device pointer in this
process. Routed code has all of these as immediates and `N_s` from the layout header; the trampoline
branch reads none of them.

**Registers:** the call form passes three constants and `Wn` record words; the function body needs
about ten 64-bit temporaries [estimate]. The four kernels are at 32 / 255 / 56 / 32 registers and 48 /
8 / 36 / 48 warps per SM (`F/delivery.md` c8); mul_mat_q has no headroom. Not compiled: first check 9.

**Other devices:** below sm_70 the type is refused at attach with an error (the forms do not exist);
more than one memory synchronization domain: refused the same way.

---

## 11. Stage one and later

**Stage one.**
- The type; keys (SM, warp slot) and (SM); fixed slots; one record size per map.
- The routed writer (call form) and the trampoline's counted refusal.
- The turn kernel; both proofs; the launch hooks and event rings of 4.4; in-call delivery; the exit turn.
- Copy mode and in-place mode (they differ only in 4.5 and in what the consumer's pointer refers to).
- One owner with the pool; other processes counted; status slots; takeover with quarantine.
- The old poll symbol and the version-2 symbol; status keys.

**Later, each a separate decision.**
- Checked in-place mode (5.9).
- Publishing on the commit proof alone, for kernels that never end. It would add to the turn thread a
  `fence.proxy.alias` and a system-scope release after its acquires, and would rest on the reading of
  5.5. Not recommended before a need shows.
- A standard perf-buffer view: the tool's interposed `epoll_wait` copies published chunks into the
  buffer libbpf mapped, as it already does for CPU producer shards (`F/consumers.md` 1.3), with LOSS
  entries turned into `PERF_RECORD_LOST`. One copy, in the consumer's process, no per-record producer
  call (164-396 ns each).
- Column-wise chunks (word `j` of slot `i` at `chunk + (j*C + i)*8`) so that every store instruction of
  a warp is dense whatever the record size, if first check 1 shows large every-thread records cost by
  the line. The consumer then gathers a record or receives columns.
- Variable record sizes; overwrite-oldest; several owners sharing the pool; salvage of quarantined
  chunks; a warp reservation with a constructed mask; choosing `C` from the measured load.

**Out of scope:** delivery inside one launch; ordering across shards; a GPU reader in another process.

---

## 12. Risks, and what would falsify the design

1. **Stores to registered memory stay expensive in the routed writer** (the 54 ns and the 238-241 ns
   have inferred causes). Falsifier: first check 1. Fallback, kept cheap by construction (*placement
   switch*): the pool becomes a `cuMemAlloc` block (one immediate in routed code); the turn kernel
   copies sealed chunks that have the commit proof into pinned staging through the writers' address
   (literal, `F/basis.md` step 4); publication needs no completion proof; the agent copies staging into
   delivery chunks. Everything else is unchanged. That is then a device-payload design and this
   starting point has lost.
2. **The acquire on every reservation** (`CCTL.IVALL` in the application's warps) may cost more on a
   real kernel than the 0.09-0.14 ns per warp record seen on empty kernels. First check 2. There is no
   documented substitute for it (5.3).
3. **The precheck may not hold its price** on a word that other lanes are adding to. First check 3.
4. **Completion proof latency under graphs** (one to two replays, 14.3-28.6 ms on tg128) multiplies the
   chunks in flight: A2 needs a 5.1-9.0 MiB pool for a share the default 4 MiB cannot hold. If the pool this needs is unacceptable, the choices are device payload or the reading of 5.5.
5. **Hook coverage.** A launch path without a hook weakens the completion proof to the reading of 5.5
   for that kernel's records (4.4). The commit proof keeps integrity.
6. **In-place mode rests on I1.** If the user does not accept it, copy mode doubles the pool and adds a
   CPU copy of 0.30-0.70 GB/s at the consumer's limit, 5-13% of one core at the prototype loop's
   5.2-5.9 GB/s [computed].
7. **A warp's 32 reservations may not be consecutive** (ptxas aggregates an add on a warp-uniform
   address into one `ATOMG`, a compiler choice, `F/basis.md` step 1; whether an address made from
   `%smid`/`%warpid` qualifies is unknown). Then stores coalesce less. First check 4.
8. **Registers** on mul_mat_q (255, 60 spills). First check 9.
9. **Owner death while its GPU work is being torn down:** chunks it held are quarantined for that
   reason; a pool that loses chunks at every crash shrinks until the map is recreated.
10. **A module unloaded between turns** takes its refused counter with it; the counts since the last
    turn are lost. Not handled in stage one.
11. Unchecked assumptions inherited from the prototype: one memory synchronization domain; the staging
    alias question (D5 against D6, `F/basis.md` step 6).

---

## 13. First checks, with decision rules written now

All can be run with PTX overrides of the dumped module (`BPFTIME_CUDA_PTX_OVERRIDE_DIR`,
`W/proto/rec/make_ovr.py`) and module globals for the control words, without building bpftime, except
7 and 8. Resolution rule as `R/rec-current-20261128/RULES-rec-current.md` addendum 1.

1. **Head-to-head placement.** The writer of 3.1 with a fixed installed chunk large enough for the run,
   control words in a module global, payload (a) in the registered buffer of a 1527 map, (b) in a module
   global (device memory). rms_norm p32 every thread and lane 0; mul_mat_vec_q tg128 lane 0; slots of
   16, 56 and 128 B. *Rule:* host payload stays if (a) - (b) <= max(1.0 ns, resolution) per stored
   16-B record in every cell, and (a) at 128-B slots is no more than twice (a) at 16-B slots for the
   same 16-B record. If only the 56/128-B cells fail: keep host payload and schedule column-wise chunks.
   If a 16-B cell fails: placement switch (risk 1).
2. **The acquire.** `atom.acquire.gpu.add` against `atom.relaxed.gpu.add` in the same writer, rms_norm
   p32 every thread and mul_mat_vec_q tg128 lane 0. *Rule:* accept if the difference is <= 0.3 ns per
   stored record; above that, report to the user before building (no documented alternative).
3. **The drop path.** tg128 every thread with every shard full: precheck + `red`, against the add-only
   form. *Rule:* keep the precheck if it costs <= 0.06 ns per attempt and less than the add-only form;
   if the add-only form is within 0.01 ns, drop the precheck and the `DF`/`DN` words.
4. **Shard key and adjacency.** Record each slot index with its warp; keys (SM, warp slot) and (SM).
   *Rule:* (SM, warp slot) stays the default if at least 90% of full warps receive 32 consecutive slots
   and its cost is within resolution of (SM)'s; otherwise (SM) becomes the default (8 shards, fewer
   chunks).
5. **RoPE-K per-launch maximum.** One raw record run of RoPE-K lane 0 (2,162,688 records, 34.6 MB),
   per-launch maximum per (SM, warp slot) and per SM. *Rule:* default `C` for the A1 statement = the
   next power of two at or above twice the maximum; if the maximum exceeds 128 the A1 memory figure is
   restated before anything is built.
6. **Start-up facts** (no kernel timing): memory synchronization domain count is 1; `cuMemAllocHost`
   host pointer against device pointer. *Rule:* count != 1: stop; pointers differ: record that the
   `out` read rests on P53, as the prototype's does.
7. **Completion proof.** A small build of the hooks and event rings only: latency from a turn to the proof
   on pp512 and tg128; count of epochs proven per second. *Rule:* stage one keeps the rule of 4.4 if the
   median latency is <= one launch (pp512) and <= two graph replays (tg128), and no epoch stays
   unproven for more than three replays; if `cuGraphLaunch` cannot
   be hooked, tg128 falls back to in-call delivery and its cost is stated (+4.6 to +4.7 points measured
   for a turn-sized delivery).
8. **Two streams, integrity and identity** (pt_victim2, 196,608 attempts, two streams). *Rule:* 0
   records lost uncounted, 0 torn, `attempts = consumed + drops` exactly, in every run; anything else
   stops the build.
9. **Registers.** ptxas on the four llama.cpp kernels with the routed call. *Rule:* warps per SM stay
   48 / 8 / 36 / 48; if not, shrink the call (pass the record's address instead of words) and repeat.
10. **In-place evidence** (only if the user considers I1): agent-side and consumer-side sums over at
    least 10^9 records under load. *Rule:* any mismatch ends in-place mode for good; zero mismatches are
    "consistent with I1", never proof (the standing rule of `F/basis.md` section 6, item 3).

---

## 14. Decisions that are the user's

1. **New type (1534) or a changed 1527.** A changed 1527 lets the existing tools run with no source
   change at all; a new type keeps 1527 as the baseline. My position: new type.
2. **Policy when full:** drop-new (this design) or overwrite-oldest at chunk granularity.
3. **Loss channel:** status keys on the map fd plus LOSS entries (this design), a companion ARRAY as
   1533, or both.
4. **Ordering promise:** per (owner, shard) only, as stated in 7.3.
5. **Consumer API:** the bespoke poll kept and extended (this design); when to build the standard
   perf-buffer view.
6. **In-place consumption by the reader process:** accept I1 (zero copies), accept it only with the
   run-time check (one read pass), or require copy mode (one CPU copy, twice the pool). Under a strict
   reading of rule 1 the answer is copy mode, and then "no second copy" is not delivered across
   processes.
7. **Return codes:** negative errno (uapi, 1533) or today's 0-3.
8. **Default delivery mode:** thread mode with the event-based completion proof (new hooks on graph
   launches, which record one event per replay on the application's stream), or in-call at every
   synchronize (no new hooks; +0.7 to +1.0 points on pp512, +4.6 to +4.7 on tg128 measured for a
   delivery of this size).
9. **Defaults:** pool 4 MiB; `C` = max(`max_entries`, 128) with the 128 as a server-side setting, or
   another meaning for `max_entries`.
10. **Whether to run first check 1 before anything else and let it choose the placement**, which is
    what I recommend: this document's protocol does not depend on the answer, its starting point does.
