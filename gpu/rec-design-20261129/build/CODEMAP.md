## Code map for adding map type 1534 (GPU record stream), modelled on 1533

I only read code, nothing was built or run. Paths are relative to /home/jetson/src/bpftime-proto-70f7. Abbreviations: RT = attach/nv_attach_impl/nv_thread_local_routing.cpp, TR = attach/nv_attach_impl/trampoline/default_trampoline.cu, MM = runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp, DH = runtime/src/bpf_map/gpu/nv_gpu_device_hash_map.cpp, MH = runtime/src/handler/map_handler.cpp. "SPEC" means DESIGN-v2.md, which STAGE1.md defers to. Anything marked (guess) or (SPEC) I did not check in code.

1534 copies 1533 in some places and 1531 in others. Each item says which one applies.

### 1. Type enum and every place a type number is listed or switched on

**runtime/include/bpftime_shm.hpp**
- **69, 123-159:** the enum. 1533 is `GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 31` (155-156).
  - 1534 needs: `+ 32`, with a comment block like 139-154.
- **166-178** `gpu_map_type_without_cuda_ipc`: the default case keeps the type, so nothing to add.
- **513-518:** declaration of `bpftime_poll_gpu_ringbuf_map` (CUDA-guarded).
  - 1534 needs: the batch-poll declaration and `struct bpftime_gpu_stream_batch` here. The syscall server may not include `attach/` headers (CLAUDE.md layering rule).

**runtime/src/handler/map_handler.hpp**
- **29-30:** includes.
- **370-374:** `try_get_nv_gpu_ringbuf_map_impl`, `try_get_device_hash_map_impl`.
  - 1534 needs: a `try_get_..._impl` for itself.
- **404-405:** `get_gpu_map_extra_buffer`, `get_gpu_map_max_thread_count`.

**runtime/src/handler/map_handler.cpp** (each GPU case sits inside `#if BPFTIME_ENABLE_CUDA_ATTACH`)
- **30-31:** includes.
- **82-110** `get_userspace_value_size`: this is the size the syscall server copies on a lookup. It multiplies by thread count only for 1502/1512/1532 (100-107).
  - 1534 needs: leave it at `value_size`, so status-word lookups return S bytes.
- **126-132:** `try_get_nv_gpu_ringbuf_map_impl`, type 1527 only.
- **Lookup switch, 142-355:** the 1533 case is at 338-342 and uses `do_lookup`.
- **Update switch, 496-708:** 1533 at 684-688.
- **get_next_key switch, 709-897:** 1533 at 872-876.
- **Delete switch, 898-~1100:** 1533 at 1082-1086.
- **check_map_attr, 1125-1203:**
  - 1533 is at 1180-1186: EINVAL unless key 4 and value 8; E2BIG above `MAX_ENTRIES_LIMIT`; `key_bytes` set. It is CUDA-guarded because the S2 review found an unguarded `bpftime_devhash::` reference breaking the non-CUDA build.
  - The generic size check at 1191-1201 compares `(key + value) x max_entries` with the segment size.
  - 1534 needs: its own rules (S a multiple of 8, 8..1024; E2BIG above the byte cap; floor `E`, below 2^24) and its own byte count (`QE x SLOT + 8 KiB`). The generic tail does not fit this. Return before it, as the 1530 case does at 1168.
- **map_init, 1219-1259:** catches exceptions and maps them to ENOMEM or EINVAL. It re-enables the mock (1234-1240) because some GPU constructors turn it off.
- **map_init_checked switch, 1283-1705:** 1533 at 1661-1667 constructs `nv_gpu_device_hash_map_impl(memory, max_entries)` and calls `init_refcnt`.
  - 1534 needs: a constructor that takes the geometry and makes no CUDA call (STAGE1 §2), so no mock toggling.
- **map_free switch, 1726-1846:** 1533 at 1833-1836 calls `destroy_ptr`.
- **1865-1873:** `try_get_device_hash_map_impl`.
- **get_gpu_map_max_thread_count, 1882-1939:** 1533 at 1925-1934 returns the shard count from the cache.
  - 1534: this value or `extra_buffer` is the only channel to the routing pass. See risk 2.
- **get_gpu_map_extra_buffer, 1940-2019:** 1533 at 2005-2013 reads `find_device_hash_copy` only, never creates.
  - 1531 at 1983-2004 creates its copy lazily under a static mutex and pins a refcount.
  - 1534 needs: the 1533 form (block made in the pre-pass; this function only reads the cache).

**runtime/syscall-server/syscall_context.cpp**
- **942-974** `BPF_MAP_LOOKUP_ELEM`:
  - `bpftime_map_lookup_elem` returns a pointer.
  - `memcpy(value, ptr, bpftime_map_value_size_from_syscall(fd))` copies S bytes. That size comes from `bpf_map_value_size` (`runtime/src/bpftime_shm_internal.cpp:295-299`), which calls `get_userspace_value_size`.
  - So 1534's `elem_lookup` for key `0x40000000+w` must return a pointer to at least S bytes: the word, then zeros. This is 1531's model, MM:101-116 with `status_buffer` slots of `status_slot_bytes()` (nv_gpu_model_maps.hpp:126-134).
  - 1533 has no status keys: DH:899-909 reads only the mirror or CPU table. Its status goes through the companion array, which STAGE1 §9 cuts.
- **1189-1223** `BPF_OBJ_GET_INFO_BY_FD`: `ptr->type = (int)map_type` (1212). The type and `max_entries` are reported as stored, so nothing to add.
- **866-917:** map creation, with the integrated-GPU type rewrite at 871-881.
- **833-865** and `bpftime_shm_internal.cpp:1348-1356`: kernel-map translation passes the type through.
- **566-597** `handle_close`: deferred closes (573-583) and inherited fds (584-588) never reach `bpftime_close`.
  - 1534 needs: a consumer-claim release on close (STAGE1 §7) hooked here or in `map_free`. Those two paths skip it.

**attach/nv_attach_impl/trampoline/default_trampoline.cu**
- **71-95:** type constants (1533 at 89-95).
  - 1534 needs: `const int BPF_MAP_TYPE_GPU_REC_STREAM = 1534` or similar.
- **97-105:** `MapBasicInfo`, mirrored on the host at nv_attach_impl.hpp:48-56. Device copy: `__constant__ MapBasicInfo map_info[1024]` (about line 114).

**attach/nv_attach_impl/nv_attach_impl.cpp**
- **1004-1085** `route_thread_local_maps_of_module`. Types are tested by literal number:
  - 1532 at 1021, 1531 at 1023, 1533 at 1033-1043 (builds a `hash_map_desc` from `extra_buffer`, `max_entries`, `max_thread_count`), 1530 at 1044.
  - Early return at 1054-1055 when there are no descs, sums or hashes and no device arrays.
  - The call at 1061-1062 passes descriptor vectors with default arguments.
  - Logs at 1063-1083 (the 1533 line is 1078-1083).
  - 1534 needs: a desc vector, a term in the 1054 early-return test, an argument at 1061, and a log line.

**Other number lists**
- `tools/bpftimetool/main.cpp:225-228`: `set_direct_run(true)`, so no 1533 copies in the direct run.
- `runtime/src/attach/bpf_attach_ctx_cuda.cpp:598-601, 679-682`: type tests in the pre-pass.

### 2. The 1533 device functions

**attach/nv_attach_impl/devhash/Makefile (53 lines)**
- `CLANG ?= clang++-16`, `ARCH ?= sm_70`, `-x cuda --cuda-device-only -nocudainc -nocudalib -O2 -S`.
- `../devhash_ptx.h`: devhash.cu is compiled to devhash.ptx. sed deletes `.version`, `.target` and `.address_size` and turns `.visible .func` into `.func`. The result is wrapped as `static const char DEVHASH_PTX[] = R"PTX(...)PTX";`.
- `../devhash_test_ptx.h`: one whole module per variant of devhash_harness.cu (TEST, FAULT1/2/5/6, WAIT0, SHIPPED, SHIPPEDFAULT6), named `DEVHASH_TEST_PTX_<name>`.
- Both headers are checked in; `.gitignore` drops `*.ptx`. Regenerate with `make -C attach/nv_attach_impl/devhash` (CLAUDE.md:2483, README:178).
- 1534 needs: a recstream/ directory with the same Makefile shape, shipping `RECSTREAM_PTX` (emit, count, layout_fp) plus a test-PTX header.

**devhash.cu (540 lines)**
- Hand-written inline-asm forms at 104-199: `ld.relaxed.gpu.global`, `ld.acquire`, `atom.acq_rel.gpu.global.add.u64`, `atom.relaxed...cas.b64`, `red.relaxed`, `st.release`, `nanosleep`, `%smid`, `%laneid`, `%globaltimer`.
- Test and fault variants are selected with `#if BPFTIME_DEVHASH_FAULT`.
- Three exported functions, `extern "C" __device__ __noinline__`, u64 arguments and results:
  - `__bpftime_devhash_lookup`, 494-519
  - `__bpftime_devhash_insert`, 521-535
  - `__bpftime_devhash_layout_fp`, 537-540
- The header comment (1-42) documents them.

**devhash_harness.cu**
- Stress kernels: `devhash_k_ops` (line 77), `devhash_k_reader` (134), ported from round two.

**trampoline/gpu_devhash_layout.h (328 lines)**: the only definition of the layout.
- TYPE_ID 43, states 45-55, limits 60-64, control words 67-82, counters 85-94.
- `layout_for` 183-198, `geometry_valid` 201-208, staging 234-258.
- `layout_fingerprint()` 270-311, an FNV-1a hash over constants and sample geometries.
- `DEVHASH_LAYOUT_FP` 313, static_asserts 315-326.
- Uses `DEVHASH_HD` host/device markers (35-39).
- 1534 needs: `gpu_recstream_layout.h` in the same pattern (STAGE1 §11 step 1).

**Insertion into a patched module** (RT:1834-1851)
- Only when `st.hash_lookups + st.hash_inserts > 0`.
- A regex finds the first `.func` or `.entry`. `"// bpftime device hash map functions\n" + DEVHASH_PTX` is inserted before it, not after `.address_size` (S7 fix, CLAUDE.md:2491-2495).
- `st.devhash_text_inserted = 1`.
- 1534 needs: its own insertion under its own counter, and both texts if both maps are used.

**test_devhash_layout.cpp (`[devhash-layout]`, in bpftime_nv_attach_tests)**
- 46-195: region and order checks, home slot against round two's formula, header round-trip, and the fingerprint recomputed independently (`fnv` 34-43) compared with `DEVHASH_LAYOUT_FP`.
- 220-258: reads DEVHASH_PTX as text.
  - Minimum counts of each strong form.
  - A regex bans weak or global atomics, loads and stores.
  - Exactly one generic `ld.u64` (the caller's value).
  - Three `.func`, no `.visible`, `.version` or `.target`.
  - The fingerprint is extracted by regex from the `mov.u64` in `__bpftime_devhash_layout_fp` and compared.
- 260-283: TRAMPOLINE_PTX must have `.target sm_61` and none of `.relaxed`, `.acquire`, `.release`, `.acq_rel`, `nanosleep`. If `/usr/local/cuda/bin/ptxas` exists it is run with `-arch=sm_75`.
- 1534 needs: the same three kinds of test for RECSTREAM_PTX. For W3 the record is read with 8-byte generic loads, so the "one generic load" count changes (SPEC W3).

### 3. The routing pass for 1533 calls

**nv_thread_local_routing.hpp**
- `hash_map_desc` 98-115 (fd, base, max_entries, shards).
- Stats 117-141 (1533 fields 135-138).
- `route_thread_local_maps(...)` 147-153, with default arguments for sums and hashes.
- 1534 needs: a rec desc (fd, base 0/!0, a counters-only flag, the geometry immediates S and E), stats fields, and a new parameter.

**Helper-id filters**
- RT:1098-1100 in `plan_by_value`: `if (id < 1 || id > 3) continue;`. Helper 25 is ignored there, and by-value functions pass helper-25 blocks through `route_function_body` untouched.
- RT:1324-1328 in `route_function_body`: the same filter. Any block with id outside 1..3 is copied verbatim.

**constant_fd, RT:533-560**
- The regex is hardcoded to `[param0+0]` (537-538). It accepts a plain decimal immediate, or a register with exactly one definition that is `mov.[ubs]64 reg, decimal` (`count_defs` through the body index).
- 1534 needs: a parameter-index variant for param1 (map) and param4 (size).

**plain_call_block, RT:741-756**
- Allows only `.reg`, `.param`, `st.param.b64 [paramN+0], x`, `call.uni`, and `ld.param.b64 %r, [retval0+0]`, none of them guarded or labelled.
- 1533 throws if a matched block is not plain (1338-1340). STAGE1 §3 / SPEC 3.1 say 1534 must not throw there: a non-plain block goes to the trampoline.

**devhash_call, RT:821-837**
- Builds `{ .param .b64 tag_aN; st.param.b64 [tag_aN], argN; ... .param .b64 tag_r; call (tag_r), fn, (tag_a0, ...); ld.param.b64 ret, [tag_r]; }`.
- `imm64` (816-819) prints the value as signed decimal.
- 1534 reuses this for `__bpftime_recstream_emit(base, geom, ptr)` and `__bpftime_recstream_count(base, row)`.

**stack_slot / has_frame, RT:375-417**
- `stack_slot` follows a register back through single-definition `add.[us]64` or `mov.[ub]64` chains (depth up to 8) to `%SP` or `%SPL` plus a constant, checking for overflow.
- `has_frame` checks `%SPL = mov __local_depotN` and `%SP = cvta.local %SPL`.
- `forwarded_key` (431-509) uses both and requires base `%SP` (444-446).
- 1534 needs: param3 resolved with `has_frame() && stack_slot() && base == "%SP" && off % 8 == 0`, otherwise row ALIGN (SPEC 3.1). The depot's `.align` is not checked by either function. The test FRAME declares `.align 8` (test_hash_map_routing.cpp:93); SPEC says real dumps were not opened.

**How a call block is replaced** (RT:1297-1467)
- Scan for `"{ // callseq "` at the start of a line (1298-1310) through `"} // callseq "` (1311-1315).
- Emit the text before it. Either append the block unchanged, or append replacement text and `continue`.
- The 1533 branch is at 1334-1376:
  - delete becomes `mov ret, -22`
  - lookup becomes `hash_lookup` (846-932)
  - update becomes `hash_update` (937-961)
- The return register comes from `retval0` (1342).
- **Fall-through at 1450-1466:** any id that passed the filter and matched no branch has its param4 rewritten to `AREA_IN` or `"0"`. It throws if there is no param4 (1451-1453) or two of them (1460-1461).
- After the loop, `guard_generic_atomics` (568-733) rewrites generic `atom`/`red` lines in the routed body. It fails on predicated generic atomics (594-595) but leaves `.global` and `.shared` forms alone (588-592).
- `by_value_rewrite` (1238-1268) is line-based on the same body (RT:1759-1762).

**Fail-closed throw paths**
- `fail()` (25-28) throws `std::runtime_error`.
- In nv_attach_impl.cpp the throw is caught per file (1250-1258) into `first_error`. After `pool.join()`, a non-empty `first_error` makes `hack_fatbin` return `std::nullopt` (1261-1264). So one throwing module leaves the whole fatbin unpatched: the original image is loaded and only an error is logged. The direct run returns -1 (1366-1375).

**What must change for helper 25 with map in param1, size in param4, data in param3**
- Accept id 25 in the 1324 filter, but only for a 1534 constant map. A non-constant map, or a 1527 map, must leave the block verbatim. In particular the 1450-1466 fall-through must never see helper 25, because its param4 is the size.
- `constant_fd` on param1 and on param4 (the size).
- Patch-time order (STAGE1 §3): size invalid → `count(base, 2)`, -E2BIG; param3 not `%SP` + 8k → `count(base, 5)`, -EFAULT; counters-only → `count(base, 4)`, -ENOBUFS; otherwise `emit(base, geom, param3 reg)`.
- Throw for every module with helper 25 on a refused map, or with a helper-25 call whose map is not constant, when this process has a refused 1534 map.
- Insert the RECSTREAM text when any emit or count call was emitted.

### 4. The trampoline's helper 25

- **TR:524-585** `_bpf_helper_ext_0025(ctx, map, flags, data, data_size)`. The non-1527 branch is 534-537:

  ```c
  if (map_info.map_type != BPF_MAP_TYPE_GPU_RINGBUF_MAP) {
      printf("Calling bpf_perf_event_output on unsupported map!");
      return 1;
  }
  ```

  It writes to the host's stdout through device printf/vprintf, which breaks CLAUDE.md invariant 3.
  - 1534 needs (SPEC 3.4), inside that branch: if type 1534 and `extra_buffer != 0`, one generic 64-bit `atom.add` on `ctr[UNROUTED=3][(%smid&7)<<5 | %laneid]`, then return -95. If `extra_buffer == 0`, return -95 with no print and no count.
  - The 1527 path stays unchanged.
- **TR:25-29:** the device-only build has only a 32-bit shim, `atomicAdd(unsigned int*, unsigned int)`, via `__nvvm_atom_add_gen_i`. There are also `atomicCAS` (17-20) and `atomicExch` (21-24).
  - 1534 needs: a 64-bit shim. (guess) `__nvvm_atom_add_gen_ll`, which should emit a plain `atom.add.u64` that is legal on sm_61. The sm_61 test (test_devhash_layout.cpp:260-283) forbids `.relaxed` and similar qualifiers, so no inline asm with them.
  - Helpers that exist: `current_smid` (244-249), `current_lane` (~124), `getGlobalThreadId` (~194).
  - The counters' offset must come from the new layout header, included into the trampoline (guess), or be hardcoded.
- **Regeneration:** `make -C attach/nv_attach_impl/trampoline CLANG=clang++-16 ../trampoline_ptx.h` (CLAUDE.md:2485, README:179).
  - The Makefile default is clang++-17. It uses `-DBPFTIME_TRAMPOLINE_DEVICE_ONLY --cuda-gpu-arch=sm_61 -O2 -S` and seds `.version` to 8.1.
  - SPEC 3.4: any trampoline change changes the sha256 of every patched module, so earlier rounds' PTX override files must be made again.

### 5. The agent side for 1533

**Pre-pass, bpf_attach_ctx_cuda.cpp:635-737**
- Called from `bpf_attach_ctx.cpp:193-196` at the top of `init_attach_ctx_from_handlers`, under `ctx_mutex` but before the `map_binding_guard`. Declared in bpf_attach_ctx.hpp:218-222.
- Gates (637-675): `cuda_ctx`, `!direct_run`, the global manager, the CUDA attach types registered, and a link whose program name starts with `cuda__`. The scan is done briefly under `map_binding_guard`.
- Under `devhash_pins_mutex` (676-695), each 1533 map without a cached copy gets `inc_map_refcount` once per process (516-522, never returned) and `choose_companion` (563-632).
- Outside the guard: make the primary context current if none is (703-717), then `gpu_model::make_device_hash_copy` per map (718-732), with all exceptions caught.
- `create_map_basic_info` (739-806) fills `MapBasicInfo` from `get_gpu_map_extra_buffer()` and `get_gpu_map_max_thread_count()` (761, 777-784).
- 1534 needs: a block made here (STAGE1 §7: claim, then the full block or a counters-only block, then staging) for the same reason (CLAUDE.md:2496-2501: `map_basic_info` must not change after a link exists).

**nv_gpu_model_maps.hpp**
- 1531/1532 status words 46-70.
- `nv_gpu_device_array_map_impl` 72-139: `status_buffer` holds `GPU_MODEL_STATUS_WORDS` slots of `thread_count*value_size` bytes; `status_word(i)`.
- `gpu_model` API 143-193.

**MM, the delivery machinery**
- **Kernels as PTX text:**
  - `snapshot_ptx` 148-201 (`.target sm_70`, `bpftime_model_snapshot`).
  - `hash_snapshot_ptx` 231-350 (`bpftime_model_hash_snapshot`), with static_asserts tying constants to the layout (217-229).
  - Loaded lazily with `cuModuleLoadData` and `cuModuleGetFunction` on the delivery thread: `prepare_locked` 510-541, `prepare_hash_locked` 560-608, each with a warm-up launch and its own broken flag.
  - `launch_hash_snapshot` 354-371: grid of `min((items+255)/256, 1024)` blocks x 256 threads.
- **Cadence:** `now_ns`/`env_ms` 373-386. Per-map `busy_ns` / `idle_ns` / `sync_gap_ns` from `BPFTIME_GPU_DELIVERY_BUSY_MS` (20), `IDLE_MS` (200), `SYNC_GAP_MS` (2), set at 1014-1019 for 1533 and 1282-1293 for 1531/1532.
- **registered_map / registered_hash** (388-420): pinned staging pointers, `dropped`, schedule fields, statistics.
- **delivery_state** (422-449, a leaked singleton, 451-457):
  - `reg_mutex` guards the lists; `run_mutex` (a timed_mutex) allows one delivery at a time.
  - One `stream` shared by every kind.
  - `owner` pid, `ctx`, `thread`, `wake_mutex`/`wake`, `stop`, `sync_pending`, `drain_running`, `final_done`.
- **owned_here()** (459-463): `s.owner == getpid()`.
- **Sync listener:**
  - `on_app_sync` (477-488) sets `sync_pending` and notifies, or with `BPFTIME_GPU_DELIVERY_AT_SYNC=1` calls `deliver_in_sync_call` (967-980).
  - `attach::launch_activity().set_sync_listener(on_app_sync)` in `start_delivery` (986-996, together with `atexit(final_delivery_at_exit)` and `std::thread(drain_loop)`).
  - probed_launch_activity.hpp:46-92: one listener pointer (89-92); `note_app_sync` 66-76; `app_sync_count` 77-80; `agent_sync_scope` 55-65.
- **wait_stream** (493-507): `cuStreamQuery` loop with a 50 µs nanosleep. Returns NOT_READY on deadline or stop, leaving the work queued.
- **deliver_locked** (620-826):
  - Copies the lists under `reg_mutex` and reads `app_sync_count()` before enqueuing (646).
  - Arrays loop 649-725. On NOT_READY it returns UINT64_MAX (679-682). On error it sets `broken`.
  - Hashes loop 733-816: `still_holds_claim()` under `attach_callback_suppression_scope` (749-762), launch then `wait_stream`, `apply_delivery`, status words, `finish_delivery`, companion copy (792-798). Schedule writeback under `reg_mutex` (802-815).
- **context_scope** (828-845): `cuCtxSetCurrent` plus `cuThreadExchangeStreamCaptureMode(RELAXED)`.
- **drain_loop** (847-887): condvar `wait_for(min(due-now, 1 s))` or `sync_pending`, then `run_mutex`, then `deliver_locked`.
- **final_delivery_at_exit** (895-963):
  - `owned_here` guard.
  - Writes SYNCS_AT_EXIT and LAUNCHES_AFTER_LAST_SYNC for each kind (903-921).
  - `stop`, waits up to 500 ms for the drain thread, then `run_mutex.try_lock_for(200 ms)` and one `deliver_locked(exit, now+1 s)`.
  - Per-map summary logs (951-962; the 1533 line was added in a3db63689).
- **register_device_hash** (1001-1063):
  - Staging: `cuMemAllocHost` plus `cuMemHostGetDevicePointer` into a separate `staging_device` (1021-1032). The host pointer is not checked against the device pointer.
  - The first registrant sets `owner = getpid()` and `ctx = cuCtxGetCurrent` and calls `start_delivery` (1033-1046), with rollback on throw (1047-1061).
- **register_device_array** (1273-1318): the same `first` logic (1308-1317).
- **make_device_hash_copy** (1146-1248): claim and image (1159), `device_shards` (1084-1097), `geometry_valid`, `cuMemAlloc` plus HtoD on its own stream under `agent_sync_scope` and relaxed capture (1202-1218), `seed_mirror`, `register_device_hash`, `publish_device_phase` (PHASE 2), cache push (1239). `roll_back` lambda at 1171-1186.
- **Cache** `devhash_copies` (1070-1081) keyed by (object, generation). `find_device_hash_copy` 1133-1144.
- **1531 owner claim** (1383-1399): CAS on `status_word(OWNER_PID)`. It takes over when `kill(cur,0) != 0`, i.e. a dead owner.
- **1531 zeroing** (1416-1445): `cuMemAlloc` plus `cuMemsetD8Async` on its own stream, `cuStreamSynchronize` under `agent_sync_scope`, relaxed capture.

**nv_gpu_device_hash_map.hpp / .cpp (the shm object)**
- In shm (hpp:155-176): `fix_size_hash_map_impl table`, `mirror_headers`, `mirror_values`, `status_buffer` (16 u64; status enum 56-70), `phase`, `seal_dead`, `owner_pid`, `owner_hint`, `generation`, `companion` index, `writers[257]` (64 B each).
- The constructor (DH:660-683) resizes and zeroes them.
- CPU lookups (DH:899-909) read the table before phase 2 and the mirror via `mirror_find` (712-726) after. `get_next_key` 948-973.
- Updates and deletes go through `bpftime_devhash_writer_enter`; EPERM after the seal (911-946).
- `holder_alive` (278-332) uses pid namespace + kill + /proc maps.
- `apply_delivery` 1302-1394, `finish_delivery` 1396.
- The status-word approach is 1531's (MM:101-116); the ownership model is spec-specific and simpler than 1533's OFD locks.
- 1534 needs (STAGE1 §7, §8):
  - `OWNER_PID` CAS 0→pid, released only by the owner's own CAS pid→0. This is unlike MM:1383-1399, which takes over a dead pid; §7 forbids that.
  - The STATE probe with `kill(pid,0)`, then a reload, before reporting DIED.
  - A consumer-claim CAS with the same dead-holder takeover.

### 6. The CPU-side consumer path today

- **runtime/syscall-server/syscall_server_main.cpp:744-758:** `extern "C" bpftime_syscall_server__poll_gpu_ringbuf_map(mapfd, ctx, fn)` calls `initialize_ctx()` (ENOSYS), then `handle_exceptions(context->poll_gpu_ringbuf_map)`, with EIO on exception.
  - `syscall_context::poll_gpu_ringbuf_map`: syscall_context.cpp:1751-1759, declared at syscall_context.hpp:205-207.
- **runtime/src/bpftime_shm.cpp:841-850:** `bpftime_poll_gpu_ringbuf_map` calls `shm.poll_gpu_ringbuf_map` with a lambda.
- **bpftime_shm_internal.cpp:1774-1794:**
  - `is_map_fd`, then `try_get_nv_gpu_ringbuf_map_impl()`, which is 1527-only and returns -1 otherwise, then `impl->drain_data(fn)`.
  - 1534 needs (STAGE1 §8): this function dispatches on 1534 to a per-record shim, plus the new batch poll.
- **runtime/syscall-server/syscall-server.version** (one line): `global: ... bpftime_syscall_server__poll_gpu_ringbuf_map; bpftime_syscall_server__dispatch_raw_syscall; local: *;`.
  - 1534 needs: `bpftime_syscall_server__poll_gpu_stream` added, or it is hidden.
- **Futex wake** (bpftime_shm_internal.cpp):
  - `notify_ringbuf_consumers` 1289-1311: seq_cst fence, acquire loads of `waiters` and `nappers`, wake only if a consumer is registered and `force || consumer_at(sample)`.
  - `wake_consumers` 1313-1321: release increment of `sequence`, then a shared `FUTEX_WAKE INT_MAX`.
  - State `bpftime_perf_wakeup_state {sequence, waiters, nappers}` at bpftime_shm_internal.hpp:61-74. Pointer at hpp:143. `wake_consumers` declared hpp:145, `notify_*` at 246-249.
  - The object is found or constructed at bpftime_shm_internal.cpp:1057-1059, 1120-1122, 1181-1182.
- **Consumer side:** `bpftime_epoll_wait` (bpftime_shm.cpp:452ff). `registered_wait` (545-559) loads `sequence` (acquire), increments the counter (seq_cst), fences, re-checks, then `FUTEX_WAIT` with a timeout.
  - 1534's batch poll needs this register/fence/re-check pattern. The agent's consume step needs the producer-side fence plus `waiters` load before waking.
  - (unverified) whether MM can call `wake_consumers()`. It is a public const member, and MM already includes bpftime_shm_internal.hpp, so it is probably callable.

### 7. Tests

**CPU side: runtime/unit-test/maps/test_gpu_device_hash.cpp** (2435 lines, 25 TEST_CASEs, tag `[gpu-devhash-cpu]`)
- `#if defined(BPFTIME_ENABLE_CUDA_ATTACH)` covers only lines 8-1787, includes included.
- Lines 1788-2435 (TEST_CASEs from 1805) are outside the guard. The file is in the unconditional source list (runtime/unit-test/CMakeLists.txt:36). (guess) A non-CUDA build of the tests breaks here.
- "The map handler dispatches 1533" (1733-1786) builds a `handler_manager` in a private segment and drives `bpf_map_handler` calls with `from_syscall=true`. This is the template for 1534's dispatch test.

**GPU side: runtime/unit-test/cuda/test_gpu_devhash_device.cpp** (3643 lines)
- Tags: `[gpu-devhash-device]` (29), `[gpu-devhash-s5]` (18), hidden `[.devhash-gpu-child]`.
- Child mechanism (2946-3092):
  - `CHILD_ENV = "BPFTIME_DEVHASH_GPU_CHILD"`.
  - `run_child` forks and execs `/proc/self/exe "[.devhash-gpu-child]" -o /dev/null`, with `SPDLOG_LEVEL=off` and stdout piped. It polls to a deadline, then SIGKILL; a status of -1 means killed, -2 a signal.
  - The child TEST_CASE (3027-3092) dispatches on the env string and `_exit(rc)`.
  - `check_child` (3017-3023) expects 0.
- Production-like agent in a child (1301-1432):
  - `s5_create_segment`: SHM_REMOVE_AND_CREATE, the llvm VM, a program named `cuda__probe`, a kprobe perf event, a link.
  - `s5_stub_attach`: a `base_attach_impl` that records `map_basic_info[fd]`.
  - `s5_agent`: SHM_OPEN_ONLY, `register_attach_impl` for CUDA probe/retprobe with `nv_attach_private_data`, `init_attach_ctx_from_handlers`, `create_map_basic_info` under `map_binding_guard`.
  - `run_routed` (1007) runs the routing pass's output on the GPU; `run_abi` (1233).
- How to wait for a delivery (CLAUDE.md:2506-2512): SYNCS_COVERED reaches the sync count, then one more DELIVERIES. Test names must contain no commas.

**runtime/unit-test/cuda/cuda_test_support.hpp** (242 lines)
- `use_primary_context` 32, `device_sm_arch` 47.
- `test_module` 63-119: `wrap_ptx_with_trampoline_for_sm` or raw; `set_map_info`, `set_comm`, `launch` with `cuCtxSynchronize`.
- `device_buffer` 121, `scratch_segment` 141, `counting_host` 161, `agent_segment` 208-240.

**attach/nv_attach_impl/test/test_hash_map_routing.cpp** (`[hash-map-routing]`)
- `call()` builder 51-91 has the map in param0. A helper-25 builder needs ctx in param0, map in param1, flags in param2, data in param3, size in param4.
- `FRAME` 93-102, `route()` 123-128.
- The ptxas run at `-arch=sm_87` (338-372, 523-...) skips without ptxas.
- Throw test 484-491; header-order test 507.

**Registration**
- runtime/unit-test/CMakeLists.txt:
  - CPU list at 16-40 (36: test_gpu_device_hash.cpp)
  - CUDA list at 108-110 (test_gpu_devhash_device.cpp)
  - `add_executable(bpftime_runtime_tests)` at 112; CUDA include and link at 248-261; `add_test` at 264
- attach/nv_attach_impl/test/CMakeLists.txt:1-13 (sources include test_devhash_layout.cpp and test_hash_map_routing.cpp), executable at 15, `add_test` at 55.
- runtime/unit-test/maps/check_devhash_orders.sh is a manual script, not registered in CMake.
- How they are run (results scripts): `cmake --build build-cuda --target bpftime_runtime_tests bpftime_nv_attach_tests -j4`, then `timeout -s KILL 600 flock -o <scratchpad>/gpu.lock ./build-cuda/runtime/unit-test/bpftime_runtime_tests "[gpu-devhash-device]"` (hash-build-20261127/s46/mutate_s4_s6.py:33, 81).

### 8. Build

**build-cuda/CMakeCache.txt** (Unix Makefiles)
- `BPFTIME_ENABLE_CUDA_ATTACH=ON`, `BPFTIME_CUDA_ROOT=/usr/local/cuda-13.2`, `CMAKE_BUILD_TYPE=RelWithDebInfo` (-O2 -g), g++-13/gcc-13.
- `BPFTIME_LLVM_JIT=ON`, `BPFTIME_ENABLE_UNIT_TESTING=ON`, `ENABLE_PROBE_READ_CHECK=OFF`.
- The root Makefile's `build-gpu` (129-133) uses `build/` and cuda-12.9, not this directory.

**Source lists**
- runtime/CMakeLists.txt:110-111 adds nv_gpu_model_maps.cpp and nv_gpu_device_hash_map.cpp under CUDA. 1534 needs its .cpp added here.
- The attach library sources are at attach/nv_attach_impl/CMakeLists.txt:23-33.
- PTX headers are checked in, not generated by CMake.

**Rebuild time:** not recorded in CLAUDE.md or the READMEs.
- hash-build-20261127/s46/mutations.txt shows 88-128 s per mutation. That figure is `t0` before an incremental build of both test targets at -j4 plus the test run (mutate_s4_s6.py:32-33).
- s3/mutations.txt shows 93-465 s, including GPU runs.
- S2-result.md:58: a full `make -k` of build-cuda builds everything except two per-CPU hash benchmark diagnostics and bpftime_daemon (-lcudart).

---

### Riskiest integration points for 1534

1. **The routing fall-through rewrites param4** (RT:1450-1466). If helper 25 gets past the 1324 filter and matches no 1534 branch (a 1527 map, a non-constant map, a non-plain block), its size argument is silently replaced by the thread-local area or 0. `constant_fd` is also hardcoded to param0 (RT:537). Both must be generalised without disturbing 1530/1531/1533.
2. **Three states through two fields.** The pass must distinguish full block / counters-only / no block (refused) and know S and E (E can differ from the declared `max_entries`: floor, cap). `MapBasicInfo` has only `extra_buffer`, `max_thread_count`, `value_size`, `max_entries`, and is mirrored byte-for-byte in TR:97-105 as `__constant__ map_info[1024]`. Adding a field changes both layouts and the trampoline PTX. Overloading `max_thread_count` (as 1533 does for shards) is the low-risk option. (guess)
3. **The delivery thread is one shared, sequential loop on one stream** (MM:620-887):
   - `wait_stream` returning NOT_READY leaves the snapshot queued (679, 769), which conflicts with "one pass in flight / nothing behind an unfinished pass".
   - A hash delivery can take 7.8 ms (README:86), against the 5 ms record period.
   - The 1534 pass would need its own stream and probably its own scheduling. Every "list of kinds" site must learn the third kind or it fails silently or double-starts: `first` at 1037 and 1308 (a second `start_delivery` means a second thread and a second `atexit`), `nothing_to_deliver` 552-557, the exit loops 903-921, the logs 951-962, `deliver_in_sync_call` 967 (must skip 1534, STAGE1 §6), and `deliver_now` 1320.
4. **One sync listener** (probed_launch_activity.hpp:89-97). A second `set_sync_listener` overwrites `on_app_sync`, so 1534 must hang off the existing `on_app_sync`.
5. **The exit budget.** `final_delivery_at_exit` (895-963) gives one `deliver_locked` with a deadline about 1 s away, after up to 500 ms + 200 ms of waiting. STAGE1 §6 wants row X, then rescans until quiet or the deadline minus 0.2 s, then a counting-only pass. That needs a new loop inside the same `run_mutex` and deadline. CUDA calls after main are undefined (MM:889-894).
6. **Ownership.** The `owned_here()` guard and the claim semantics differ: 1531 takes over a dead pid (MM:1383-1399), which §7 forbids; 1533 uses OFD locks. The pinned-staging check (host pointer == device pointer) is new; existing registrations keep a separate `staging_device` (1022-1025).
7. **Status words through `bpf()`.** SC:969-970 copies `get_userspace_value_size()` = S bytes from the returned pointer. Status slots must be S bytes each, as in 1531 (MM:92-94, 107-110). 1533's 8-byte words or companion approach does not carry over.
8. **The trampoline.**
   - The sm_61 rule (test_devhash_layout.cpp:260-283) and the 32-bit-only shim (TR:25-29) mean a new 64-bit generic `atom.add` shim.
   - Any edit regenerates `trampoline_ptx.h` with clang++-16, which changes every patched module's sha (override files of earlier rounds become stale).
   - The current non-1527 branch prints to the host's stdout (TR:535).
9. **A throw leaves the whole fatbin unpatched.** nv_attach_impl.cpp:1250-1264 turns any routing throw into `hack_fatbin` → nullopt with one log line. The refused-map throw rule (STAGE1 §3) makes this reachable deliberately; any accidental throw (non-plain block, new regex) unprobes everything.
10. **Text insertion.** RECSTREAM text must go before the first function, as for 1533 (RT:1840-1851), and coexist with DEVHASH text and with `guard_generic_atomics` / `by_value_rewrite` (line-based rewrites over the same body: RT:568-733, 1238-1268). The emitted call text must contain no generic `atom`/`red` and no statement split across lines.
11. **Alignment proof.** `stack_slot`/`has_frame` prove only `%SP`+8k. The depot's `.align` is never checked (the SPEC says real dumps were not opened), and W3's 8-byte loads rely on it.
12. **CUDA guards.** 1533's unguarded layout use once broke the non-CUDA build of map_handler.cpp (S2 review). test_gpu_device_hash.cpp already has TEST_CASEs outside its guard (1788-2435) in an unconditional list. New 1534 cases in map_handler.cpp, check_map_attr and the CPU tests must be guarded consistently.
13. **The consumer claim on close.** SC:573-588 defers or passes through closes without `bpftime_close` (deferred maps, inherited fds), so a release placed in `map_free` may never run for those.
14. **The segment budget.** The queue (QE x SLOT, about 1.5 MiB at default) plus the 8 KiB headers live in the syscall server's shm (128 MB default). `check_map_attr`'s generic `bytes > memory.get_size()` tail does not compute this. The byte-cap check (`BPFTIME_GPU_REC_MAX_MB`) is separate.
15. **Layering.** The batch struct and poll must go through runtime (`bpftime_shm.hpp` / `.cpp`) like the existing poll. syscall-server may not include `attach/` headers, and the new symbol must be added to `syscall-server.version` or the `local: *` rule hides it.
