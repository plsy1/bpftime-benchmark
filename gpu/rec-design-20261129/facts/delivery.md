# Delivery machinery of the device-model maps (1531, 1532, 1533) and how a type is added

Reader report for the record-ring design (BRIEF.md, 2026-11-29). Read only: nothing was built, run on
the GPU, or changed in git.

Paths used below:
- `P` = `/home/jetson/src/bpftime-proto-70f7` (branch proto/map-model-70f7bc1f, HEAD 004216068)
- `R` = `/home/jetson/src/results/gpu`
- `W` = `/home/jetson/src/bpftime-gpu-work`
- `MM` = `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`
- `RT` = `P/attach/nv_attach_impl/nv_thread_local_routing.cpp`
- `TR` = `P/attach/nv_attach_impl/trampoline/default_trampoline.cu`
- `MH` = `P/runtime/src/handler/map_handler.cpp`

Tags: [read] = read in the cited source; [measured] = a figure from the cited results file;
[computed] = arithmetic on cited figures; [inferred] = my conclusion, not stated in a source.

It builds on `R/rec-current-20261128/survey/reader_aad0e7.md` (today's 1527 path),
`reader_a190ad.md` (tools) and `reader_af6844.md` (earlier measurements) and does not repeat them.

---

## (a) The delivery thread

### a1. Where it lives and how it starts

- [read] All of it is in `MM` (1,453 lines): one process-wide `delivery_state` (`MM:422-457`, never
  destroyed), holding the registered sum/per-thread maps (`registered_map`, `MM:388-401`), the
  registered hash maps (`registered_hash`, `MM:406-420`), one CUDA context, one stream, two modules
  (array snapshot, hash snapshot), one `std::thread`.
- [read] It starts at the **first registration** in a process: `register_device_array` (`MM:1273-1318`)
  or `register_device_hash` (`MM:1001-1063`) records `owner = getpid()` and the current context
  (`cuCtxGetCurrent`, `MM:1310-1312`, `1039-1041`), then `start_delivery` (`MM:986-996`) does three
  things: `launch_activity().set_sync_listener(on_app_sync)`, `atexit(final_delivery_at_exit)`,
  `std::thread(drain_loop)`.
- [read] Registration is reached from the agent's map_info construction:
  `bpf_attach_ctx::create_map_basic_info` (`P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:740-800`, called
  per CUDA link at `P/runtime/src/attach/bpf_attach_ctx.cpp:647-648`) ->
  `bpf_map_handler::get_gpu_map_extra_buffer` (`MH:1940`, 1531/1532 branch `MH:1983-2003`) ->
  `nv_gpu_device_array_map_impl::get_gpu_mem_buffer` (`MM:1361-1453`), which allocates, zeroes and
  registers. 1533 is registered from the pre-pass instead (c4 below).
- [read] The syscall server (the tool's process) never makes a device copy:
  `if (... get_open_type() != shm_open_type::SHM_OPEN_ONLY) return 0; // the server never runs GPU code`
  (`MM:1363-1365`).

### a2. Stream and capture mode

- [read] One stream for all deliveries, `cuStreamCreate(&s.stream, CU_STREAM_NON_BLOCKING)`
  (`MM:520-521`, also `MM:573-574`).
- [read] Every delivery entry point makes the agent's context current and switches **the calling
  thread** to relaxed capture mode for its duration: `struct context_scope` (`MM:828-845`),
  `cuThreadExchangeStreamCaptureMode(&mode)` with `CU_STREAM_CAPTURE_MODE_RELAXED`, restored in the
  destructor. Comment: "this thread's calls must not invalidate another thread's global-mode capture
  (step0b C5, claim 10)". Used by `drain_loop` (`MM:852`), `final_delivery_at_exit` (`MM:940`),
  `deliver_in_sync_call` (`MM:972`), `deliver_now` (`MM:1325`).
- [read] The thread **never synchronizes** the stream or the context. It polls: `wait_stream`
  (`MM:493-507`) loops on `cuStreamQuery(s.stream)` with a 50 us `nanosleep` between polls, gives up at
  a deadline or on `stop`. Comment (`MM:490-492`): "a successful query behaves as the synchronize, PTX
  ISA 8.9.4".
- [read] The only `cuStreamSynchronize` calls in `MM` are on private one-shot streams during
  allocation (`MM:1433` zeroing a 1531/1532 copy; `MM:1216` uploading a 1533 block), each inside an
  `agent_sync_scope` so the hook does not count them as the application's
  (`P/attach/nv_attach_impl/probed_launch_activity.hpp:53-71`).
- [measured] Why these rules: an async copier next to global-mode capture invalidated 1,767 of 4,991
  captures; a context synchronize from the copier crashed the process (rc 139) in both passes; with the
  copier's own thread in relaxed mode, 0 (`R/step0-checks-20261115/README.md:83`,
  `R/step0b-checks-20261116/README.md:92`). On the prototype: 3,000 global-mode captures with deliveries
  every 1 ms (2,246) or inside each synchronize (3,004): 0 captures invalidated
  (`R/map-model-proto-20261116/README.md:109`).

### a3. Which CUDA calls are hooked, and what each does to delivery

- [read] **Five synchronize functions are replaced** (`gum_interceptor_replace`, only if the symbol
  is exported; `P/attach/nv_attach_impl/nv_attach_impl.cpp:527-543`): `cuStreamSynchronize`,
  `cuStreamSynchronize_ptsz`, `cuCtxSynchronize`, `cuCtxSynchronize_v2`, `cuEventSynchronize`. Each
  replacement calls the original and, on `CUDA_SUCCESS`, calls `launch_activity().note_app_sync()`
  (`P/attach/nv_attach_impl/nv_attach_impl_frida_setup.cpp:625-675`).
- [read] `note_app_sync` (`probed_launch_activity.hpp:68-77`): returns at once inside an
  `agent_sync_scope`; otherwise stores `notes_at_last_sync`, increments `app_syncs` (seq_cst) and calls
  the listener, which is `on_app_sync` (`MM:477-488`).
- [read] `on_app_sync`, default mode: sets `sync_pending` and notifies the delivery thread's condition
  variable ("One wake per batch of syncs", `MM:484-487`). With `BPFTIME_GPU_DELIVERY_AT_SYNC` set to
  anything but empty or "0" (read once, `MM:468-475`): calls `deliver_in_sync_call()` (`MM:967-980`)
  **on the application's thread, after the original synchronize returned and before the hook returns
  to the application**. It takes `run_mutex` without a timeout (`MM:973`), so it waits for a delivery
  the thread has in flight; its snapshot deadline is 1 s (`MM:977`).
- [read] In at_sync mode the listener does not wake the thread (`MM:480-483`); the thread still runs
  the timed deliveries: "with deliveries in the synchronize calls the thread only keeps the periodic
  ones" (`MM:854-855`).
- [read] **Launches do not trigger a delivery.** The launch hooks (`cudaLaunchKernel`,
  `cudaLaunchKernel_ptsz`, `cuLaunchKernel`; `nv_attach_impl.cpp:480-489`) call
  `note_launch_if_probed` (`nv_attach_impl_frida_setup.cpp:204-208`, `576-581`;
  `nv_attach_impl.cpp:1701-1735`), which records an event on the stream and bumps `notes`
  (`P/attach/nv_attach_impl/probed_launch_activity.cpp:16-47`). That feeds the host-call watcher and
  the status word LAUNCHES_AFTER_LAST_SYNC, nothing else.
- [read] **Graphs:** the hooked graph functions are `cuGraphAddKernelNode(_v2)`,
  `cuGraphExecKernelNodeSetParams(_v2)`, `cuGraphKernelNodeSetParams(_v2)`
  (`nv_attach_impl.cpp:490-513`); they only swap the kernel function on the late path. There is **no
  hook on a graph launch** (no `cuGraphLaunch`/`cudaGraphLaunch` string in
  `nv_attach_impl.cpp` or `nv_attach_impl_frida_setup.cpp`), and `note()` skips a stream being captured
  (`probed_launch_activity.cpp:22-25`). So graph replays are neither noted nor a delivery trigger;
  "graph launches are not noted" (`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:58-61`).
- [read] **Not counted as synchronizations:** "Synchronous copies and other implicitly synchronizing
  calls are not counted" (`R/map-model-proto-20261116/README.md:60`). No hook exists for
  `cuStreamQuery`, `cuEventQuery`, `cuStreamWaitEvent`, `cuMemcpyDtoH` (list of replaced symbols:
  `nv_attach_impl.cpp:480-543`).
- [measured] llama-bench items (warmup + 5 runs) made **859 application syncs on pp512 and 9,749 on
  tg128** (`R/map-model-proto-20261116/meas/out/p6-20261117-011958/run-pp-lat+sync/client.log:347`,
  `.../run-tg-lat+sync/client.log:319`; README:148). tg128 runs 99.2% of its kernels inside graphs
  (`R/step0-checks-20261115/README.md:84`); on every workload a delivery follows a counted sync or a
  timer, never a launch.
  [computed] 9,749 / (5 x 128 + 1 tokens) = about 15 syncs per generated token; 859 / 6 = about 143 per
  512-token prefill.

### a4. Cadence constants (all read once, at registration, in the application's process)

| constant (env, default) | 1531 and 1533 | 1532 | source |
|---|---|---|---|
| period while the values change (`BPFTIME_GPU_DELIVERY_BUSY_MS`) | 20 ms | 1,000 ms (`..._PERTHREAD_BUSY_MS`) | `MM:1282-1285`, `1015` |
| period while they do not (`BPFTIME_GPU_DELIVERY_IDLE_MS`) | 200 ms | 2,000 ms (`..._PERTHREAD_IDLE_MS`) | `MM:1286-1289`, `1016` |
| minimum gap between deliveries triggered by an uncovered sync (`BPFTIME_GPU_DELIVERY_SYNC_GAP_MS`) | 2 ms | 1,000 ms | `MM:1292-1293`, `1017-1018` |
| stream poll interval | 50 us | | `MM:504` |
| thread's first due time; retry after a set-up that timed out | 20 ms | | `MM:853`, `640` |
| nothing registered: next look | 200 ms | | `MM:634` |
| snapshot deadline, in-call and exit | 1 s | | `MM:977`, `943` |
| exit: wait for the thread / for `run_mutex` | 500 ms / 200 ms | | `MM:927`, `939` |

- [read] "Changed" is decided per delivery: for arrays, any word that differs from the shared copy
  (`MM:691-697`); for a hash map, an FNV-style sum over the whole staging buffer against the last one
  (`MM:777-780`, `805`).
- [read] Due logic in `deliver_locked` (`MM:649-661`, `737-747`): a map is due at `next_due_ns`, or
  at `last_ns + sync_gap_ns` if the application's sync count differs from the count its last delivery
  covered; in at_sync mode every map with an uncovered sync is due now and the others are skipped; at
  exit all are due. [inferred] In the default mode a 1531/1533 map is therefore delivered at most once
  per 2 ms however often the application synchronizes.
- [read] Deliveries are serialized by `run_mutex` (`MM:424`), and all maps of the process are handled
  one after another on the one stream, each with its own launch and wait (`MM:649-725`, `733-816`).

### a5. The ordering argument the code states

- [read] `deliver_locked` reads `app_sync_count()` **before** it enqueues each snapshot (`MM:646`) and
  stores that count as SYNCS_COVERED afterwards (`MM:700-703`). Comment (`MM:612-619`): "everything of
  the kernels those synchronizations waited for happens before the snapshot's reads (PTX ISA 8.9.4:
  completion of a stream's last task synchronizes with the return of its synchronize; the hook's count
  increment follows that return; the drain thread reads the count before the call that enqueues the
  snapshot, whose start synchronizes with the snapshot's start)".
- [read] The snapshot may run **while later application kernels run**: nothing stops the
  application between its synchronize and the snapshot. For 1531/1532 that is covered by the load
  form (b1). `R/map-model-proto-20261116/README.md:37`: for the tool's process "it rests on the CPU's
  memory model (step0b claim 8: partly documented)".

### a6. The exit path

- [read] `final_delivery_at_exit` (`MM:895-963`), registered with `atexit`: returns in a fork child
  (`owned_here()`, `MM:459-463`, `898`); writes SYNCS_AT_EXIT and LAUNCHES_AFTER_LAST_SYNC to every map
  (`MM:902-922`); stops the thread and waits at most 500 ms for it, joining only if it ended ("never
  join: a thread stuck in the driver would hold the exit", `MM:931-934`); takes `run_mutex` for at most
  200 ms; runs one delivery of every map with a 1 s deadline; sets EXIT_DELIVERY (`MM:704-707`,
  `787-790`); logs totals.
- [read] It is best effort. Comment (`MM:889-894`): "CUDA calls after main are undefined by the
  programming guide (\"using any of these interfaces ... during program initiation or termination after
  main will result in undefined behavior\"), so the documented content of a map is that of the last
  in-process delivery (status SYNCS_COVERED); this one sets EXIT_DELIVERY."
- [measured] A program that exits without synchronizing after its last launch: `pt_exitfast` delivered
  24,576 of 73,728 exits in both modes; status showed 0 synchronizations
  (`R/map-model-proto-20261116/README.md:110`). Default mode on llama.cpp: `lat`'s last sync was
  covered in-process, `hist`'s was not (829-857 of 859; README:148) and its last values came from the
  exit delivery (README:254).
- [read] A process that is killed runs no exit handler. Nothing in `MM` handles that for 1531/1532
  beyond the owner check of a7.

### a7. Several application processes, and a process that exits

- [read] **1531/1532: one delivering process per map.** `get_gpu_mem_buffer` claims the map with a
  CAS on status word OWNER_PID (`MM:1381-1399`): if the stored pid is another live process
  (`kill(pid, 0) == 0`) the caller gets no device copy and an error log: "delivered by process {}; this
  process ({}) gets no device copy (its lookups return NULL)". A dead owner's pid is replaced.
- [read] What the losing process's programs then do: `map_info.extra_buffer` is 0, the routing pass
  keeps the trampoline call (`sum_has_copy` false, `RT:735-739`, `1380`), and the trampoline's
  `sum_array_offset` returns NULL (`TR:273-277`). [inferred] Its adds are simply not made and are not
  counted anywhere; only the agent's log says so.
- [inferred] **A later owner starts from zero and overwrites.** The new owner allocates and zeroes a
  fresh copy (`MM:1424-1433`), and each delivery stores the staged value into the shared word whenever
  it differs (`MM:691-697`), so the first delivery of a second owner replaces the totals the first
  owner delivered. Nothing accumulates across owners for 1531/1532.
- [read] **1533** uses an open-file-description lock as the claim and a takeover from the delivered
  mirror: "If the owner exits or dies, the next agent init that needs the map takes it over from the
  mirror" and "Keys and adds made after the last delivery are lost with the old owner"
  (`P/runtime/src/bpf_map/gpu/README.md:30-31`, item 9 at :105-106). Each delivery first checks the
  claim (`still_holds_claim`, `MM:749-762`); a lost claim stops that map's deliveries for good.
- [read] Stated limit: "several GPU processes per segment (refused)" is under "Not done"
  (`R/map-model-proto-20261116/README.md:260`). Also not done: `cudaDeviceReset` (frees the device
  copies; README:128, 261).
- [read] Fork children: `owner` is the registering pid; `deliver_in_sync_call`, `deliver_now` and the
  exit handler all return in a process whose pid differs (`MM:970`, `1323`, `898`).
- [read] Lifetime: the first device copy takes one reference on the map for the rest of the process
  (`MH:1988-2001`; 1533: `bpf_attach_ctx_cuda.cpp:687-690`), so a tool's close cannot free the object
  under the delivery. Not handled: a process that unmaps its segment while a map is registered crashes
  the delivery thread (`P/runtime/src/bpf_map/gpu/README.md:159-161`).
- [read] The delivery thread suppresses the agent's own probes only around the claim check
  (`attach_callback_suppression_scope`, `MM:751-755`: "it takes a process-local mutex and makes system
  calls: no probe of this thread may run inside"). [inferred] Anything a ring delivery adds that makes
  system calls on this thread (a futex wake, a file lock) needs the same scope.

---

## (b) The snapshot step

### b1. The array snapshot kernel (1531, 1532)

- [read] Source: a PTX string in `MM:148-201`, `.version 7.0 .target sm_70`, entry
  `bpftime_model_snapshot(p_src, p_dst, p_n, p_w, p_s)`. Loaded with `cuModuleLoadData` at the first
  delivery, with a warm-up launch so that compilation counts as set-up (`MM:510-541`).
- [read] What it computes (`MM:142-147`): `dst[e * W + w] = sum over s < S of src[(e * S + s) * W + w]`.
  Each thread takes word `i = ctaid * ntid + tid` and then every `nctaid * ntid`-th word after it
  (`MM:164-171`, `196-197`): a strided loop, so the grid does not have to cover the words.
- [read] **Load form:** `cvta.to.global.u64 %rd17, %rd14; ld.relaxed.gpu.global.u64 %rd15, [%rd17];`
  (`MM:187-188`). Stated reason (`MM:143-147`): "the form of the programs' adds into the copy (atom/red
  .global ...): the same address in the same state space, so the load and the adds are morally strong
  (PTX ISA 8.7)". The store into staging is a plain `st.u64 [%rd16], %rd12` (`MM:195`).
- [read] Launch geometry: `blocks = min((n + 255) / 256, 1024)`, 256 threads per block, on the
  delivery stream (`MM:665-672`): at most 262,144 threads.
- [read] The limit the code names: the morally-strong argument "assumes one memory synchronization
  domain ... Not checked at run time" (`R/map-model-proto-20261116/README.md:129`).

### b2. The hash snapshot kernel (1533)

- [read] A second PTX string, `MM:231-350`, its own module, warm-up and `hash_broken` flag
  (`MM:559-608`), "so a failure there leaves the arrays' deliveries alone" (`MM:433-434`). Items: one per
  directory slot, then one per loss counter (7), then the reservation count (`MM:205-216`).
- [read] **Load forms:** slot headers with `ld.acquire.gpu.global.b64` (`MM:275`), "it pairs with the
  inserts' st.release.gpu of live and refused: a live header's first add is seen" (`MM:207-209`);
  row words, counter shards and the count with `ld.relaxed.gpu.global.u64` (`MM:297`, `307`, `330`,
  `342`).
- [measured] At `.version 7.0` the acquire load compiles to `LDG.E.64.STRONG.GPU` + `CCTL.IVALL`
  (`R/hash-build-20261127/README.md:17-18`).
- [inferred] This is the nearest existing precedent for **a GPU reader that runs next to writers and
  is argued from the PTX memory model**: writers publish a word with `st.release.gpu.global` and count with
  `red.relaxed.gpu.global.add` (`P/attach/nv_attach_impl/devhash/devhash.cu:156-173`), the snapshot
  acquires that word and reads the rest relaxed.

### b3. Staging memory

- [read] **Pinned host memory, one buffer per registered map, sized once at registration**:
  `cuMemAllocHost` + `cuMemHostGetDevicePointer` (`MM:1297-1304` arrays; `MM:1022-1032` hash). The
  snapshot kernel writes it through that device pointer; the CPU reads it through the host pointer
  after the stream query succeeded. "pinned staging memory that only it writes"
  (`nv_gpu_model_maps.hpp:149`).
- [read] Sizes: arrays `entries * words_per_entry * 8` bytes, i.e. the size of the CPU's copy, shards
  already summed (`MM:1296`); hash `staging_for(max_entries).total` = 16 B per directory slot + 56 B of
  counters + 8 B (`P/attach/nv_attach_impl/trampoline/gpu_devhash_layout.h:234-249`).
- [measured] `lat`: device 532,480 B (260 words x 256 shards), staging 2,080 B, shared 2,080 B. `hist`
  (1532, 1,048,576 thread indices x 4 kernels): 33,554,432 B three times: device, staging, shared
  (`R/map-model-proto-20261116/README.md:205-212`).
- [read] A staging allocation that fails leaves the map **undelivered** with only an error log
  (`MM:1300-1303`); for 1533 the registration fails and the copy is rolled back (`MM:1026-1031`,
  `1230-1231`).

### b4. The copy into the shared segment, and what the CPU reader sees

- [read] **Arrays** (`MM:689-709`): a word-by-word loop over the staging buffer; a shared word is
  stored (relaxed atomic store) only if it differs. Then SYNCS_COVERED (or EXIT_DELIVERY at exit), then
  `DELIVERIES` incremented with a **release** fetch-add. The reader's `elem_lookup` first loads
  DELIVERIES with **acquire** (`MM:101-116`, "pairs with the delivery's release increment") and returns
  a pointer into the shared values.
- [read] So the CPU's copy is **overwritten in place, word by word, with no generation or seal**: "The
  delivery writes the mirror one word at a time, so a `bpf()` lookup can copy a value while the next
  delivery writes it, as for 1531" (`P/runtime/src/bpf_map/gpu/README.md:136-138`).
- [read] **Status keys of 1531/1532:** a lookup of key `max_entries + i` returns status word i
  (`MM:107-110`): 0 DELIVERIES, 1 EXIT_DELIVERY, 2 OWNER_PID, 3 SYNCS_COVERED, 4 SYNCS_AT_EXIT,
  5 LAUNCHES_AFTER_LAST_SYNC, 8 words in all (`nv_gpu_model_maps.hpp:46-70`). The harness loader dumps
  them (`W/proto/tools/pt_loader.c:7-8`, `213-220`). `elem_update` is EPERM (`MM:118-124`).
- [read] **1533's mirror and seal** (`P/runtime/src/bpf_map/gpu/nv_gpu_device_hash_map.{hpp,cpp}`):
  - Phases 0 CPU / 1 SEALING / 2 DEVICE; "Every read path loads PHASE with acquire first"
    (`nv_gpu_device_hash_map.hpp:10-16`). In phase 2 `elem_lookup` reads the mirror
    (`nv_gpu_device_hash_map.cpp:899-902`); CPU updates and deletes are EPERM from the seal on
    (`:918-921`, `936-938`).
  - The seal keeps CPU writers out without a lock a dead process could hold: per-process writer slots
    held by OFD locks, seq_cst increment-then-load against store-then-read, a 1 s bound
    (`nv_gpu_device_hash_map.hpp:18-31`; `seal` at `.cpp:1108`).
  - `apply_delivery` (`.cpp:1302-1394`): copies the staging into thread-local scratch, guards and
    repairs it against the mirror, then **pass A** values (relaxed), **pass B** the occupancy of new
    slots, a release fence, **pass C** changed headers in ascending slot order with release stores,
    then the counters, count, live and refused status words. `finish_delivery` (`.cpp:1396-1400`)
    increments DELIVERIES with release. "A reader that acquires a header sees its value and every slot
    the same delivery filled" (`.hpp:40-41`).
  - Status words 0-5 as 1531's, 6-12 seven device loss counters, 13 reservation count, 14 live,
    15 refused (`.hpp:56-69`), also copied into a **companion ARRAY map** found by name
    (`MM:792-798`; binding rules `bpf_attach_ctx_cuda.cpp:536-633`), so a tool reads them with a plain
    `bpf_map_lookup_elem`.
- [read] Every delivery handles **the whole map**: all `n` words of an array (`MM:665`, `691`), all
  directory slots of a hash map in the kernel and in about seven CPU passes (`MM:778-781`;
  `.cpp:1307-1379`). There is no dirty tracking on the device and no partial delivery.

### b5. Measured delivery costs

| what | figure | source |
|---|---|---|
| `lat` (1531, 260 words x 256 shards), default mode, per delivery | pp512 0.61-0.65 ms average, longest 3.9-4.1 ms (882-1,072 deliveries); tg128 0.30-0.31 ms, longest 15.9-16.3 ms (1,842-1,845) | `R/map-model-proto-20261116/README.md:218-219` |
| `lat`, in-call | pp512 0.37-0.43 ms, longest 2.1-4.2 ms (1,618-1,624); tg128 0.14-0.15 ms, longest 0.8 ms (10,244-10,245) | README:220-221 |
| `lat`, split of single deliveries (the log prints deliveries 1-3, the exit one and any over 20 ms, `MM:820-824`) | GPU not busy: 113-196 us (launch 8-80, wait 90-114, copy 1-10); behind the application's kernels: 565-682 us (launch 54-100, wait 490-574, copy 1-3) | `R/map-model-proto-20261116/meas/out/p2-20261116-232528/run-pp-lat/client.log:345`, `run-tg-lat/client.log:317`; `p6-20261117-011958/run-tg-lat+sync/client.log:108-110, 317`; deliveries 1-3 of `meas/out/p*/run-*-lat/client.log` |
| `hist` (1532, 4,194,304 words = 32 MiB) | 7.9-8.0 ms average, longest 21 ms (47-52 deliveries); single delivery 7,865 us = launch 64 + wait 1,764 + **copy 6,030**; the first copying delivery 19.3-20.9 ms with copy 17.4-19.0 ms (every word differs from the zeroed shared copy) | README:222; `p2-.../run-tg-hist/client.log:223, 225`; `p6-.../run-pp-hist+sync/client.log:61-62`; delivery 2 lines of `meas/out/p*/run-*-hist/client.log` |
| cost to the application, `lat` in-call against default | +0.7 to +1.0 points (pp512), +4.6 to +4.7 (tg128) | README:38, 146-147 |
| cost to the application, `hist` in-call | 35.8-36.0% (pp512), 87.4% (tg128); 6.4-6.5 s and 67.2-67.4 s of copying per item | README:36, 149, 225 |
| set-up of the array snapshot (module load + first launch) | about 1 ms in the llama runs; 172-371 ms in victim and stress runs (cause not logged); 134 ms in `pt_exitfast` | README:225 |
| 1533, 512 / 1,024 rows, GPU free | 318-349 us per in-process delivery, longest 407-528 us; exit delivery 223-251 us | `R/hash-build-20261127/s8/S8-result.md:104-107` |
| 1533, 260-entry map on llama.cpp | 0.34 ms each, 0.53 s for about 1,560 deliveries | S8-result.md:30-31, 203-204 |
| 1533, 262,144 entries (524,288 slots) | 7.2-7.8 ms per delivery; 1,640-1,770 deliveries = about 12 s per tg128 process; costs the application 0.05-0.07 s per tg128 run; rms_norm prefill 0.6-0.9% -> 2.4-2.7% | S8-result.md:24-28, 119-122 |
| 1533 behind a slow probed kernel | in-process deliveries took 40-110 ms: "its own work is below 0.5 ms at these sizes", the rest is the wait | S8-result.md:113-116 |
| 1533 hash snapshot set-up | 0.35 s once (0.62 s while a probed kernel competes) | S8-result.md:109-110, 117-118 |
| S5 regression of the shared delivery code on 1531 | `lat_mmvq` +0.1267 ns per thread against +0.1273 before: nothing measurable | `R/hash-build-20261127/s5/S5-result.md` ("Final runs") |

- [computed] `hist`: the snapshot kernel moved 33.5 MB (read) into 33.5 MB (pinned) in about 1.77 ms,
  about 19 GB/s of reads; the CPU loop over 4,194,304 words took 5.7-6.4 ms, about 5.2-5.9 GB/s. The
  CPU copy, not the kernel, is the larger part of a big delivery.
- [inferred] **The floor of one delivery is about 0.11-0.2 ms** (one launch on the agent's stream plus
  at least two 50 us polls), and on a busy GPU about 0.5-0.7 ms because the snapshot kernel waits
  behind application kernels ("in-process deliveries wait for the application's kernels",
  S8-result.md:32; same-context stream priority never preempted a running kernel, BRIEF section 3).
- [measured] **step0 e3 part B is not this thread.** Its copier was a standalone `LD_PRELOAD` shim
  using `cuMemcpyDtoHAsync` on its own stream at a set rate (`R/step0-checks-20261115/e3-copyout/README.md`,
  table of copier configurations): 1 MiB every 1 ms 0.3% / 0.6% (pp512 / tg128), 16 MiB every 1 ms
  3.5% / 7.9%, continuous 5.4% / 12.2%; DtoH 20.6 / 26.0 / 28.3 GB/s for 64 KiB / 1 MiB / 16 MiB idle
  and 3.3 / 6.3 / 6.9 GB/s while a writer saturates DRAM (`R/step0-checks-20261115/README.md:82-84`).
  The prototype's delivery uses a snapshot kernel that stores into pinned memory, never a DtoH copy; no
  results file compares the two for the same bytes (gap).

---

## (c) Adding a device-model map type, end to end

The list below is what 1531 and 1533 touched. Line numbers are HEAD 004216068.

### c1. The type number

- [read] `P/runtime/include/bpftime_shm.hpp:136-156`: the model's types are `GPU_MAP_OFFSET (1500) +
  BPF_MAP_TYPE_ARRAY (2) + 28..31` = 1530, 1531, 1532, 1533; `BPF_MAP_TYPE_MAX = 2048` (:158).
  `BPF_MAP_TYPE_GPU_RINGBUF_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_RINGBUF` = 1527 (:129).
  [inferred] 1534 is the next free number of that series; step0b's C1 used 1540 for a test type
  (`R/step0b-checks-20261116/README.md:29`).
- [read] The same numbers are repeated by hand in `TR:71-95`, in
  `P/attach/nv_attach_impl/nv_attach_impl.cpp:1021-1044` (literals 1530-1533), in
  `gpu_devhash_layout.h:43` and in the harness (`W/proto/tools/pt_common.h:12-17`). A tool declares
  the number directly: `__uint(type, 1533)` (`P/runtime/src/bpf_map/gpu/README.md:37-39`).

### c2. Creation in the syscall server

- [read] `bpf(BPF_MAP_CREATE)` passes `attr->map_type` through unchanged
  (`P/runtime/syscall-server/syscall_context.cpp:871-905`); on an integrated GPU only the CUDA-IPC
  types are remapped (`gpu_map_type_without_cuda_ipc`, `P/runtime/include/bpftime_shm.hpp:166`). No
  server code is specific to 1530-1533.
- [read] `bpf_map_handler::check_map_attr` (`MH:1125`): 1531/1532 need `key_size == 4`, `value_size` a
  non-zero multiple of 8, `max_entries <= 2^30` (`MH:1169-1175`); 1533 `key 4, value 8`,
  `max_entries <= 2^22` (`MH:1180-1186`). 1527 has no case (default: accepted; reader_aad0e7).
- [read] `bpf_map_handler::map_init` (`MH:1219`): 1530 at `MH:1647-1653`, 1531 at `1654-1660`, 1533 at
  `1661-1667`, 1532 at `1668-1678`. Each constructs the object in the shared segment and nothing else:
  **no CUDA call in the server** (contrast 1527, which creates a CUDA context in the tool and halves the
  thread count on `bad_alloc`, `MH:1574-1620`).
- [read] The object holds only what the CPU reads: 1531/1532 a `data_buffer` of `max_entries x
  thread_count x value_size` bytes and a status buffer (`MM:79-99`); 1533 a CPU table, the mirror and
  status words.

### c3. The map handler

One `case` per type in each switch of `MH` (all inside `#if BPFTIME_ENABLE_CUDA_ATTACH` for the GPU
types):

| function | lines of the model types |
|---|---|
| `get_userspace_value_size` (value x thread count for per-thread types) | `MH:100-107` |
| `map_lookup_elem` (`MH:142`) | `327-342` |
| `map_update_elem` (`MH:496`) | `673-688` |
| `bpf_map_get_next_key` (`MH:709`) | `861-876` |
| `map_delete_elem` (`MH:898`) | `1071-1086` |
| `check_map_attr` (`MH:1125`) | `1161-1186` |
| `map_init` (`MH:1219`) | `1647-1678` |
| `map_free` (`MH:1707`) | `1824-1835` |
| `try_get_device_hash_map_impl` (typed accessor) | `1866-1872` |
| `get_gpu_map_max_thread_count` (`MH:1882`) | `1918-1934` |
| `get_gpu_map_extra_buffer` (`MH:1940`) | `1983-2014` |

- [read] New sources are listed in `P/runtime/CMakeLists.txt:110-111`; the pass in
  `P/attach/nv_attach_impl/CMakeLists.txt:33`. The non-CUDA build must still compile the touched files
  (checked in S5: `R/hash-build-20261127/s5/S5-result.md`, "Final runs").
- [read] 1527's consumer entry is separate and not a `bpf()` command:
  `bpftime_syscall_server__poll_gpu_ringbuf_map` (`P/runtime/syscall-server/syscall_server_main.cpp:745`)
  (reader_aad0e7).

### c4. The agent-side device allocation

- [read] **1531/1532, lazily, under the binding guard.** `get_gpu_mem_buffer` (`MM:1361-1453`):
  per-process cache (`MM:1370-1380`), owner claim (a7), shards = `pow2(SM count) x 32` from
  `CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT` (`MM:1400-1415`; 256 on the Orin), `cuMemAlloc` of
  `max_entries x shards x thread_count x value_size` bytes (`MM:1416`, `1424`), zeroed with
  `cuMemsetD8Async` on a private stream and synchronized before the address is published
  (`MM:1419-1437`), relaxed capture mode around it, then `register_device_array` (`MM:1450-1451`). It
  runs inside `create_map_basic_info`, i.e. inside `init_attach_ctx_from_handlers` while the
  map-binding guard is held (`bpf_attach_ctx.cpp:189-203`, `647-648`).
- [read] **1533, in a pre-pass before the guard.** `bpf_attach_ctx::prepare_device_hash_copies`
  (`bpf_attach_ctx_cuda.cpp:635-737`), called first in `init_attach_ctx_from_handlers`
  (`bpf_attach_ctx.cpp:192-196`): gated on a CUDA context, a CUDA attach implementation, not the direct
  run, and a link whose program name starts with `cuda__` (`:637-672`); pins the map (`:687-690`), then
  `gpu_model::make_device_hash_copy` (`MM:1146-1248`). Rules: "never under `map_binding_mutex` (a robust
  mutex a death breaks for good; the seal waits up to a second) and never after a CUDA link of that
  init exists (no `map_basic_info` may change then)" (`P/CLAUDE.md:2496-2501`). The accessors only read
  the cache (`MH:1925-1933`, `2005-2013`).
- [inferred] A ring needs no seal and no CPU prefill, so 1531's lazy path would do; but its allocation
  then runs under the binding guard, which the 1533 work moved away from on purpose.
- [read] Every failure fails open: no copy, base 0, an error log; nothing throws out of init
  (`MM:1438-1445`, `1171-1186`, `1232-1236`).

### c5. What goes into `map_info` in constant memory

- [read] `struct MapBasicInfo { bool enabled; int key_size; int value_size; int max_entries; int
  map_type; void *extra_buffer; uint64_t max_thread_count; }`: host definition
  `P/attach/nv_attach_impl/nv_attach_impl.hpp:48-56`, device definition `TR:97-105`,
  `__constant__ MapBasicInfo map_info[1024]` (`TR:114`), in the shipped PTX
  `.visible .const .align 8 .b8 map_info[40960];` (`P/attach/nv_attach_impl/trampoline_ptx.h:18`).
- [computed] 40 B per map: enabled at 0 (3 B of padding after it), key_size 4, value_size 8,
  max_entries 12, map_type 16, 4 B of padding at 20, extra_buffer 24, max_thread_count 32. The PTX
  agrees: `ld.const.u32 [..+16]` (type), `[+12]` (max_entries), `[+8]` (value_size), `[+24]`
  (extra_buffer), `[+32]` (max_thread_count) (`trampoline_ptx.h:180-248`). 1024 x 40 = 40,960 B, plus
  `constData` 8 B = 40,968 B.
- [measured] "map_info occupies 40,968 B of bank 3; 24,568 B are left of 64 KiB (a 24,568-B `.const`
  compiles, 24,576 B fails)" (`R/step0-checks-20261115/README.md:115`).
- [read] The array is indexed by the map's **fd** (handler index): `create_map_basic_info(1024)`
  fills entry i for handler i and refuses a larger fd ("Too large map fd", `bpf_attach_ctx_cuda.cpp:770-775`).
- [read] How the two free-form fields are used per type: `extra_buffer` = device base (1531, 1532,
  1533) or the map's offset in the thread-local area (1530, `bpf_attach_ctx_cuda.cpp:785-797`);
  `max_thread_count` = shards (1531, 1533) or thread indices per key (1532) (`MH:1918-1934`).
  [inferred] A new type has one 64-bit pointer, one 64-bit number and the three int sizes to describe
  itself to the trampoline; anything more must be derived from them or read from a header in device
  memory. 1533 derives its whole layout from `(max_entries, shards)` in one shared header,
  `gpu_devhash_layout.h` ("the only definition of the block, the staging, the states and the hash, for
  the host, the device functions and the routing pass", `P/CLAUDE.md:2480-2482`).
- [read] It is written **once per patched library**, at load: `write_trampoline_globals`
  (`nv_attach_impl.cpp:2509-2527`) with `cuLibraryGetGlobal` + `cuMemcpyHtoD`. [inferred] On this
  (load-substitution) path a device copy made later is not seen by modules already loaded. The late
  path writes `map_info` at `nv_attach_fatbin_record.cpp:312-340` and `nv_attach_impl.cpp:1478-1486`;
  when those run again was not traced.

### c6. How the routing pass recognizes a helper call on such a map, and what it emits

- [read] Where it runs: after the per-probe PTX passes and before the trampoline is prepended
  (`nv_attach_impl.cpp:1242-1246`); also on the direct run's `bpf_main` (`:1367-1370`).
- [read] **It does not run at all unless the process has a 1530, 1531, 1532 or 1533 map:**
  `if (descs.empty() && sums.empty() && hashes.empty() && !device_arrays) return ptx;`
  (`nv_attach_impl.cpp:1054-1055`). The descriptors are built from `map_basic_info` by literal type
  number (`:1018-1052`). A new type needs its own descriptor list there and a new parameter of
  `route_thread_local_maps` (`RT:1481-1487`,
  `P/attach/nv_attach_impl/nv_thread_local_routing.hpp:147-153`).
- [read] Which functions: the bodies of `__probe_func__*`, `__retprobe_func__*`, `__memcapture__*` and
  `bpf_main` (`RT:54-59`).
- [read] Recognition (`route_function_body`, `RT:1270-1479`): finds `{ // callseq ... } // callseq`
  blocks, the helper id from `_bpf_helper_ext_(\d{4})` (`RT:1288`), and **copies every block whose id
  is not 1, 2 or 3 unchanged** (`RT:1324-1328`). So a helper 25 call is not looked at today.
- [read] **The constant-fd restriction.** `constant_fd` (`RT:534-561`) reads the value stored to
  `param0` and accepts a plain decimal immediate, or a register whose **only** definition in the
  function is `mov.[ubs]64 reg, <decimal>`. Anything else is "not constant" and the call stays with the
  trampoline. For 1533 the trampoline then answers NULL / -1 / -22 with no host call (`TR:292-293`,
  `366-367`, `470-471`). BRIEF section 4 states the same: "the 1533 routed code handles constant fds
  only".
- [read] The replaced block must be plain: `plain_call_block` (`RT:745-759`) accepts only `.reg`,
  `.param`, argument stores, the call and the return load; anything else throws, and "A malformed call
  block ... leaves the whole module unprobed" (`P/runtime/src/bpf_map/gpu/README.md:133-134`).
- [read] What is emitted:
  - 1531 lookup: **inline code** only, the shard address `(key * shards + ((%smid & (S/32 - 1)) << 5 |
    %laneid)) * value_size + base` with the geometry and the device base as **immediates**, NULL for a
    key out of range (`sum_lookup`, `RT:761-804`); only "with a device copy" (`RT:1377-1380`).
  - 1533 lookup: an **inline hit path** (home slot, one `ld.relaxed.gpu.global.b64` of the header) with
    a `call` of `__bpftime_devhash_lookup` behind it for anything but a hit or an empty slot
    (`hash_lookup`, `RT:846-932`).
  - 1533 update: a **call** of `__bpftime_devhash_insert(base, key, value, flags, max_entries, shards)`
    with all geometry as immediates (`hash_update`, `RT:937-962`; `devhash_call`, `RT:822-837`, takes
    any number of 64-bit arguments). Delete: `mov -22`.
  - Key forwarding: when the program stored the key into a stack slot just before in the same block,
    the inline code takes the stored register instead of loading it back (`forwarded_key`, `RT:431`;
    `stack_slot`, `RT:379`).
  - Any other helper 1-3 call gets the thread-local area's address (or 0) as its **fifth argument**
    (`RT:1450-1468`).
- [read] Atomics through a lookup's result: `guard_generic_atomics` (`RT:568-733`, called for every
  probe function at `RT:1476`) rewrites only **generic** `atom`/`red` lines; "explicit state spaces are
  not generic" (`RT:589-594`: a `.global` or `.shared` modifier is left alone); a predicated generic
  atomic throws (`RT:595-596`). A 64-bit add whose address register only sum/hash lookups define becomes
  `cvta.to.global` + `atom/red ... .global` (`RT:656-670`). [inferred] Inline ring code that the pass
  itself emits with explicit `.global` atomics passes through this step untouched.
- [read] Routed code carries device addresses as immediates, so it depends on the copy existing at
  patch time. The two caches are per process and in memory: `patch_cache` holds the per-probe pass
  output keyed by the sha256 of the pass input, before routing (`nv_attach_impl.cpp:1136-1156`, `1231`);
  `ptx_pool` holds compiled images keyed by the sha256 of the final PTX after routing, trampoline and
  target rewrite (`P/attach/nv_attach_impl/nv_attach_fatbin_record.cpp:174-190`, `237`). [inferred] A
  different base gives different PTX and a different key, so a stale compiled image cannot be reused
  for another base.

### c7. Where device-model code text must be placed (the S7 bug)

- [read] A patched module is assembled as: trampoline PTX + the probe switch global + the routed
  module, then repeated version headers are filtered (`wrap_ptx_with_trampoline`,
  `P/attach/nv_attach_impl/nv_attach_utils.cpp:26-29`; `nv_attach_impl.cpp:1245-1246`), then the
  target is rewritten to the device's (`nv_attach_fatbin_record.cpp:174-175`) and compiled by
  nvPTXCompiler with `--gpu-name=<arch> --verbose -O3` (`:201-206`).
- [measured] The bug: "The routing pass put the devhash text after the module's `.address_size`, but
  the passes place the probe functions ahead of the module's own header; the trampoline's header leads
  the assembled module and the repeated header is filtered out, so the text came after the calls" and
  ptxas refused it: "Call to '__bpftime_devhash_lookup' requires call prototype"; the module then ran
  unprobed (`R/hash-build-20261127/s7/S7-result.md:19-27`).
- [read] The fix and the rule: the text goes **before the module's first function** (first
  `.func`/`.entry`, with optional `.visible`/`.weak`/`.extern`), only when a call was actually emitted
  (`RT:1834-1853`; comment `RT:1834-1839`). Test: "ptxas accepts the routed module as the attach
  assembles it" (`P/attach/nv_attach_impl/test/test_hash_map_routing.cpp:523`).
- [read] The device functions are built separately for **sm_70** forms and shipped as text without a
  module header and without `.visible`: `make -C attach/nv_attach_impl/devhash` ->
  `devhash_ptx.h` (`P/attach/nv_attach_impl/devhash/Makefile:15` `ARCH ?= sm_70`, `:31-38` the header
  lines deleted and `.visible .func` made `.func`). The trampoline source must stay
  **sm_61-legal**: "its 1533 branches answer NULL, -1 and -22 with nothing newer. The device functions
  need sm_70 (`.relaxed`, `.acquire`, `nanosleep`) and go only into modules compiled for the device's
  architecture" (`P/CLAUDE.md:2487-2490`; `trampoline_ptx.h:6-7`: `.version 8.1`, `.target sm_61`).
  Regenerating the trampoline: `make -C attach/nv_attach_impl/trampoline CLANG=clang++-16
  ../trampoline_ptx.h`.

### c8. Register counts and occupancy

- [measured] llama.cpp's four probed kernels, ptxas, in the order rms_norm / mul_mat_q / mul_mat_vec_q /
  RoPE-K: registers **32 / 255 / 56 / 32 with the model (`lat`), 38 / 255 / 56 / 34 with today's maps
  (`latold`), 32 / 255 / 56 / 17 unpatched**; warps per SM by registers 48 / 8 / 36 / 48, unchanged by
  patching; mul_mat_q has 60 spills patched and unpatched; local frame 640 B (mul_mat_q 704 B) against
  632 B (696 B) (`R/map-model-proto-20261116/ptx/ptxas_check-final.txt:2-9`, rows `rms`, `mmq`, `mmvq`,
  `ropek`; README:112).
- [measured] `mul_mat_vec_q` only: today's 1531 form, the routed 1533 form and the routed form with
  1531 check adds all compile to **56 registers, a 600 B frame, 0 spills, 9 blocks per SM at 128
  threads (36 warps)** (`R/hash-build-20261127/s0/S0.2-result.md:20-24`). The "56 registers" of the
  brief is this one kernel.
- [measured] rms_norm (step0b C1): adding an entry probe took it from 32 to 38 registers; blocks per
  SM at 512 threads stayed 3 "with 2 registers of headroom" (`R/step0b-checks-20261116/README.md:32`).
- Gap: the register count of a kernel carrying a helper-25 probe is not recorded
  (`W/proto/rec/dump/rec/ptxas.txt` is 0 bytes).

### c9. The test harness

- [read] GPU tests run **each configuration in a child process under a deadline**: the test binary
  re-executes itself (`execl("/proc/self/exe", "bpftime_runtime_tests", "[.devhash-gpu-child]", ...)`)
  with the configuration named in an environment variable, reads the child's exit status, and kills it
  at the deadline (`P/runtime/unit-test/cuda/test_gpu_devhash_device.cpp:2946-3024`; the hidden child
  case at `:3027`). Reason: "a hung kernel cannot be stopped from inside a process, and the CUDA state
  of one run must not reach the next" (`:7-10`).
- [read] "a child is an agent built as in production (segment created as the server would, reopened, a
  CUDA attach registered, `init_attach_ctx_from_handlers`). Waiting for a delivery: SYNCS_COVERED
  reaches the application's sync count, then one more DELIVERIES increment ... Catch test names must
  not contain commas" (`P/CLAUDE.md:2506-2512`).
- [read] Other pieces: routing unit tests on PTX text with a real ptxas (`-arch=sm_87`) where present
  (`P/attach/nv_attach_impl/test/test_hash_map_routing.cpp:338-357`, `523-544`,
  `test_sum_map_routing.cpp`); device functions tested through separate test modules with fault
  controls (`devhash_test_ptx.h`, `P/attach/nv_attach_impl/devhash/Makefile` VARIANTS); test hooks for
  failure injection (`set_devhash_delivery_failures_for_test`, `nv_gpu_model_maps.hpp:181-185`;
  `MM:548-549`).
- [read] 1531 has no GPU end-to-end case of its own in the tree (only `test_sum_map_routing.cpp`, and
  the S5 isolation child that checks "1531 delivered", `test_gpu_devhash_device.cpp:2207-2248`); its
  correctness was checked with the harness tools (`R/map-model-proto-20261116/README.md:100-114`).
- [read] **A way to try PTX without building bpftime:** with `BPFTIME_CUDA_PTX_DUMP_DIR` every patched
  PTX is written as `<sha256>.ptx`; with `BPFTIME_CUDA_PTX_OVERRIDE_DIR` a file of that name is compiled
  instead (`nv_attach_fatbin_record.cpp:110-140`, `178-181`). The 11-28 record measurement used it for
  four edits "each confined to the body of _bpf_helper_ext_0025" (`W/proto/rec/make_ovr.py:1-13`;
  outputs in `W/proto/rec/ovr/`).

---

## (d) For a record ring: what can be reused, what is missing

The "what exists" column is [read] at the cited places. The "what does not" column is [inferred] from
absence: I found no code for it in the files named in (a)-(c), unless a cell cites one.

| need of a ring | what exists | what does not |
|---|---|---|
| an in-process thread, own non-blocking stream, relaxed capture mode, never synchronizing the context | all of a2; it serves every registered map of the process | nothing; a third `registered_*` kind and a third snapshot module would follow the 1533 pattern (own module, own `broken` flag, `MM:433-437`) |
| a trigger after the application's synchronizations, and a count of them | the five hooks, `app_sync_count`, the listener, at_sync mode (a3) | a trigger from launches or graph replays (not hooked, not noted); a trigger from the consumer; a delivery inside one launch (never possible, BRIEF section 3) |
| ordering "everything the syncs waited for is in this delivery" | the read-count-before-enqueue rule and SYNCS_COVERED (a5) | for a ring the snapshot also **consumes**: no existing kernel writes device memory, so "read with relaxed loads next to atomic adds" does not carry over; the hash snapshot's acquire-load-of-a-released-word form (b2) is the nearest precedent |
| moving a **variable** number of records per shard | none | every snapshot reads the whole fixed geometry; staging and the CPU loop are sized at registration (b3, b4); there is no count returned from the kernel, no compaction, no cursor kept between deliveries |
| staging the reader's thread can read | pinned `cuMemAllocHost` buffers written by a kernel and read after a successful stream query (b3) | a size rule for a ring (it bounds records per delivery); note the whole shared segment is also registered with CUDA (reader_aad0e7: `bpftime_shm_internal.cpp:1557-1621`), so a kernel could in principle store into the segment directly [inferred, not built, not measured] |
| a **queue** in the shared segment that another process drains at its own pace | none in this machinery: the CPU copy is fixed-size state overwritten in place (b4) | head/tail, wrap, a consumer position, a wake-up. Outside it, bpftime has two multi-process queues an agent thread can already produce into: the CPU ring buffer (`bpftime_ringbuf_reserve` / `bpftime_ringbuf_submit_flags`, `P/runtime/src/bpftime_shm.cpp:408-431`, used by the CPU helper at `P/runtime/src/bpf_helper.cpp:1271-1285`; `ringbuf_map_impl::reserve/submit`, `P/runtime/src/bpf_map/userspace/ringbuf_map.hpp:184-185`) and software perf output (`bpftime_perf_event_output`, `bpftime_shm.cpp:714-744`). Both are per-record calls; a CPU program's ring buffer output cost 518 ns per call on one thread and 2,991 ns with four producer processes (`P/CLAUDE.md:669-671`), and producers of several processes sharing one ring are tested (`P/CLAUDE.md:672`); no bulk producer call was found (gap) |
| **back-pressure** or counted drops when the reader is slow | on the device: 1533's sharded loss counters (`red.relaxed.gpu.global.add`, `devhash.cu:156-160`, `224`), summed by the snapshot (`MM:314-338`) into status words 6-12 and the companion array (`nv_gpu_device_hash_map.cpp:1380-1392`, `MM:792-798`): the one existing loss channel a tool can read with `bpf()`. On the CPU side: the ring buffer's failed reserve and perf output's `-ENOSPC` with the drop count reported by a `PERF_RECORD_LOST` (`P/CLAUDE.md:398-401`) | nothing connects them: the delivery has no notion of consumer progress, the device has no view of the shared queue, and a delivery that cannot place a record has no counter. The GPU side never waits for the CPU anywhere in the model maps (1533's only waits are bounded GPU-side waits for another thread's claim, `devhash.cu:269-302`) |
| the loss channel the reader sees | status keys `max_entries + i` (1531/1532), 16 status words + companion ARRAY by name (1533) (b4) | per-reason drop words for a ring; a rule for which map key or companion carries them |
| **several application processes** writing one map | per-process copy cache (`MM:1370-1380`), per-process delivery state, fork-child guards | the opposite policy: one owner per map, a second live process gets no copy and its operations do nothing, uncounted (a7); the status words are single-valued (one OWNER_PID, one SYNCS_COVERED); no CUDA IPC on the Orin, so two processes cannot share one device ring: each needs its own, and the shared-segment queue is the only place they meet [inferred] |
| a process that exits or is killed | atexit delivery (best effort), SYNCS_AT_EXIT / SYNCS_COVERED / EXIT_DELIVERY to tell whether the last sync was covered, in-call delivery as the documented route (a6); 1533's OFD-lock claim that the kernel releases at exit, kill and exec | an account of records still in device memory when the process dies: they are neither delivered nor counted; a reader can learn that the owner died (pid check `MM:1388`, or the 1533 lock) but not how many records went with it |
| routing a helper call to device code | constant-fd recognition, plain-block check, immediates for base and geometry, `devhash_call`, text insertion before the first function, global-form atomics (c6, c7) | all of it is keyed to helpers 1-3 and `param0` (e3) |
| the device allocation | `cuMemAlloc` + zero on a private stream before publishing the base; shards = pow2(SMs) x 32 (c4) | a ring's own geometry rule |
| tests | child-process harness, PTX dump/override, ptxas-on-assembled-module test (c9) | a consumer process in the harness: today's children are single agents plus, for takeover cases, a second agent; none drains a queue while the GPU writes |

Costs the designer inherits by reusing the thread as it is:
- [measured] a delivery cannot cost less than about 0.14-0.15 ms on average in-call on tg128, and it
  cost `lat` +4.6-4.7 points there at 9,749 syncs per item (b5);
- [measured] bytes moved per delivery matter on the CPU side: 32 MiB took 5.7-6.4 ms of CPU loop (b5);
- [read] all maps of a process share one stream, one mutex and one thread, so a long ring delivery
  delays the sum and hash deliveries of the same process, and in at_sync mode it runs on the
  application's thread (a3, a4).

---

## (e) Helper 25 in the trampoline

### e1. How a branch for a new type would be reached

- [read] `_bpf_helper_ext_0025(ctx, map, flags, data, data_size)` (`TR:529-585`) starts with
  `const auto &map_info = ::map_info[map]; if (map_info.map_type != BPF_MAP_TYPE_GPU_RINGBUF_MAP) {
  printf("Calling bpf_perf_event_output on unsupported map!"); return 1; }` (`TR:533-537`). A new type
  is one more `if (map_info.map_type == ...)` before that line, as helpers 1-3 do for 1530-1533
  (`TR:292-311`, `366-383`, `470-475`).
- [read] The call reaches it without any pass involvement: the JIT emits a `call.uni` of
  `_bpf_helper_ext_0025`, the routing pass leaves ids outside 1-3 alone (`RT:1324-1328`), and the
  trampoline is prepended to the same module (c7).
- [read] A real call site, as the pass output has it
  (`W/proto/rec/dump/rec/e91931f94f7413d4a40d55c28267721323294acbe5fb4c108868414019de596c.ptx`
  lines 2807-2823, in the probe `__retprobe_func___Z12rms_norm_f32...` that starts at line 2549):

  ```
  mov.u64 	%rd76, 4;
  mov.u64 	%rd77, 0;
  { // callseq 8, 0
  .reg .b32 temp_param_reg;
  .param .b64 param0;
  st.param.b64 	[param0+0], %rd77;
  .param .b64 param1;
  st.param.b64 	[param1+0], %rd76;
  .param .b64 param2;
  st.param.b64 	[param2+0], %rd77;
  .param .b64 param3;
  st.param.b64 	[param3+0], %rd10;
  .param .b64 param4;
  st.param.b64 	[param4+0], %rd3;
  .param .b64 retval0;
  call.uni (retval0), 
  _bpf_helper_ext_0025, 
  ```

  with, earlier in the same function, `mov.u64 %rd3, 16;` (line 2567, the size), `add.u64 %rd1, %SP, 0;`
  and `add.s64 %rd10, %rd1, 408;` (lines 2565 and 2592: the record's address on the program's stack, a `.local` depot of 592 B: `.local .align 8 .b8
  __local_depot0[592];`), and the record's words stored just before with `st.local.u64 [%rd2+408],
  %rd71;` and `st.local.u64 [%rd2+416], %rd74;`. So in this tool the **map is `param1`, a register
  with a constant `mov`; the size is `param4`, a constant `mov`; the data is a stack slot written in the
  same function; ctx and flags are 0.** One tool, one clang: other programs may differ (gap).
- [measured] The call itself is cheap: "the call alone (returns 0 at entry)" cost 0.87 / 0.23 ns per
  record, within resolution (`R/rec-current-20261128/README.md:117`). [inferred] The helper is probably not inlined by ptxas:
  the probed kernel's SASS keeps `CALL.REL.NOINC` instructions (`W/proto/rec/dump/rec/probed.sass:350,
  504-600`), but the probe also calls helpers 502 and others, and no call target was matched to helper
  25 (gap, as in reader_aad0e7).

### e2. What a trampoline branch knows at run time

- [read] The `map_info` entry of the map argument, read from constant memory: `enabled`, `key_size`,
  `value_size`, `max_entries`, `map_type`, `extra_buffer` (the device base the agent wrote when the
  module was loaded), `max_thread_count` (whatever `get_gpu_map_max_thread_count` returns for the type,
  e.g. the shard count) (c5). The index is not bounds-checked (reader_aad0e7).
- [read] The special registers the trampoline already reads: `%smid` (`TR:244-249`), `%laneid`
  (`TR:124-129`), `%globaltimer` (`TR:106-111`), and the grid-linear thread index
  (`getGlobalThreadId`, `TR:194-202`).
- [read] It does **not** get the thread-local area: the routing's extra argument is the fifth
  parameter of helpers 1-3 (`RT:1450-1468`), and helper 25 uses all five of its own (`param4` is
  `data_size`). Its `ctx` and `flags` are never read today (reader_aad0e7).
- [read] It is limited to sm_61-legal source (c7): generic `atom` (which compiled to
  `ATOM.E.ADD.64.STRONG.GPU`, `R/step0-checks-20261115/README.md:98`), `membar.gl`, `membar.sys`, plain
  and volatile loads and stores. No `.relaxed`/`.acquire`/`.release` forms, no explicit-scope atomics,
  no `nanosleep`.
- [read] A base of 0 (no device copy in this process: another owner, a failed allocation, a module
  loaded before the copy) must be answered by the branch itself, as `sum_array_offset` does with NULL
  (`TR:273-277`). [inferred] Under the brief's rule 3 that answer has to be a counted drop, and with no
  device memory there is nowhere on the device to count it.
- [read] Changing the trampoline means regenerating `trampoline_ptx.h` ("regenerated with `make -C
  attach/nv_attach_impl/trampoline CLANG=clang++-16 ../trampoline_ptx.h`") and keeping
  `gpu_helper_protocol.h` in step: "the PTX has their offsets compiled in" (`P/CLAUDE.md:2285-2291`).

### e3. Could the routing pass inline it instead

- [inferred] Yes in principle, by the same steps 1533's update uses, but none of it exists for helper
  25 today:
  1. `route_function_body` must stop skipping id 25 (`RT:1324-1328`) and `plan_by_value` likewise
     (`RT:1099`), and the pass must run when only the new type is declared (`nv_attach_impl.cpp:1054`).
  2. The constant map must be read from **`param1`**, not `param0` (`constant_fd`'s regex is fixed to
     `param0`, `RT:537-538`; a `param1` regex exists as `p1`, `RT:1278-1279`). The call site in e1 has
     the shape `constant_fd` accepts (a register with one `mov` of a decimal).
  3. The size could be taken the same way from `param4` when it is a constant; the data pointer is a
     stack slot of the kind `stack_slot`/`forwarded_key` already recognize for keys (`RT:379-510`),
     so the stored words could be forwarded instead of read back [not built; the saving of word-wise
     copying was measured at 39.4-40.1 ns per 16-B record on the trampoline path,
     `R/rec-current-20261128/README.md` section 2].
  4. Emit either inline code or a call of a device function inserted once before the module's first
     function (c7), with base and geometry as immediates (c6). That text may use sm_70 forms, which the
     trampoline may not.
  5. A non-constant fd, a block that is not plain, or no device copy at patch time falls back to the
     trampoline's branch (e1), which therefore has to exist anyway and has to count what it refuses.
- [measured] Register pressure is a real constraint for an inline path: mul_mat_q is already at 255
  registers with 60 spills, patched or not (c8). No ring form has been compiled, so whether an inlined
  record write keeps the other kernels' warps per SM is unknown (gap).

---

## Gaps (not found, not measured)

1. No results file prices a delivery that **moves records**: every measured delivery is a fixed-size
   snapshot. The per-record cost of kernel-to-staging-to-segment, and its fixed floor against a DtoH
   copy of the same bytes, are unmeasured.
2. How many records of each acceptance case fall **between two application syncs** (which sizes a ring
   that is drained only after syncs) was not derived here; only the sync counts are known (859 per pp512
   item, 9,749 per tg128 item).
3. Whether `cudaDeviceSynchronize`, `cudaStreamSynchronize` and llama.cpp's own waits all reach one of
   the five hooked driver symbols was not traced call by call; the counts above show that syncs are
   seen, not that none is missed. Implicitly synchronizing calls are documented as not counted.
4. Register count, frame size and warps per SM of a kernel with a helper-25 probe:
   `W/proto/rec/dump/rec/ptxas.txt` is empty; not read from the cubin here. Whether ptxas inlines
   helper 25 into the probe was not settled either (no SASS call target matched to it).
5. The helper-25 call shape was read from one dump (the harness's record tool on rms_norm,
   `W/proto/rec/dump/rec/`). Whether libbpf-style
   tools always give a constant map register and a constant size was not surveyed.
6. Whether an agent thread calling `bpftime_ringbuf_reserve`/`submit` or `bpftime_perf_event_output`
   from inside the application works end to end with a tool's libbpf consumer for a GPU-fed stream has
   never been run; the functions exist and CPU probes use them, nothing more is established.
7. A second owner's first 1531 delivery overwriting the first owner's totals is inferred from the code
   (`MM:691-697`, `1424-1433`); no test or run shows it.
8. The delivery thread is not placed under `ignore_probes_on_this_thread` for its lifetime (only the
   claim check is suppressed, `MM:751-755`); whether its other work can hit an application's uprobes was
   not checked.
9. The snapshot's morally-strong argument assumes one memory synchronization domain; "Not checked at
   run time" (`R/map-model-proto-20261116/README.md:129`).
10. `cudaDeviceReset` frees the device copies under the delivery; listed as not done
    (`R/map-model-proto-20261116/README.md:128`, `261`). An application that destroys its context would
    do the same [inferred].
