# Extracting the GPU map model as a storage layer, hosted by bpftime and Neutrino (2026-12-14)

User 12-14 ("写方案吧"). The plan only: nothing here is built or run. It is for the user to
accept or change first. No venue deadline drives it (user 12-14: not ATC 2027); the reason to do
it now is that "a storage layer another tool can host" is the one claim of the framing that rests
on code reading alone.

Sources (all on `benchmark-results/jetson`): `gpu/coupling-20261214` (the inventory),
`gpu/neutrino-smoke-20261214` (stock Neutrino on Orin, its patches), `gpu/neutrino-baseline-20261214`
(block_sched, stock Neutrino against ours on bpftime), `gpu/rsd-20261214`, `gpu/b1-bulk-20261214`,
`gpu/b2-chunk-20261214` (the record stream's delivery, B2 = current). bpftime at
`proto/map-model-70f7bc1f` 53d845356 (B2).

Names: thread-local map (1530), sum array (1531), per-thread array (1532), device hash map (1533),
record stream (1534). **Layer** = the extracted map model; **host** = the tool that patches
kernels and calls the layer (bpftime today, Neutrino next).

## 1. What the CPU side really depends on (read for this plan)

The inventory left the CPU-side map objects (~2,600 lines) as "deep". Reading their bodies, every
bpftime dependency is one of three kinds:

| Kind | Where | What the layer needs instead |
|---|---|---|
| **Storage only** | Every buffer is a `bytes_vec` on the segment manager: 1531/1532 values and status words (`nv_gpu_model_maps.cpp:85-86`), 1533 mirror and status (`nv_gpu_device_hash_map.cpp:664-666`), 1534's whole area (`nv_gpu_record_stream_map.cpp:57`). Their contents are plain words at fixed offsets (1534 is already one area with word indices) | A region of bytes the host gives the layer (pointer, size); the layer owns the layout inside it |
| **Cross-process coordination** | Owner claims by pid CAS + `kill(pid, 0)` (1531/1532 `get_gpu_mem_buffer`, 1534 producer and consumer); 1533's writer slots and owner claim are OFD locks on the file behind the mapping, found through `/proc/self/maps` (`open_segment_file`); "the server never runs GPU code" (`get_open_type`); the consumer wakeup (`notify_perf_event_consumers`) | Host services: who is alive, a lockable file (or none), a wakeup. The protocols themselves stay in the layer: they are what lets a reader in another process trust the words |
| **Read contract** | Status words (DELIVERIES, SYNCS_COVERED, ...), 1533's phases and mirror order, 1534's prod/cons positions and batch poll | Moves with the layer unchanged; it is the layer's API |

The one piece that is bpftime's own: 1533's phase 0, a CPU hash table (`fix_size_hash_map_impl`
from bpftime's userspace maps) that a bpftime loader may fill before the GPU starts. It stays in
bpftime; the layer takes the device copy's starting image (`devhash_image`) from the host.

So the 2,600-line item is mostly storage injection plus host services, not a rewrite. Not yet
read: whether 1533's OFD-lock path degrades cleanly on an anonymous (not file-backed) region; a
single-process host needs it to (section 4, X4).

Two more facts the plan relies on (checked):
- 1534's consumer claim accepts the producer's own pid (`claim_consumer`: `cur == pid` returns 0),
  so a reader thread inside the application works with the claims as they are.
- Neutrino patches each kernel in a forked Python process (`cuda.c:406-413`: `python process.py
  <workdir> <kernel>`), which reads probes from `NEUTRINO_PROBES`. Our emitters are C++ and put map
  bases into the PTX as immediates. So the host has to (a) allocate the layer's maps before the
  first patch and hand their descriptors to the patcher (a descriptor file in the work dir), and
  (b) call the emitters from Python (a C ABI in a shared library, through `ctypes`).

## 2. Decisions for the user

| # | Question | Options | Recommendation |
|---|---|---|---|
| D1 | Where does the layer live? | (a) a directory of the bpftime repo (`gpu_maps/`), on the proto branch, its own CMake targets; (b) a separate repository | **(a)**: the builds, tests, frozen-build scripts and results all key on this tree; a separate repo can be cut from the directory later |
| D2 | First map on Neutrino | (a) 1534 with block_sched; (b) 1531 with a gmem_bytes-like counter | **(a)**: the headline comparison (41% vs 63% on mmvq, 0.6% vs 26% on rope tg) is block_sched; stock gmem_bytes reads wrong numbers on this board (smoke test), so (b) has no clean stock baseline. block_sched's entry-to-exit state already lives in Neutrino's per-thread registers, so 1530 is not needed for it |
| D3 | Neutrino's reader | (a) a thread inside the application drains 1534 into Neutrino's trace format; (b) a separate reader process on a shared file mapping | **(a)** first: no cross-process setup on the Neutrino side; (b) only if a tool needs it |
| D4 | The 4x pass guard (now the binding limit on delivery) | change it during the extraction, or as its own step | **Its own step**, before or after, never inside a move: every move must be behaviour-preserving |

Neutrino's changes stay a patch series on our working copy (`proto/neut`, diffs in results), as
in the smoke test and baseline; nothing goes upstream.

## 3. Layout

The repo rules decide most of it: the syscall server creates map objects with no CUDA and no
attach includes; the agent's CUDA code links into the agent; moves touch only the moved module,
its build target and its docs (CLAUDE.md, "Change Size and Scope Discipline").

| Part | Contents (from today's files) | May include |
|---|---|---|
| `gpu_maps/layout` | `gpu_recstream_layout.h`, `gpu_devhash_layout.h`, `recstream.cu`, `recstream_reader.cu`, `devhash.cu` and their generated PTX headers | std only |
| `gpu_maps/emit` | The emitters, split out of `nv_thread_local_routing.cpp` (`sum_lookup`, `device_array_lookup`, `hash_lookup`/`hash_update`/`devhash_call`, `rec_output`, the by-value area code that is not llvmbpf matching) and the descriptor structs; a C ABI wrapper for other hosts | std, layout |
| `gpu_maps/store` | The CPU objects on a host-given region, the claims, the read API (lookups of values and status words, 1534's batch poll) | std, layout; no CUDA (the syscall server builds it) |
| `gpu_maps/deliver` | 1531/1532/1533 deliveries, 1534's blocks, scan and consume (B1/B2), the exit delivery | CUDA driver API, store, layout |
| `gpu_maps/host.h` | The interface a host implements (below) | std |

What stays in bpftime: the llvmbpf recognizers (~1,750 lines), the trampoline fallback, the map
handlers and `bpf()` entry points (now thin adapters: a `bytes_vec` region, then the layer), 1533's
phase-0 table, the Frida hooks, S2, S10's hook side, L1-L3, R1b.

The host interface (from the inventory's four, plus what reading the delivery added):

1. `descriptors()`: each map's type, region, device base and geometry, before patching.
2. `on_app_sync()` and `on_launch_noted()`: called from the host's hooks (bpftime:
   `probed_launch_activity`).
3. `agent_launch` bypass: the host's launch hook passes the layer's own kernels straight through.
4. `live_header(map, key)`: 1533's patch-time constant keys (S5).
5. Services: `pid_alive(pid)`, `lock_file()` (a file and offset for OFD locks, or none),
   `wake_consumers()`, `may_run_gpu()`.
6. `on_exit()`: the exit delivery.

## 4. Steps, ordered by the earliest answer

The question is whether a second host can run the layer at all, so one map goes all the way to
Neutrino first, with a stop/go gate, and the rest follows only after it.

| Step | What | Check (all must hold; any miss stops the step) |
|---|---|---|
| X0 | **Golden capture** on B2: patched PTX of the 71 probe objects (as L1-L3, R1b, B2), the suites' outcome (record stream 27/27, other GPU 81/81 + 1/1, nv_attach 127/128 with only `[ptx-failure]`), block_sched records decoded on rope tg (90,816, all fields as in the baseline), mmvq every record delivered | Captured twice, identical |
| X1 | **Layout and emit**: move the device text and the emitters into `gpu_maps/layout` and `gpu_maps/emit`; bpftime's routing calls them. Pure move, no logic change | 71 objects byte-identical to X0; suites as X0; `emit` builds in a target whose include path has no bpftime directory (enforced in CMake) |
| X2 | **1534 store and deliver**: the record stream's area, claims and batch poll into `store`, its agent (blocks, switch, scan, consume B2, exit) into `deliver`, behind `host.h`; bpftime's `nv_gpu_record_stream_map_impl` and agent become adapters | As X1, plus: B2-style reference test (old consume vs new, byte for byte, random rounds); X0's record checks; **timed** rope tg/pp and mmvq (block_sched) against B2, two passes, no difference beyond resolution (this path costs 8.95 ns per record: identical PTX does not excuse retiming) |
| X3 | **Neutrino slice (1534, block_sched)**: the shim allocates the record stream once per process, writes the descriptor file before the first patch, the patcher calls `emit` through the C ABI; launch wrapper rewritten so a launch with only layer maps does no sync, alloc, copy or file; sync and exit hooks; `agent_launch` bypass; in-app reader thread writes Neutrino's trace format | Every launch probed; record count = warps x launches on rope tg/pp and mmvq; decoded fields as in the baseline; the layer still builds without bpftime includes |
| **Gate G** | Three-way timed comparison, two passes: stock Neutrino, ours on bpftime (B2 build), ours on Neutrino. **Predictions are written in the rules before any run.** Go if ours on Neutrino delivers every record and is cheaper than stock Neutrino on every cell; stop and report otherwise | |
| X4 | 1531, 1532 on both hosts (store on a region, deliveries in `deliver`); first read whether 1533's OFD path degrades on an anonymous region | As X2 for bpftime; on Neutrino a counter tool against a hand-checked expected sum |
| X5 | 1533 (claim, seal, mirror; phase 0 stays in bpftime; `live_header` from the host) | As X2; 1533's own tests; on Neutrino a key-count tool |
| X6 | 1530 on Neutrino, if a tool needs state the DSL's registers cannot carry | Decided after X5 |
| P | The 4x guard (D4) and the guard's wall-clock vs CPU-time wording | Own rules, own timed check |

Every step: its rules written before its runs; behaviour-preserving moves only; each step frozen
(`builds/<tag>-<sha>`), committed and pushed on its own after the user's approval.

## 5. Size, roughly

From the line counts, not estimated per function: X1 moves ~2,240 lines (device text, emitters)
and splits one 2,204-line file; X2 moves the record stream's ~1,690 lines (map object and agent, .cpp + .hpp) and
adds the adapters; X3 is Neutrino-side (~400 lines of launch wrapper rewritten, a few hundred new:
descriptor file, C ABI calls from the patcher, hooks, reader thread). X1-X3 are the slice; X4-X5
are the larger half of the bpftime side (1533 alone is ~1,830 lines today). Effort xhigh for
X2, X3 and X5; high for X0, X1, X4.
