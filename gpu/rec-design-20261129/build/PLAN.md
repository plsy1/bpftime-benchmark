# Record stream (1534), stage one: build plan (2026-12-02)

What is built: `../STAGE1.md` (decided 12-02; checks C2 and C3 passed). Where: the prototype
worktree `/home/jetson/src/bpftime-proto-70f7`, branch `proto/map-model-70f7bc1f`, on top of
004216068 (the hash map round). Template: the hash map round (`git log 7d02d677..004216068`,
38 files). The integration points were mapped by a read-only reader (`CODEMAP.md`, abbreviations
RT routing pass, TR trampoline, MM delivery, MH map handler, SC syscall context).

## Calls on the risky points (my decisions; the spec leaves them to the build)

1. **Routing helper 25** (CODEMAP risk 1). The id filter (RT:1324) admits 25 only when its param1
   is a constant fd of a 1534 map; every other helper-25 block stays verbatim and never reaches the
   param4 fall-through (RT:1450-1466). `constant_fd` gets a parameter index (param0 for helpers
   1-3, param1 and param4 for 25).
2. **The geometry channel** (risk 2). `MapBasicInfo` is not changed. `extra_buffer` = the device
   block (0: refused); `max_thread_count` packs `E` (bits 23-0), `S / 8` (bits 31-24), and bit 32 =
   the process has buffers (0: counters-only block). The layout header defines the packing and
   the pre-pass fills it (the fill copies the declared `max_entries`, which may differ from `E`).
3. **Delivery: its own stream and its own state machine** (risk 3). The record pass runs on the
   delivery thread under `run_mutex` but on a second non-blocking stream, so it never queues
   behind a 1531/1533 snapshot and they never queue behind it. A pass in flight is a state, not a
   wait: each tick of the drain loop queries it once (consume if done), else launches when due.
   Every list of kinds (`first` / `start_delivery`, `nothing_to_deliver`, the exit loops, the
   logs, `deliver_in_sync_call` which skips 1534, `deliver_now`) learns the third kind.
4. **The sync listener** (risk 4): no second listener; `on_app_sync` already wakes the thread and
   the record pass reads `app_sync_count()` before its enqueue.
5. **Exit** (risk 5): inside `final_delivery_at_exit`, after the existing delivery, a record loop
   with its own deadline: row X, rescans until a pass takes nothing or the deadline less 0.2 s,
   then the counting pass (switch kernel only). Best effort, as the rest.
6. **Ownership** (risk 6): `OWNER_PID` compare-and-swap 0 -> pid in the map object's shm header,
   released only by the owner's own compare-and-swap (guarded by `owned_here()` against fork
   children); no takeover of a dead owner. The pinned-staging pointer check is new: unequal
   pointers refuse the map in that process.
7. **Status words** (risk 7): slots of `S` bytes as 1531 (`status_slot_bytes()`), so a lookup copies
   `S` bytes; key `0x40000000 + w`.
8. **Trampoline** (risk 8): a 64-bit generic add shim (`__nvvm_atom_add_gen_ll`, to be checked in
   the PTX), the 1534 branch inside the existing non-1527 branch; `trampoline_ptx.h` regenerated
   with clang++-16. Every patched module's sha changes: older override files go stale (stated).
9. **Throws** (risk 9): only the refused-map rule throws; every other unexpected form goes to the
   trampoline's counted refusal. Tests assert no throw on non-plain and non-constant blocks.
10. **Text** (risk 10): the RECSTREAM text is inserted before the first function under its own
    counter, beside DEVHASH text when both are used; the emitted call blocks contain no generic
    atomics and keep one statement per line.
11. **Alignment** (risk 11): routed only when `has_frame()`, `stack_slot()` gives `%SP`, the offset
    is a multiple of 8, **and the depot is declared `.align` 8 or more** (parsed from the
    `.local .align N .b8 __local_depotK[...]` line); otherwise row ALIGN.
12. **CUDA guards** (risk 12): every 1534 case in MH, the attr check and the CPU tests inside
    `#if BPFTIME_ENABLE_CUDA_ATTACH`; a non-CUDA syntax check at the end.
13. **Consumer claim** (risk 13): compare-and-swap of the consumer pid; released by the poll's
    explicit `bpftime_syscall_server__close_gpu_stream` (new) and at `map_free`; a holder that
    `kill(pid, 0)` reports gone is taken over (closes that never reach `bpftime_close` are covered
    by that).
14. **Segment budget** (risk 14): `check_map_attr` for 1534 computes `QE x SLOT + 8 KiB` against the
    segment and the byte cap, and returns before the generic tail.
15. **Layering** (risk 15): the batch struct in `runtime/include/bpftime_shm.hpp`, the poll through
    `bpftime_shm.cpp` / `bpftime_shm_internal.cpp`, the symbol added to `syscall-server.version`.

## Steps

Each step: code, its tests, a mutation check (each mutation must fail a test), a commit. Builds:
`cmake --build build-cuda --target bpftime_runtime_tests bpftime_nv_attach_tests -j4`; GPU tests under
the session's GPU lock (`flock -o`), bounded with `timeout`.

- **B1 layout header and test.** `trampoline/gpu_recstream_layout.h`: type id, word fields
  (COUNT 63-6, LAP 5-2, CLOSED 1, BUF 0), commit word, counter rows, device block regions (header,
  word line, reader state, counters, buffers), staging, queue entry header (epoch 31 bits, LATE,
  words - 1, index), status word indices, the `max_thread_count` packing, geometry from the
  declaration (floor, cap, QE), a layout fingerprint. `test/test_recstream_layout.cpp`
  `[recstream-layout]`.
- **B2 device functions.** `recstream/recstream.cu` (`__bpftime_recstream_emit(base, geom, ptr)`,
  `__bpftime_recstream_count(base, row)`, `__bpftime_recstream_layout_fp`), Makefile shipping
  `recstream_ptx.h` and `recstream_test_ptx.h` (harness and fault variants: relaxed W2, relaxed W4,
  W4 before W3). Tests: PTX text forms as `[devhash-layout]` does; GPU child tests: writers in a
  standalone kernel against a zeroed block (counts exact; slots unique; overshoot counted).
- **B3 reader kernels.** In `recstream.cu`: `bpftime_rec_switch`, `bpftime_rec_scan` (STAGE1 section 4)
  shipped as a module text loaded with `cuModuleLoadData`. GPU child tests over many passes: a
  writer stalled between W2 and W4, a lane that never commits, two streams, the never-wait rule;
  the identity checked after every pass from the staging headers. Controls: no quiet test, plain
  take, relaxed commit with a relaxed scan load.
- **B4 map object and CPU side.** `runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.{hpp,cpp}`:
  shm header (geometry, OWNER_PID, consumer claim, last epoch), producer status words, the queue,
  status lookups, the batch poll and the old symbol's per-record shim, the close function; MH cases
  (create with no CUDA call, attr check, lookup, update/delete/next-key EPERM or ENOTSUP, free);
  syscall-server symbol; CPU tests `[gpu-recstream-cpu]` including a consuming child process.
- **B5 the agent.** Pre-pass in `bpf_attach_ctx_cuda.cpp`: claim, `cuMemAlloc` + zero, pinned
  staging with the pointer check, or a counters-only block; registration as a third delivery kind
  with its own stream and pass state machine, the room rule, the triggers (5 ms record timer,
  synchronizes, 20 / 200 ms counters), the exit passes, NORING sums of counters-only processes,
  release at exit. GPU child tests `[gpu-recstream-device]` with stand-in writer kernels: records
  delivered once, identity exact at quiet points and at exit, absent consumer, two processes.
- **B6 routing and trampoline.** RT changes (calls 1, 9, 10, 11), TR branch and shim, regenerated
  `trampoline_ptx.h`; `test/test_recstream_routing.cpp` `[recstream-routing]` on PTX text (and ptxas
  for sm_87), and a GPU test running a routed module.
- **B7 end to end.** `pt_rec` declared as 1534 on llama.cpp: every attempt in exactly one status-word
  term, records delivered; then the five-map cost round with the real record stream.

Reviews: one independent code review after B3 (the protocol code) and one after B6 (the
integration), each by one reviewer, findings applied before the next step.
