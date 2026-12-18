# GPU device hash map (type 1533)

A hash map that GPU programs (`cuda__*` probes) use in device memory, without a host call per
operation, for the common counter idiom of bpf tools: look a key up, add to its value, and insert
the key with `BPF_NOEXIST` when it is missing. Keys are 32 bits, values 64 bits. The CPU sees the
values through a mirror that the agent's delivery refreshes after the application's
synchronizations, as it does for the sum array (1531).

Stage one of the design in the plan (results `gpu/hash-build-plan-20261127`, `PLAN-stage1.md`;
decisions D1-D16 there). This file is for tool authors and for whoever changes the code.

## How it works

1. **CPU phase.** The tool creates the map and may fill it with `bpf()` (updates, deletes,
   lookups). Writes go to a CPU table in the shared segment.
2. **The copy.** The first agent init that will instantiate a CUDA link claims the map (an open
   file description lock on a byte of the segment's file), seals it (CPU writes now fail with
   `EPERM`; writers in flight are waited for, at most a second) and copies the CPU table into a
   device block: an open-addressing directory of `key << 32 | row << 3 | state` headers, the values
   of rows below `r = min(max_entries, 512)` sharded over (SM, lane), the other rows one word each,
   a reservation count and loss counters. This runs in a pre-pass before init takes
   `map_binding_mutex` (`bpf_attach_ctx::prepare_device_hash_copies`).
3. **GPU programs.** The routing pass rewrites each constant-fd lookup into an inline hit path
   (the key's home slot, one load; a live header gives the thread's shard of the row) with a call
   of `__bpftime_devhash_lookup` behind it, and each update into a call of
   `__bpftime_devhash_insert`. Both functions are inserted once into the patched module.
4. **Delivery.** After the application's synchronizations (and every 20 ms while values change,
   200 ms otherwise) the owner snapshots the block on its own stream and writes the mirror, the
   status words and the companion status array. CPU lookups read the mirror.
5. **Takeover.** If the owner exits or dies, the next agent init that needs the map takes it over
   from the mirror.

## Writing a tool

1. **Declare the map and, optionally, its companion status array:**

   ```c
   struct { __uint(type, 1533); __uint(max_entries, 65536);
            __type(key, u32); __type(value, u64); } counts SEC(".maps");
   struct { __uint(type, BPF_MAP_TYPE_ARRAY); __uint(max_entries, 16);
            __type(key, u32); __type(value, u64); } counts_st SEC(".maps");
   ```

   Key 4 bytes, value 8, `max_entries` at most 2^22. The companion is an ARRAY (key 4, value 8,
   at least 16 entries) named the hash map's name cut to 12 bytes plus `_st`. It binds only when
   exactly one such array exists and exactly one 1533 map derives that name: two hash maps whose
   names share their first 12 bytes get no companion, nor does a name with two arrays.

2. **Return codes on the GPU.** An update returns 0, -17 (EEXIST: the key is there), -7 (E2BIG:
   no room), -22 (EINVAL: flags other than `BPF_NOEXIST`) or -1 (no device copy in this process,
   see 6). A delete returns -22. A lookup returns the value's address or NULL. Of the GPU maps,
   only 1533 gives GPU programs errno values.

3. **First touch and the counters.** When threads insert one new key at once, one wins and the
   others get EEXIST. Their increments are lost unless the program adds through a lookup after
   EEXIST, as the examples' counters do not. Each EEXIST and E2BIG is counted. An *unstable*
   EEXIST (or E2BIG) means the result came while the winner's slot was not yet published, so a
   lookup right after it may still return NULL. Companion words:

   | word | content |
   |---|---|
   | 0 | deliveries |
   | 1 | 1 when the exit delivery ran (best effort, as for 1531) |
   | 2 | the owner's pid |
   | 3 | application synchronizations the latest in-process delivery covered |
   | 4 | application synchronizations counted at exit |
   | 5 | probed launches noted after the last synchronization (at exit) |
   | 6-12 | EEXIST, E2BIG, unstable EEXIST, unstable E2BIG, bad flags, lookups and inserts that walked the whole directory |
   | 13 | the reservation count: rows handed out, never lower; after a takeover it includes rows the new image does not use, so it is reserved capacity, not live keys |
   | 14 | live slots |
   | 15 | refused slots |

   Words 3 and 4 equal means a delivery covered the last synchronization; with word 5 also 0, the
   values hold every add of the noted launches.

4. **The E2BIG window.** As in the kernel's htab, an insert can return E2BIG while the key that
   took the last place is not yet visible to lookups. Within one launch, whether a thread sees
   another thread's insert rests on the hardware's ordering (the headers are published with
   release stores and read with acquire or strong loads); across launches, stream order holds.

5. **Size the map above the number of keys, but not far above it.** An insert past `max_entries`
   leaves a refused slot in the directory. Refused slots stay, so a map that receives many more
   distinct keys than it holds fills its directory, and lookups of absent keys then walk all of it
   (word 11 counts them). In the other direction, a delivery that follows new keys reads and
   applies the whole directory (2 x `max_entries` slots, rounded up to a power of two), whatever
   the number of live keys: on the Orin about 0.3 ms per delivery at 512-1,024 entries and 7.8 ms
   at 262,144. A delivery runs after each of the application's synchronizations (and every
   20-200 ms), competing with the application for CPU and GPU, so an oversized map that keeps
   receiving keys costs the application throughput (S8, results `gpu/hash-build-20261127/s8`).
   A delivery with no new key since the last full one skips the directory (plan step S7, below).

   **Skipping the directory (plan `gpu/opt-plan-20261207` step S7).**
   - Every delivery first reads the reservation count with `ld.acquire.gpu`, in a kernel of its
     own, before any directory read.
   - When that count equals the one of the last full delivery, and that delivery left no claiming
     slot in the mirror, no key became live since. The delivery then reads only the known rows'
     values and the counters, and writes the listed live slots' values into the mirror.
   - **Why it is safe.** A claim's add on the count follows its slot's CAS; a later directory read
     sees the slot once the count read included the add; a slot becomes live only after its add.
   - **Tests.** `[gpu-devhash-device]` "A delivery skips the directory …": skip, new keys, a claim
     held before its add, the order. Its control reads the count after the directory and misses a
     key. Results `gpu/s7-build-20261210`.

6. **When GPU programs reach the device map.** Only through constant map fds, and only in modules
   patched after this process made its copy. A map without a copy when the process initialized its
   attach (another process owns it, the copy failed, or the map was created during that init) and
   any non-constant fd go to the trampoline, which answers NULL, -1 and -22 without a host call,
   for the modules patched then. Unlike 1531, the trampoline never serves 1533 through the host.
   `bpftimetool cuda` (the direct run) never uses the device map.

7. **Contracts.** Values change only by 64-bit adds (`__sync_fetch_and_add` on the u64) through a
   lookup's pointer. No stores through lookup pointers, on the GPU or the CPU.

8. **Prefill and dumps.** Fill the map before the first agent init that instantiates a CUDA link
   (the pre-pass seals it then). From the seal on, CPU updates and deletes fail with `EPERM`. A dump
   with `get_next_key` that crosses the copy may skip keys.

9. **Takeover.** The new owner keeps the same slots and renumbers the rows in slot order. Keys and
   adds made after the last delivery are lost with the old owner.

10. **CPU writers and the seal.** A writer of a running process that stays inside an update for
    more than 1 s during a seal delays the device copy (`SEAL_DEAD`) until it has finished. A
    writer whose process died, was killed or exec'd (into an image without the segment) is
    discounted: the kernel releases its slot's lock. Not discounted, so the copy stays disabled
    until the writer's process exits or the segment is recreated, if one dies in flight:
    - a writer in the overflow slot: more than 256 writing processes at once, a process without
      the segment file, or one whose locks the system refuses;
    - a vfork-style child killed in flight while its parent lives;
    - the threads an exec killed when the new image maps the segment again, unless it takes the
      same slot, as it usually does (the scan starts at its pid);
    - a holder whose lock a host released while it runs.

    A writer that died inside the table also leaves its stripe locked, as for HASH. Each process
    keeps one descriptor of the segment's file per 1533 map it writes or owns, until it exits or
    destroys the map.

11. **Owners.** An owner that died, was killed or exec'd is replaced at the next agent init that
    needs the map, in any pid namespace. An owner whose descriptor a host closed keeps its claim:
    no process of its pid namespace takes over while it runs and maps the segment, and it takes its
    lock back at its next delivery check. An owner of another pid namespace whose descriptor a host
    closed can be taken over while it runs, and both deliver until its next check. Children made
    without `fork` (`clone`, `clone3`) keep their parent's descriptors, so a dead owner's claim and
    a dead writer's slot stay held while such a child runs. The claim stays with the process until
    it exits or execs, even after the agent detaches.

12. **A malformed call block** (a 1533 helper call the routing pass cannot parse) leaves the whole
    module unprobed.

13. **Reading values.** The delivery writes the mirror one word at a time, so a `bpf()` lookup can
    copy a value while the next delivery writes it, as for 1531. Companion words are independent
    counters.

14. **A device fault in the hash snapshot** stops the CUDA context.

## Host process contract

- The copy and the claim never run under `map_binding_mutex` (a robust interprocess mutex that a
  death breaks for good), and every copy exists before any CUDA link of that init is
  instantiated: `map_basic_info` never changes after a link exists. The pre-pass runs only when
  the init will instantiate a CUDA link and this process handles the CUDA attach types; an agent
  without one never claims or seals a map, so a tool's later prefill is not refused.
- Any failure after the seal rolls the copy back: a first copy unseals (CPU writes work again) and
  empties the mirror, a takeover keeps PHASE 2 and the mirror, and the claim is given back.
  Nothing the pre-pass does throws out of init.
- Only the process whose copy is made stores the companion's index. A stored index is checked
  (an ARRAY with the derived name, key 4, value 8, at least 16 entries) before it is used, so a
  closed and reused slot is never written.
- The claim check reads the description's own lock lines in `/proc/self/fdinfo`, testing that the
  claim's byte lies in a line's range: the kernel merges one description's adjacent locks (writer
  slot 255 and the claim's byte 256 show as one line). An unreadable fdinfo, with the segment's
  file still at that number, counts as held.
- Not handled, as for 1531: the delivery holds the map object in the segment, so a process that
  unmaps its segment while a device map is registered crashes the delivery thread. The agent
  unmaps only at exit, after the exit delivery.

## Layout

| file | contents |
|---|---|
| `gpu_maps/layout/gpu_devhash_layout.h` | the block's and the staging's layout, states, hash, constants: the only definition (host, device, routing pass) |
| `nv_gpu_device_hash_map.{hpp,cpp}` | the CPU object: phases, CPU table, writer slots and claim on OFD locks, seal, images, mirror, takeover |
| `gpu_maps/layout/devhash/devhash.cu` | the device functions, shipped as `devhash_ptx.h`; `devhash_harness.cu`, the test kernels (`devhash_test_ptx.h`) |
| `nv_gpu_model_maps.cpp` | the copy (`make_device_hash_copy`), the hash snapshot module, the delivery |
| `attach/nv_attach_impl/nv_thread_local_routing.cpp` | the routing of 1533 calls and the devhash text's insertion |
| `runtime/src/attach/bpf_attach_ctx_cuda.cpp` | the pre-pass and the companion's binding |
| `attach/nv_attach_impl/trampoline/default_trampoline.cu` | the trampoline's 1533 answers (NULL, -1, -22) |

Regenerate the PTX headers after a change to their sources or to the layout header:

```bash
make -C gpu_maps/layout/devhash
make -C attach/nv_attach_impl/trampoline CLANG=clang++-16 ../trampoline_ptx.h
```

Tests: `[gpu-devhash-cpu]` (`runtime/unit-test/maps/test_gpu_device_hash.cpp`), `[devhash-layout]`
and `[hash-map-routing]` (`bpftime_nv_attach_tests`), `[gpu-devhash-device]` and its S5 part
`[gpu-devhash-s5]` (`runtime/unit-test/cuda/test_gpu_devhash_device.cpp`; every GPU configuration
runs in a child process under a deadline).

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### GPU Device Hash Map (1533)

Tool-facing contract and file map: `runtime/src/bpf_map/gpu/README.md`. For
changes:
- `gpu_maps/layout/gpu_devhash_layout.h` is the only
  definition of the block, the staging, the states and the hash, for the
  host, the device functions and the routing pass. Regenerate the PTX after
  changing it or `devhash/devhash.cu`: `make -C gpu_maps/layout/devhash`
  (`devhash_ptx.h`, `devhash_test_ptx.h`), and for the trampoline's 1533
  branches `make -C attach/nv_attach_impl/trampoline CLANG=clang++-16
  ../trampoline_ptx.h`.
- The trampoline stays sm_61-legal (its PTX target is sm_61): its 1533
  branches answer NULL, -1 and -22 with nothing newer. The device functions
  need sm_70 (`.relaxed`, `.acquire`, `nanosleep`) and go only into modules
  compiled for the device's architecture.
- The routing pass inserts the devhash text before the module's first
  function, not after its `.address_size`: the passes put the probe functions
  ahead of the module's own header, and text placed after that header came
  after its callers (ptxas refused the module, which then ran unprobed; test
  "ptxas accepts the routed module as the attach assembles it").
- Copies are made in the pre-pass at the start of
  `init_attach_ctx_from_handlers` (`prepare_device_hash_copies`), never under
  `map_binding_mutex` (a robust mutex a death breaks for good; the seal waits up
  to a second) and never after a CUDA link of that init exists (no
  `map_basic_info` may change then). `get_gpu_map_extra_buffer` and
  `get_gpu_map_max_thread_count` only read the cache.
- The claim check tests the claim's byte against each fdinfo lock line's range:
  the kernel merges one description's adjacent locks (writer slot 255 and the
  claim's byte 256). Comparing a line's start made an owner on slot 255 stop
  delivering.
- Tests: every GPU configuration runs in a child process under a deadline (a
  hung kernel cannot be stopped from inside a process); a child is an agent
  built as in production (segment created as the server would, reopened, a CUDA
  attach registered, `init_attach_ctx_from_handlers`). Waiting for a delivery:
  SYNCS_COVERED reaches the application's sync count, then one more DELIVERIES
  increment (the companion is written after the count). Catch test names
  must not contain commas (a filter splits at them).

### Record stream scan grid (12-13, step R2)

Every scanned delivery launches `bpftime_rec_switch` and then `bpftime_rec_scan`, which strides
over the records written by its grid's size. Its grid used to be (E + 255) / 256 blocks, so a
stream sized for a whole llama.cpp prompt (E = 2,162,688) launched 8,448 blocks per delivery,
nearly all exiting at once: 402 us per delivery against 13 us at the default size, and on tg128,
which delivers at every token, 6.9-7.0% overhead against 0.6% (results `gpu/rsx-20261213`). The
grid is now `scan_blocks(E)` = min((E + 255) / 256, 128), the default size's grid; streams at or
below the default size launch exactly the grid they did. Results: `gpu/r2-scangrid-20261213`.

### Record stream scan copy (12-19)

The scan's warp copies its valid slots' words together (gpu_maps 60ee023; the layer's README,
"Record stream: the scan's copy"). On hotspot (kernelretsnoop port, 32-B records, 29.58 M
delivered) the region went from 1,966.6-1,971.0 ms to 1,893.7-1,896.2 ms. The reader-kernel test
in `test_recstream_layout.cpp` counts two ballots, two `bar.warp.sync`s and one shuffle; the
`r-wide` device case (an 80-thread scan, a partial warp) caught a first version that stepped by
32 instead of the warp's lanes. Results: `gpu/sb-20261218`, `gpu/sc-20261219`.


### Record stream bulk consume (12-14, step B1)

The consume step used to copy every record by itself into the CPU queue (`write_entry`, about
11 ns each). Under the pass guard (no pass sooner than 4 x the last pass's CPU work) that held the
delivery thread to about a fifth of a core and delivery to about 17M records per second, so a
probe on llama.cpp's hot `mul_mat_vec_q` (about 33M records per second) lost about half its
records as stream-full whatever E was (results `gpu/rsd-20261214`). A staging slot (tag word + S
payload) and a queue entry (header word + S payload) have the same layout, so `enqueue_slots`
now copies each chunk of slots (bounded by the room and the queue's wrap) with one `memcpy` and
then walks the copied entries in the queue: the header replaces the tag, a short record's tail
is zeroed, unwritten slots are closed up by moving the next run down. Entries handed over and the
counts are those of the per-record form (a unit test compares both); the bulk copy may leave
copies in free entries past those handed over, never past the room. Drops on that probe fell
from 52% to 5.5-8.2%; its cost follows one line for both forms, about 4.3 ms per token plus
about 9 ns per record delivered. The delivery thread is still guard-bound at about 20% of a core.
Results: `gpu/b1-bulk-20261214`.

### Record stream consume chunks (12-14, step B2)

B1's chunk was as large as the room (up to about 214 MB at the largest stream), so the header walk
read every entry back from DRAM after the copy had streamed it there. Chunks are now cut at 64 KiB
(`ENQUEUE_CHUNK_BYTES`) and the walk finds the entries in cache. The `mul_mat_vec_q` probe above
now delivers every record (0 dropped at the largest stream, 0.3% at E 262,144); its cost, 41.0-41.3%
on tg128, is on B1's fitted line. Results: `gpu/b2-chunk-20261214`.

### Record stream delivery pacing (12-16)

The pass guard (no pass sooner than 4 x the last pass's work) made the gap between passes
proportional to the last pass's work, and the work to the records the gap let in: on llama.cpp's
`mul_mat_vec_q` (about 33M records per second at about 6 ns each) the loop's gain was about 1. One
slow pass started a doubling (210k, 320k, 700k, 1.4M, 2.8M, 5.5M records, about 12.5 ns each in the
growing passes) until a buffer filled: drops in every Neutrino-hosted run of 12-16, 11% after a
4 ms stall injected on purpose. The guard now measures the work as the delivering thread's CPU
time (launch and consume; the documented meaning, so preemption does not lengthen it) and never
puts a pass later than the time at which, at the rate the last pass saw between its two switch
launches, half of E would be waiting. Records come first: the thread keeps to a fifth of a core
only while that drops nothing. With the same injected stall the passes stop at E/2 and shrink
back; no drops in 5 + 2 Neutrino runs and the bpftime runs; the thread's share stayed at 17-18%.
The bound does not move a pass earlier than the record timer (5 ms), so small streams (E = 262,144)
still drop in bursts as before. `BPFTIME_GPU_REC_TRACE_KICK=<pass>:<ms>` (with the trace on) spins
the delivering thread in one pass to start such a runaway. Results: `gpu/pace-20261216`.


### Record stream wait-when-full mode (12-17)

A 1534 map declared with map flag `nv_gpu_record_stream_map_impl::F_WAIT` (1 << 30) loses no
record while its consumer keeps going: the layer's overflow channel (gpu-maps README, "Record
stream: wait when full"; results gpu/wait-plan-20261217, gpu/wait-20261217). bpftime's side:

- The map's creator sizes the area with the overflow's header and queue after the main area and
  formats it (`BPFTIME_GPU_REC_WAIT_ROUND_MB`, default 4; `BPFTIME_GPU_REC_WAIT_MS`, default
  1000), so every process sees the mode in the area; the owning agent's `make_block` makes the
  channel.
- At patch time the runtime's `rec_wait_ctl(fd)` (through `nv_attach_private_data`) gives the
  routing the channel's address; `record_output` then emits the wait variant and the module gets
  `recwait_ptx.h` after `recstream_ptx.h`. A map without the flag keeps its text.
- The consumer's poll walks the overflow queue first (batches flagged 2); its status words are
  lookups of `STATUS_KEY_BASE + 0x100 + w` (gpu_recwait_layout.h, `OS_*`).

## The gpu_maps layer (submodule `gpu_maps/`, repository plsy1/gpu-maps)

The map model's host-independent code (layouts, device code, PTX emitters, CPU-side views,
deliveries, C interface) lives in the gpu-maps repository, checked out as the submodule
`gpu_maps/`; its README describes the layer. Change it there and move the submodule. bpftime's
side of the boundary and the history of the extraction:

#### What stays in bpftime

The host finds map operations in its own probe code and splices the
emitters' text in. In bpftime that is `attach/nv_attach_impl/nv_thread_local_routing.cpp`:
the llvmbpf recognizers (helper call blocks, constant map fds, forwarded
keys, the record's frame slot), the thread-local area (1530, address and
by-value forms), the generic-to-global rewrite of adds, and the module
assembly (where the device functions' text goes). The record stream's
emitter takes the record's address in a register and whether the host could
place it in an 8-aligned slot (`record_output`'s `ptr_ok`); llvmbpf's frame
slot is how bpftime answers that.

#### Implementation notes

- Step X1 (12-14) moved the layout headers, device sources and PTX headers
  from `attach/nv_attach_impl/` (`trampoline/`, `devhash/`, `recstream/`)
  and the emitters from `nv_thread_local_routing.cpp`; `rec_output` was split
  into its llvmbpf recognizer (stays) and `record_output` (moved), with the
  frame looked at only for a size the stream takes, as before. The text they
  produce did not change: the patched PTX of the 71 probe objects of the
  reference set is byte-identical to B2's (results `gpu/x1-move-20261214`),
  and the regenerated PTX headers differ from the old ones only in their
  "Generated by" comment line.
- `gpu_maps_emit` is a static library linked publicly into
  `bpftime_nv_attach_impl`, so the agent and the syscall server carry it; a
  frozen build is still five files.
- Step X2 (12-15) moved the record stream's CPU side from
  `runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp` (to `store/`) and its delivery from
  `nv_gpu_record_stream_agent.cpp/.hpp` (to `deliver/`). The bodies are unchanged but for their
  call targets (a moved-lines diff checks it: results `gpu/x2-recstream-20261215`); the delivery's
  blocks are keyed by the area's address in the process and its generation instead of the map
  object. bpftime keeps `nv_gpu_record_stream_map_impl` (the segment buffer, the bpf() semantics,
  the per-record shim) and `recstream_agent::` as forwarders, and installs itself as the host
  (`recstream_agent::install_host`: at a map's creation in the loader, at the first block in the
  agent).
- Step X5 (12-16, the narrow cut) moved the device hash map's mirror (`store/hash_store`) and the
  device part of a copy (`deliver/model_deliver`'s `make_hash_block`: shards, block layout,
  upload, seeding the mirror, registration for delivery). bpftime keeps the claim, the seal, the
  writer slots, phase 0 (the CPU table) and the cross-process coordination, and calls
  `make_hash_block` after it holds the claim; a single-process host passes a
  `mirror_hash_target`, whose claim always holds. The host must be installed before
  `make_hash_block` (bpftime's `make_device_hash_copy` calls `install_host` first). Results
  `gpu/x5-hash-20261216`.
