# The CPU side and the call form (reader report for the bounded-record-ring design, 2026-11-29)

Scope: (a) how the prototype serves standard libbpf consumers across processes, (b) today's bespoke
poll, (c) helper 25's call form in tools and in patched PTX, (d) loss channels, (e) requirement 5 and
the consumer-API options. Read only: nothing was built or run on the GPU, no git ref was touched.

Paths: `P` = `/home/jetson/src/bpftime-proto-70f7` (branch proto/map-model-70f7bc1f, HEAD 004216068,
checked with `git log -1`); `W` = `/home/jetson/src/bpftime-gpu-work`; `R` = `/home/jetson/src/results/gpu`;
`U` = `/home/jetson/src/results/uprobe`; `G` = `/home/jetson/src/refs-untrusted/gpu_ext` (HEAD 50a51ad4,
working-tree files read as data only); libbpf = `P/third_party/libbpf` (f5dcbae, 2026-03-12).
Tags: [read] = seen in the cited file; [computed] = arithmetic on cited figures; [inferred] = my
reasoning from cited code, not seen run; [measured-before] = an earlier round's result.

Procedure note: I wrote two temporary excerpt files into the session scratchpad (a PTX excerpt and a
copy of RESEARCH_DIRECTIONS.md) and deleted them; every line number below is from the original files.
The directory `W/proto/recdesign/facts/` did not exist and was created for this report.

Builds on `R/rec-current-20261128/survey/reader_aad0e7.md` (1527 path), `reader_a190ad.md` (tools),
`reader_af6844.md` (earlier measurements). Two of their statements are superseded, see section 7.

---

## 1. (a) Standard consumers across processes

### 1.1 The process model

- [read] The tool process is the syscall server: it loads `libbpftime-syscall-server.so`, whose version
  script exports the libc names it interposes: `epoll_wait; epoll_ctl; epoll_create1; ioctl; mmap64; mmap;
  close; syscall; munmap; open; openat; read; ...` plus the two bpftime-only symbols
  `bpftime_syscall_server__poll_gpu_ringbuf_map; bpftime_syscall_server__dispatch_raw_syscall`
  (`P/runtime/syscall-server/syscall-server.version:2`).
- [read] libbpf's `syscall(__NR_bpf ...)` and `syscall(__NR_perf_event_open ...)` are routed inside the
  interposed `syscall` (`P/runtime/syscall-server/syscall_server_main.cpp:568, 577-581, 698`); `epoll_wait`
  goes to `syscall_context::handle_epoll_wait` (`syscall_server_main.cpp:362-374`).
- [read] Maps, perf events and epoll objects are handlers in one Boost shared segment; a map's fd is a
  real reserved fd number ("The map keeps the reserved real fd, so the program sees a kernel fd number",
  `P/runtime/syscall-server/syscall_context.cpp:918-922`).
- [read] `BPF_OBJ_GET_INFO_BY_FD` on a map returns the stored type unchanged: `ptr->type = (int)map_type;`
  (`syscall_context.cpp:1212`), with key/value size and `max_entries` (`:1213-1222`).

### 1.2 BPF_MAP_TYPE_RINGBUF (libbpf `ring_buffer__poll`)

What libbpf does (unmodified):
- [read] `ring_buffer__add` gets the map info and refuses any other type:
  `if (info.type != BPF_MAP_TYPE_RINGBUF) { pr_warn("ringbuf: map fd=%d is not BPF_MAP_TYPE_RINGBUF\n", ...`
  (`P/third_party/libbpf/src/ringbuf.c:88-100`). Mask = `info.max_entries - 1` (`:120`).
- [read] It maps the consumer page read-write at offset 0 (`ringbuf.c:123`), then
  `page_size + 2 * max_entries` bytes read-only at offset `page_size` (`:136-142`), takes
  `r->data = tmp + rb->page_size` (`:149-150`), and adds the map fd to its epoll set (`:155-157`).
- [read] `ring_buffer__poll` calls `epoll_wait(rb->epoll_fd, ...)` (`ringbuf.c:341`) and then, per ring,
  `ringbuf_process_ring`: acquire-load `consumer_pos` and `producer_pos`, read the 4-byte length at
  `data + (cons_pos & mask)`, **stop at the first record whose BUSY bit is set** ("sample not committed
  yet, bail out for now", `ringbuf.c:251-253`), step by `roundup_len(len)`, call
  `sample_cb(ctx, sample, len)` unless the DISCARD bit is set, and release-store `consumer_pos` after
  every record (`ringbuf.c:234-278`).
- [read] The callback type has no loss argument: `typedef int (*ring_buffer_sample_fn)(void *ctx, void
  *data, size_t size);` (`P/third_party/libbpf/src/libbpf.h:1417`). `ring_buffer__consume` reads without
  epoll (`libbpf.h:1432`).

How the prototype serves it:
- [read] Creation: `max_entries` must be a power of two, else EINVAL
  (`P/runtime/src/handler/map_handler.cpp:1299-1318`).
- [read] Layout in the segment: one byte vector of `getpagesize() * 2 + max_ent * 2` bytes; consumer
  position at byte 0, producer position at `page_size`, data at `2 * page_size`
  (`P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:185-209`). Beside it, in the `ringbuf` object: a
  reserve spin lock with cached positions on its own cache line and 256 `reservation_owner` slots
  (`P/runtime/src/bpf_map/userspace/ringbuf_map.hpp:76-118`).
- [read] The data area is mapped ONCE, not twice as bpf does: "The data area is mapped once (bpf maps it
  twice), so a record that would cross the end went to offset 0 behind a padding record (a discard)
  filling the end (reserve)" (`ringbuf_map.cpp:483-486`). `reserve` writes that padding record:
  `pad->len = pad_len | BPF_RINGBUF_DISCARD_BIT;` (`ringbuf_map.cpp:352-373`). A record therefore never
  wraps; any other producer of this layout must keep that rule, because libbpf reads
  `data + (cons_pos & mask)` for `len` bytes with no wrap handling (`ringbuf.c:248-260`).
- [read] Record header: `struct ringbuf_hdr { uint32_t len; int32_t tag; }`, 8 bytes; the tag holds the
  map fd and the reservation's owner slot (`ringbuf_map.cpp:271-276`, `ringbuf_map.hpp:30-54`). libbpf
  does not read the second word (`ringbuf_map.hpp:30-31`).
- [read] mmap: the interposed `mmap64` returns pointers into the tool's own mapping of the segment; no
  kernel mapping is made. `prot == (PROT_WRITE | PROT_READ)` gets the consumer page, `prot == PROT_READ`
  the producer page; length and offset are not looked at (`syscall_context.cpp:1417-1438`). libbpf's
  `data = producer page + page_size` lands on the data area because the three parts are contiguous
  (`ringbuf_map.cpp:201-204`).
- [read] epoll: `epoll_ctl(ADD)` on a ring buffer map stores a weak pointer to the ring in the epoll
  handler (`syscall_context.cpp:1572-1578`; `P/runtime/src/bpftime_shm_internal.cpp:618-650`). Only type
  `BPF_MAP_TYPE_RINGBUF` passes: `is_ringbuf_map_fd` (`bpftime_shm_internal.cpp:721-727`) and
  `try_get_ringbuf_map_impl` (`map_handler.cpp:112-117`).
- [read] `epoll_wait`: `bpftime_epoll_wait` scans every registered file; for a ring it first calls
  `recover_dead_reservation()` and then `has_data()` (`P/runtime/src/bpftime_shm.cpp:495-535`). If nothing
  is ready it sleeps on a futex word in the segment (`registered_wait`, `bpftime_shm.cpp:545-558`).
- [read] Wakeup: one shared `bpftime_perf_wakeup_state { sequence; waiters; nappers }` in the segment
  (`P/runtime/src/bpftime_shm_internal.hpp:61-73`). After a submit the producer calls
  `notify_ringbuf_consumers`, which wakes only if a consumer waits and (`force` or the consumer has caught
  up with this record) (`bpftime_shm_internal.cpp:1289-1313`), with `FUTEX_WAKE` on a shared futex
  ("consumers are other processes", `:1315-1321`). Flags of submit: `BPF_RB_NO_WAKEUP` (1) and
  `BPF_RB_FORCE_WAKEUP` (2) are honoured (`bpftime_shm.cpp:431-445`).
- [read] Producer side, callable from any process that has the segment: `bpftime_ringbuf_reserve(fd, size)`
  (`bpftime_shm.cpp:408-419`), `bpftime_ringbuf_submit_flags(fd, data, discard, flags)` (`:431-445`). They
  are what the CPU helpers call in the traced process (`P/runtime/src/bpf_helper.cpp:1277-1283, 1295,
  1307, 1321`). `reserve` takes the one spin lock, checks space against the consumer position, may write
  the padding record, sets `len | BUSY`, claims an owner slot and release-stores `producer_pos`
  (`ringbuf_map.cpp:324-395`); a full ring returns NULL with `errno = ENOSPC` (`:358-364`), an oversize
  record `E2BIG` (`:342-345`). `submit` clears BUSY with an atomic exchange (`:500-529`).
- [read] A consumer skips the record of a producer thread that died before submitting: the reservation
  names (pid, tid, pid namespace); `recover_dead_reservation` turns BUSY into DISCARD
  (`ringbuf_map.cpp:432-462`). This runs only inside `bpftime_epoll_wait` (`bpftime_shm.cpp:520-522`), so
  a tool that calls only `ring_buffer__consume` never runs it [inferred from the single call site].

### 1.3 BPF_MAP_TYPE_PERF_EVENT_ARRAY (libbpf `perf_buffer__poll`)

What libbpf does (unmodified):
- [read] `perf_buffer__new(map_fd, page_cnt, sample_cb, lost_cb, ctx, opts)` (`libbpf.h:1659-1662`) sets
  `attr.config = PERF_COUNT_SW_BPF_OUTPUT; attr.sample_type = PERF_SAMPLE_RAW; attr.wakeup_events =
  sample_period` (default 1) (`P/third_party/libbpf/src/libbpf.c:13781-13790`).
- [read] When map info is available it refuses another type: `if (map.type !=
  BPF_MAP_TYPE_PERF_EVENT_ARRAY) { pr_warn("map '%s' should be BPF_MAP_TYPE_PERF_EVENT_ARRAY\n", ...
  return ERR_PTR(-EINVAL);` (`libbpf.c:13840-13860`; only an EINVAL from the info call itself is ignored).
- [read] Per online CPU: `perf_event_open(attr, -1, cpu, -1, PERF_FLAG_FD_CLOEXEC)`, `mmap(NULL,
  mmap_size + page_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)`, `ioctl(PERF_EVENT_IOC_ENABLE)`
  (`libbpf.c:13730-13753`), then `bpf_map_update_elem(pb->map_fd, &map_key, &cpu_buf->fd, 0)` and
  `epoll_ctl(ADD, cpu_buf->fd)` (`libbpf.c:13936-13954`).
- [read] `perf_buffer__poll` calls `epoll_wait` (`libbpf.c:14039`) and reads each ready buffer with
  `perf_event_read_simple` (head/tail of `perf_event_mmap_page`, a copy only when a record wraps,
  `libbpf.c:13589-13626`). `PERF_RECORD_SAMPLE` goes to `sample_cb(ctx, cpu, s->data, s->size)`,
  `PERF_RECORD_LOST` to `lost_cb(ctx, cpu, s->lost)` (`libbpf.c:13994-14008`).
- [read] For a map of exactly this type with `max_entries` 0, libbpf sets `max_entries` to the number of
  possible CPUs (`libbpf.c:5530-5539`). This board: `/sys/devices/system/cpu/possible` = `0-5`, 6 CPUs.

How the prototype serves it:
- [read] The map is an int32 vector, default -1, key and value size must be 4
  (`P/runtime/src/bpf_map/userspace/perf_event_array_map.cpp:14-26`); update stores the perf fd (`:38-49`).
- [read] `perf_event_open` with `type == PERF_TYPE_SOFTWARE` reserves a real fd (an eventfd) and creates a
  software perf event handler carrying `cpu`, `sample_type`, `config` and the wakeup settings
  (`syscall_context.cpp:1350-1369`).
- [read] mmap on that fd calls `ensure_mmap_buffer(length)` and returns a pointer into the segment: a
  `perf_event_mmap_page` header page (`data_offset = pagesize`) followed by the data, whose size must be
  a power of two (`syscall_context.cpp:1452-1465`; `P/runtime/src/handler/perf_event_handler.cpp:325-383`).
- [read] Two levels of rings per event. Each producer thread gets its own shard (a ring of the consumer
  buffer's size) keyed by (pid, tid, pid namespace) (`perf_event_handler.cpp:640-738`); threads that get
  no shard share one overflow shard under a lock (`:812-829`). The consumer buffer that libbpf mapped is
  filled only by the consumer: `has_data()` calls `drain_producer_shards()`, which copies whole records
  from every shard into the consumer buffer, round-robin, under `shard_lock`
  (`perf_event_handler.cpp:740-766, 800-804`). `has_data()` is called from `bpftime_epoll_wait` only
  (`bpftime_shm.cpp:504`), so the copy runs in the tool's process inside its `epoll_wait`.
- [read] A record in a shard is `perf_sample_raw { perf_event_header header; uint32_t size; char
  data[]; }` padded to 8 bytes (`P/runtime/src/handler/perf_event_handler.hpp:38-42`;
  `perf_event_handler.cpp:466-473`). [computed] A 16-byte payload takes (12 + 16 + 7) & ~7 = 32 bytes;
  in the ring buffer layout it takes 8 + 16 = 24 bytes (`ringbuf_map.cpp:341`).
- [read] When the consumer buffer is full a record stays in its shard (`copy_next_record_to` returns
  false without moving the shard's tail, `perf_event_handler.cpp:597-602`); loss happens only when a
  producer finds its shard full (`:421-426, 523-527`).
- [read] Producer entry point, callable from any process with the segment:
  `bpftime_perf_event_output(perf_fd, buf, sz)` (`bpftime_shm.cpp:714-743`); the CPU helper finds the perf
  fd by looking up the current CPU in the map (`bpf_helper.cpp:1343-1371`).
- [read] Wakeup rule follows the consumer's attr (libbpf asks for every sample). For 2 ms after it last
  found records the consumer naps 100 us at a time, and DURING that window a perf producer wakes it only
  past the watermark or on a drop, to spare the producer a futex call per sample; idle longer than the
  window, it sleeps until woken by the event's own rule, "so the first record of a burst wakes it"
  (`bpftime_shm.cpp:586-611`, `perf_event_handler.cpp:502-522`, `bpftime_shm_internal.cpp:1272-1287`).

### 1.4 What an idle standard consumer costs

- [read] The interposed `epoll_wait` loops: a zero-timeout kernel `epoll_wait`, then
  `bpftime_epoll_wait(epfd, evt, maxevents, userspace_timeout)` with `userspace_timeout = 1` (ms), until
  the caller's timeout is used up (`syscall_context.cpp:1603-1633`, `int userspace_timeout = 1;` at
  `:1619`, `std::min(remaining, 1)` at `:1626`).
- [read] Each scan touches one object per registered fd: a ring (two position loads, twice) or a perf
  event (its shard list under a lock) (`bpftime_shm.cpp:495-535`). The work follows the number of
  registered rings, perf events and producer shards. Nothing in it depends on a GPU grid.
- [inferred] An idle libbpf consumer therefore scans its registered objects about once per millisecond
  slice, although `bpftime_epoll_wait`'s own comment aims at 100 ms sleeps ("the caller's, at most 100
  ms ... It was 1 ms: an idle tool scanned every ring and shard a thousand times a second (2-7 ms of CPU
  a second; with 493 shards and their sweeps 36% of a core", `bpftime_shm.cpp:612-624`). The idle CPU of
  this exact loop in this tree was not measured in what I read (gap).
- [measured-before] On the old dev base, after the change "idle consumer sleeps to the caller's timeout"
  (3260b94c, `U/improve-20261106/README.md:19`): "idle tool CPU over 10 s 20-90 ms -> 0-10 ms"
  (`U/improve-20261106/README.md:242-244`). 3260b94c is not an ancestor of this tree's HEAD
  (`git merge-base --is-ancestor`), and the 1 ms slice above is in the wrapper that `git log -L` attributes
  to upstream 82e7dc605 (#728), so that figure does not carry over as it stands.

### 1.5 Helpers: CPU side and GPU side

| helper | CPU side (`P/runtime/src/bpf_helper.cpp`) | GPU compile (`P/attach/nv_attach_impl/pass/ptxpass_core/src/core.cpp:235-253`) |
|---|---|---|
| 25 `bpf_perf_event_output` | defined `:1326-1385`, registered `:2343-2346`; never reads `ctx` or `flags`, picks the map slot with `my_sched_getcpu()`; returns `-errno` (for example `-ENOSPC`) on a drop (`:1367-1371`) | registered `:240-241` as "perf_event_output"; trampoline `_bpf_helper_ext_0025` returns 0/1/2/3 (`P/attach/nv_attach_impl/trampoline/default_trampoline.cu:524-531`) |
| 130 `bpf_ringbuf_output` | defined `:1271-1285`, registered `:2347-2350`; rejects flags other than the two wakeup flags with `-EINVAL`; returns `(uint64_t)-1` when reserve fails | not registered |
| 131 `bpf_ringbuf_reserve` | defined `:1287-1296`, registered `:2325-2330` | not registered |
| 132 `bpf_ringbuf_submit` | defined `:1298-1310`, registered `:2331-2336` | not registered |
| 133 `bpf_ringbuf_discard` | defined `:1312-1324`, registered `:2337-2342` | not registered |
| 134 `bpf_ringbuf_query` | enum value only (`:2004`); no definition, no registration (grep) | not registered |

- [read] The GPU compile registers exactly 1, 2, 3, 6, 14, 25, 501-505, 507-511 (`core.cpp:235-253`).
- [read] The uapi contract of helper 25: "The *flags* are used to indicate the index in *map* for which
  the value must be put, masked with **BPF_F_INDEX_MASK**. Alternatively, *flags* can be set to
  **BPF_F_CURRENT_CPU** to indicate that the index of the current CPU core should be used." and "Return
  0 on success, or a negative error in case of failure." (`P/third_party/libbpf/include/uapi/linux/bpf.h:2467-2471,
  2501-2502`); `BPF_F_INDEX_MASK = 0xffffffffULL, BPF_F_CURRENT_CPU = BPF_F_INDEX_MASK` (`bpf.h:6192-6193`).
- [read] The GPU helper's positive codes differ from that contract; "Of the GPU maps, only 1533 gives GPU
  programs errno values" (`P/runtime/src/bpf_map/gpu/README.md:51-52`).

### 1.6 What a GPU-origin stream could present to an unmodified libbpf consumer

Fixed points from the code:
- [read] Both standard consumers read only memory in the shared segment that a CPU producer wrote with
  the layouts above, and both check the map type they are given (`ringbuf.c:96`, `libbpf.c:13856`).
- [read] On the GPU, helper 25 on a map that is not 1527 prints "Calling bpf_perf_event_output on
  unsupported map!" and returns 1 (`default_trampoline.cu:533-537`). The module's `map_info` is filled for
  every map handler of any type with type, key size, value size and `max_entries`
  (`P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:755-784`), so a standard-typed map is visible to the
  trampoline and, for a constant fd, to the routing pass.
- [read] A CPU thread already exists in the application process for device-memory maps: the agent's
  delivery thread `drain_loop` (`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp:847`, started at
  `:986-995`), which today writes the mirrors and the 1533 companion array (`:780-799`).
- [inferred] That thread can call the producer entry points of 1.2 and 1.3
  (`bpftime_ringbuf_reserve` / `bpftime_ringbuf_submit_flags`, `bpftime_perf_event_output`): they take an
  fd and use the process's `shm_holder`, as the CPU helpers in traced processes do. Producers in other
  processes than the tool are an exercised case ("with 64 producer processes on 6 CPUs",
  `ringbuf_map.cpp:288-290`; the "4 processes" rows of `U/improve-20261106/README.md:214-224`). A GPU
  delivery thread doing so has not been built.

| presentation | what an unmodified consumer gets | what would have to be added |
|---|---|---|
| **Ring buffer** (`ring_buffer__new` + `ring_buffer__poll`) | `sample_cb(ctx, data, size)`; one stream, order = the order the feeder reserved; no loss callback | (1) a feeder on the CPU, in the application process, that re-emits each delivered GPU record with reserve + copy + submit (new code; the entry points exist). (2) The map the tool polls must report type 27: either the tool declares a real `BPF_MAP_TYPE_RINGBUF` as the output and the GPU side attaches its device ring to that fd, or a new declared type is reported as 27 at `syscall_context.cpp:1212` and accepted at `map_handler.cpp:112-117`, `bpftime_shm_internal.cpp:721-727` and the mmap/epoll branches (`syscall_context.cpp:1417, 1573`). (3) A loss channel beside it (section 4). (4) If tools should call `bpf_ringbuf_output` (130) on the GPU: one registration at `core.cpp:240` and a trampoline function; 131-133 would need a pointer into ring memory handed to the GPU program [inferred: nothing of that kind was found in the trampoline]. |
| **Perf buffer** (`perf_buffer__new` + `perf_buffer__poll`) | `sample_cb(ctx, cpu, data, size)` and `lost_cb(ctx, cpu, cnt)`; one stream per map key ("cpu"); the tool's source is the standard libbpf-tools form | (1) the same feeder, calling `bpftime_perf_event_output(perf_fd, rec, size)` per record, the perf fd read from the map by key. (2) The map must report type 4 (same two routes; with a new declared type libbpf does not fill `max_entries` and the map's key/value sizes must be 4/4, `perf_event_array_map.cpp:20-25`). (3) A way to add the GPU's drop count to a shard's `lost_samples` so that `lost_cb` reports GPU-side drops (today only the producer's own failed outputs increment it, `perf_event_handler.cpp:523-527`), and a flush for a trailing count (section 4). (4) A rule for which key a GPU record goes to: libbpf opens buffers for online CPUs only (keys 0-5 here), the Orin has 8 SMs. |
| **GPU writes the libbpf ring layout itself** in registered memory the tool maps | zero CPU copies | Not a code question: the tool process would read GPU-written memory through its own mapping while kernels run (BRIEF section 3: undocumented alias assumption), the layout has one shared producer position (BRIEF section 4: atomics in registered memory serialize at 82-106 ns), and libbpf stops at the first BUSY record (`ringbuf.c:251-253`), so one reserved, uncommitted GPU slot holds back everything behind it. |

What a standard declaration does NOT tell the GPU side [inferred from the cited code]:
- A `BPF_MAP_TYPE_RINGBUF` map's `max_entries` is the ring's size in bytes, a power of two
  (`map_handler.cpp:1299-1318`); its key and value sizes say nothing about a record.
- A `BPF_MAP_TYPE_PERF_EVENT_ARRAY` map has key and value of 4 bytes (`perf_event_array_map.cpp:20-25`)
  and `max_entries` = the CPU count (`libbpf.c:5530-5539`); the buffer size is the loader's `page_cnt`,
  known only when the tool calls `perf_buffer__new`.
- So with the tool's source unchanged in the standard form, neither declaration carries a record size or
  a per-shard capacity for a device ring. The slot size can only come from the call's constant size
  (section 3.2), and the ring capacity from an explicit budget (an environment setting or a default).
  Today's 1527 declaration carries both (`value_size` = slot, `max_entries` = records per ring).

### 1.7 Measured cost of the standard producer paths (CPU, earlier rounds)

- [measured-before] Output cost per call through a uprobe program, 8-byte records, one producer thread,
  bpftime, "out" = minus the probe alone: perf 396 ns, ring buffer output 173 ns, reserve + submit 164 ns;
  at 4 threads the ring buffer's is 2,917-2,967 ns (one reserve lock)
  (`U/remeasure-20261108/README.md:18-38`).
- [computed] One feeder thread at those costs moves at most 1e9/173 = 5.8M records/s into a ring buffer
  or 1e9/396 = 2.5M/s into a perf buffer. Acceptance case A2 needs 52M/s on average (BRIEF section 5):
  9 and 21 times more. [inferred] The figures include the eBPF helper dispatch, so a native loop is
  cheaper by an unknown amount; a batch insert (many records under one lock hold and one `producer_pos`
  store) does not exist in the code.
- [measured-before] For comparison, today's bespoke callback drained 43.6M 16-byte records/s idle and
  about 19M/s under tg (`R/rec-current-20261128/README.md:210, 250-251`).

---

## 2. (b) Today's bespoke path

- [read] Signature and definition:
  `extern "C" int bpftime_syscall_server__poll_gpu_ringbuf_map(int mapfd, void *ctx, void (*fn)(const void *,
  uint64_t, void *))` (`P/runtime/syscall-server/syscall_server_main.cpp:744-758`), built only with
  `BPFTIME_ENABLE_CUDA_ATTACH`, exported by the version script (`syscall-server.version:2`). It returns -1
  with `errno = ENOSYS` if the server context cannot be initialized and -1 with `EIO` on an exception.
- [read] Chain: `syscall_context::poll_gpu_ringbuf_map` (`syscall_context.cpp:1751-1758`) ->
  `bpftime_poll_gpu_ringbuf_map` (`P/runtime/src/bpftime_shm.cpp:842-850`, declared
  `P/runtime/include/bpftime_shm.hpp:513-516`: "Passes every record the GPU published in the GPU ringbuf
  map to the callback; returns the number of records, or -1 if mapfd is not one.") ->
  `bpftime_shm::poll_gpu_ringbuf_map` (`bpftime_shm_internal.cpp:1775-1794`) ->
  `nv_gpu_ringbuf_map_impl::drain_data` (`P/runtime/src/bpf_map/gpu/nv_gpu_ringbuf_map.cpp:56-104`).
- [read] What it walks: `for (uint64_t i = 0; i < thread_count; i++)` over every thread's header
  (`nv_gpu_ringbuf_map.cpp:62-64`); per header an acquire load of `tail`, a relaxed load of `head`
  (`:67-69`); per record `fn(record + sizeof(uint64_t), size)` then a release store of `head + 1`
  (`:88-93`); then the header's `dropped` is added up (`:95`) and, if the sum grew, one `SPDLOG_WARN`
  (`:97-102`). It returns the number of records (`:103`).
- [read] The callback receives a pointer into the ring slot and a size. It gets no thread index, no ring
  index and no drop count (`nv_gpu_ringbuf_map.cpp:88`; callback type above).
- [read] `bpf()` lookup, update, delete and next-key on 1527 fail with ENOTSUP
  (`nv_gpu_ringbuf_map.cpp:110-137`); mmap and epoll on it fall through to the kernel because
  `bpftime_is_ringbuf_map` is false for type 1527 (`bpftime_shm_internal.cpp:721-727`).

Callers:

| loader | how it calls | loop | final drain |
|---|---|---|---|
| `P/example/gpu/kernelretsnoop/kernelretsnoop.c:89-111` | `dlsym(RTLD_DEFAULT, "bpftime_syscall_server__poll_gpu_ringbuf_map")`, `bpf_map__fd(skel->maps.rb)` | `usleep(10 * 1000); poll_fn(mapfd, &state, poll_callback)`; callback prints and `fflush`es per record (`:42-57`) | none |
| `P/example/gpu/kernel_trace/kernel_trace.c:89-117` | same dlsym | poll, then `usleep(10 * 1000)` | none |
| `W/proto/rec/pt_loader_rec.c:271-276, 306-316` | same dlsym, typedef `poll_fn_t` (`:62`); takes the first map whose `bpf_map__type` is 1527 (`:265-270`) | `usleep(PT_DRAIN_US)` then one poll; `PT_DRAIN_US=0` polls only at exit | polls until a poll returns 0, at most 1,000 polls (`:319-330`) |
| `G/workloads/llama.cpp/observability_overhead/revision-rq4/results-table1-warp-plt-575-03/gpubpf_tool_build/kernelretsnoop/kernelretsnoop.c:471-526` | the same poll symbol plus a second one, `bpftime_syscall_server__get_gpu_ringbuf_stats` | poll, `usleep(10000)` | polls and reads the stats until `dirty_slots == 0 && pending_records == 0`, at most 100 times |
| `G/workloads/cross-layer-raw-map/raw_map_probe.c:158-165, 196-216` | both symbols | poll + stats until committed + drops equals the expected count | same loop |

- [read] The stats symbol does not exist in the prototype (grep over `P` for `gpu_ringbuf_stats`: no
  match). gpu_ext's loaders use these fields of `struct bpftime_gpu_ringbuf_stats`: `oob_drops`,
  `full_drops`, `bad_size_drops`, `other_drops`, `committed_records`, `collected_records`,
  `pending_records`, `dirty_slots` (`raw_map_probe.c:213-216, 257-264`; `kernelretsnoop.c:516, 561-566`).

What a tool author writes today [read, from the three prototype callers]: declare
`__uint(type, 1527)` with `max_entries` = records per thread and a value type that fixes the slot size;
call `bpf_perf_event_output(NULL, &map, 0, &rec, sizeof(rec))` in the probe; in the loader, `dlsym` the
poll symbol, loop `sleep; poll(fd, ctx, cb)`, and size the run by hand with
`BPFTIME_MAP_GPU_THREAD_COUNT` and `BPFTIME_SHM_MEMORY_MB` in the server's environment (for example
`W/runs/rec-pre1-20261128-220111-p1-rec/meta.txt:2`). Nothing from libbpf's consumer API is used.

---

## 3. (c) Helper 25's call form

### 3.1 In tool sources

| tool | probe | rate | record | map value, entries | call (verbatim) | result |
|---|---|---|---|---|---|---|
| `P/example/gpu/kernelretsnoop/kernelretsnoop.bpf.c:9-18, 26-42` | kretprobe (exit) | every thread | `struct data`, 7 x u64 = 56 B: block x/y/z, thread x/y/z, globaltimer | `char s[1024]`, 16 | `bpf_perf_event_output(NULL, &rb, 0, &data, sizeof(struct data));` (`:40`) | ignored |
| `P/example/gpu/kernel_trace/kernel_trace.bpf.c:8-20, 26-40` | kprobe (entry) | block (0,0,0) thread (0,0,0) only: one per launch (`:34-36`) | `struct kernel_trace_event`, 56 B | the same struct, 16 | `bpf_perf_event_output(NULL, &events, 0, &ev, sizeof(ev));` (`:38`) | ignored |
| `W/proto/rec/pt_rec.bpf.c:59-67, 93-137` | exit by default, entry with `-DREC_ENTRY` (`:139-145`) | `REC_THREAD` every thread, `REC_WARP` lane 0 by helper 511 (`:99-103`), `REC_LEADER` global thread 0 (`:104-106`) | `u64 rec[REC_SZ / 8]`, 16..128 B in steps of 8 (`:49-51`): ids word, globaltimer, optional sequence and check | `char b[REC_VS]`, `REC_MAX` | `ret = bpf_perf_event_output(NULL, &rb, 0, rec, sizeof(rec));` (`:131`) | returned; counted per code under `REC_CHK` (`:133`) |
| `G/.../results-table1-warp-plt-575-03/gpubpf_tool_build/kernelretsnoop/kernelretsnoop.bpf.c:9-19, 27-51` | kretprobe on `rope_norm` | lane 0: `if ((linear_thread & 31) != 0) return 0;` (`:42-43`) | 4 x u64 = 32 B: coordinate x/y/z, timestamp | the same struct, 256 in this file | `return bpf_perf_event_output(NULL, &rb, 0, &data, sizeof(struct data));` (`:49-50`) | returned as the program's result |
| `G/.../device-verifier-s0/raw/s0-575-02/gpubpf_tool_build/kernelretsnoop/kernelretsnoop.bpf.c:27-44` | kretprobe | every thread (no guard) | the same 32-B struct | 256 | same form (`:42-43`) | returned |
| `G/.../raw/preflight-575-06/gpubpf_tool_build/kernelretsnoop/kernelretsnoop.bpf.c:9-18, 29-41` | kretprobe | every thread | 10 x u64 = 80 B: block, thread, block dim, timestamp | the same struct, 256 | same form (`:39-40`) | returned |
| `G/workloads/cross-layer-raw-map/raw_map.bpf.c:9-17, 26-31, 43-62` | kretprobe | every thread | `struct raw_record`, 56 B: a sequence from a 1502 counter, block, thread | the same struct, 4 | `bpf_perf_event_output(NULL, &raw_records, 0, &record, sizeof(record));` (`:60`) | ignored |

Common to all seven [read]: `ctx` is `NULL`; `flags` is the literal 0; the size is `sizeof` of a struct
or array, a compile-time constant; the record is a local variable on the program's stack; the record
size is a multiple of 8 (16, 32, 56, 80, up to 128); the map is named directly (`&map`). That the fd then
reaches the PTX as an immediate is shown by the four dumps of 3.2 (all built from `pt_rec.bpf.c`); for
the two examples and gpu_ext's tools it is [inferred] from the same source form.

- [read] In `P/example/gpu`, only those two examples call helper 25 (reader_a190ad, first fact). gpu_ext's
  other emitters among the local files are host-kernel programs on a standard `BPF_MAP_TYPE_RINGBUF`, with
  the drop counted from the return value in the program:
  `if (bpf_ringbuf_output(&events, &event, sizeof(event), 0)) count(3);`
  (`G/extension/gpreempt_context_smoke_rpc.bpf.c:35`; also `G/extension/revision_init_trace.bpf.c:47, 75`).
- [read] CPU tools' standard form passes `BPF_F_CURRENT_CPU` as flags (uapi text in 1.5); 22 of 57
  libbpf-tools call `bpf_perf_event_output` (RESEARCH_DIRECTIONS.md on origin/main, lines 254-256).

### 3.2 After the JIT, in patched PTX

Dump: `W/proto/rec/dump/rec/e91931f94f7413d4a40d55c28267721323294acbe5fb4c108868414019de596c.ptx`
(run `W/runs/rec-pre1-20261128-220111-p1-rec`, object `bpf/r_rec_288.bpf.o`: exit probe on rms_norm,
every thread, 16-B record; `meta.txt:2-3`). Function
`__retprobe_func___Z12rms_norm_f32...`, lines 2549-2835. All lines below are of that file.

| argument | PTX | defined by | meaning |
|---|---|---|---|
| frame | `.local .align 8 .b8 __local_depot0[592];` (2558) | `mov.u64 %SPL, __local_depot0;` (2563), `cvta.local.u64 %SP, %SPL;` (2564), `add.u64 %rd1, %SP, 0;` (2565), `add.u64 %rd2, %SPL, 0;` (2566) | the probe's stack is the function's own `.local` depot |
| param0 `ctx` | `st.param.b64 [param0+0], %rd77;` (2812) | `mov.u64 %rd77, 0;` (2808) | the tool's `NULL` |
| param1 map | `st.param.b64 [param1+0], %rd76;` (2814) | `mov.u64 %rd76, 4;` (2807), its only definition | the map's fd as an immediate |
| param2 `flags` | `st.param.b64 [param2+0], %rd77;` (2816) | the same zero register as `ctx` | the tool's 0 |
| param3 data | `st.param.b64 [param3+0], %rd10;` (2818) | `add.s64 %rd10, %rd1, 408;` (2592) | a generic address: the depot's base plus a constant offset |
| param4 size | `st.param.b64 [param4+0], %rd3;` (2820) | `mov.u64 %rd3, 16;` (2567), its only definition | `sizeof(rec)` as an immediate |
| call | `call.uni (retval0), _bpf_helper_ext_0025, (param0, param1, param2, param3, param4);` (2822-2830) | | a same-module `.func` call |
| result | `ld.param.b64 %rd78, [retval0+0];` (2831), then `ret;` (2833) | | unused here |

- [read] fd 4 is the 1527 map: the run's agent logged "Copying map fd 4 to device, key size=4, value
  size=16, max ent=288, map_type = 1527" (`W/runs/rec-pre1-20261128-220111-p1-rec/client.log:30`).
- [read] The record is on the probe's stack and is written with local-space stores right before the
  call: `st.local.u64 [%rd2+408], %rd71;` (2780) and `st.local.u64 [%rd2+416], %rd74;` (2806).
- [read] The size register is also the fifth argument of every other helper call in the function (for
  example lines 2749 and 2793), so it is defined once at the top of the function, far from the call.
- [read] The trampoline's helper 25 loads three of its five parameters: param_1 (map, line 1985),
  param_4 (size, 2022) and param_3 (data, 2127). `ctx` and `flags` are never loaded.
- [read] The same shape in three more dumps: `dump/none/1f686988...ptx:2810-2835` (call behind
  `@%p1 bra $L__BB0_2;` at 2809, fd `mov.u64 %rd76, 4;`, size `mov.u64 %rd4, 16;` at 2568, data
  `add.s64 %rd1, %rd2, 408;` at 2593); `dump/ldr/dd6667e0...ptx:2810-2835` (RoPE-K leader probe, fd
  `mov.u64 %rd77, 4;`, size `mov.u64 %rd7, 16;` at 2568); `dump/k2s/25f9a304...ptx:2883-2907` (32-B record,
  fd `mov.u64 %rd99, 4;`, size `mov.u64 %rd20, 32;` at 2571, data `add.s64 %rd3, %rd18, 392;` at 2596, and
  the result is used: `min.u64 %rd104, %rd102, 4;` at 2908).

What the routing pass sees:
- [read] The pass resolves a constant map only from `param0`: `R"(st\.param\.b64\s+\[param0\+0\],\s*([^;]+);)"`
  and accepts an immediate or a register whose single definition is `mov.[ubs]64 %r, <decimal>`
  (`P/attach/nv_attach_impl/nv_thread_local_routing.cpp:533-557`). It rewrites helper ids 1-3 only and
  copies every other call block unchanged (`:1324-1328`).
- [read] It has a resolver for stack addresses: `stack_slot` follows a register through single-definition
  `add` of an integer or `mov` down to `%SP` or `%SPL` plus a constant (`:375-400`).
- [inferred] So for helper 25 the fd, the size and the data offset are all in forms the pass's existing
  matchers accept (single-definition `mov` of a decimal; `%SP` + constant), but the fd sits in `param1`
  and the size in `param4`, which `constant_fd` does not read today, and the id is outside 1-3. A pass
  that handles helper 25 must read other parameter slots and must not take the shared zero register
  (`ctx`/`flags`) for the fd.
- [read] "the 1533 routed code handles constant fds only" (BRIEF section 4); a helper call the pass cannot
  parse "leaves the whole module unprobed" for 1533 (`P/runtime/src/bpf_map/gpu/README.md:133-134`).

---

## 4. (d) Loss channels

Standard:
- [read] **Perf buffer.** The kernel's channel is the `PERF_RECORD_LOST` record; libbpf turns it into
  `lost_cb(ctx, cpu, cnt)` (`libbpf.c:14002-14008`, type at `libbpf.h:1636`). The prototype's CPU side
  implements it: a full shard increments `lost_samples` and returns -1 with ENOSPC
  (`perf_event_handler.cpp:523-527`); the next sample that fits is published together with a
  `PERF_RECORD_LOST` carrying the count ("earlier drops are reported by a PERF_RECORD_LOST that is
  published together with the next sample that fits, so the consumer sees the loss in order",
  `perf_event_handler.cpp:484-501`). The CPU helper returns `-ENOSPC` to the program
  (`bpf_helper.cpp:1367-1371`).
- [read] `lost_samples` is touched at exactly four places, all in `output_data`
  (`perf_event_handler.hpp:98`; `perf_event_handler.cpp:479, 494, 500, 524`). [inferred] A count that is
  pending when the producer stops is never reported: nothing flushes it, and a dead thread's empty shard
  is erased with it (`perf_event_handler.cpp:787-797`). For a GPU stream fed by one long-lived thread this
  is the end-of-run case of acceptance case A6.
- [read] **Ring buffer.** The consumer API has no loss channel: the callback is `(ctx, data, size)`
  (`libbpf.h:1417`) and `ringbuf.c` contains no occurrence of "lost" (grep count 0). Loss is visible only
  to the producer: reserve returns NULL (`ringbuf_map.cpp:358-364`), `bpf_ringbuf_output` returns -1
  (`bpf_helper.cpp:1278-1281`); uapi: "Return 0 on success, or a negative error in case of failure."
  (`bpf.h:4619-4620`). Tools count it themselves in a map (the gpu_ext line in 3.1).

In the prototype's GPU maps:
- [read] **1527 today.** One `uint32_t dropped` per thread for full, oversize and busy together
  (`P/attach/nv_attach_impl/trampoline/gpu_helper_protocol.h:86-100`); the poll sums them and writes one
  WARN in the polling process's log (`nv_gpu_ringbuf_map.cpp:95-102`); a thread past the map's thread
  count returns 1 uncounted (`default_trampoline.cu:538-543`). The tool has no API to read any of it.
- [read] **1531 / 1532.** Status words through the standard lookup: "A lookup of key max_entries + i
  returns status word i" (`P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:16`); words: deliveries, exit
  delivery ran, owner pid, synchronizations covered, synchronizations at exit, launches after the last
  synchronization (`:46-61`). A tool reads them with `bpf_map_lookup_elem(fd, &k, buf)` for
  `k = max_entries + i` (`W/proto/tools/pt_loader.c:204-212`).
- [read] **1533.** A companion status array that the tool declares: "The companion is an ARRAY (key 4,
  value 8, at least 16 entries) named the hash map's name cut to 12 bytes plus `_st`. It binds only when
  exactly one such array exists and exactly one 1533 map derives that name"
  (`P/runtime/src/bpf_map/gpu/README.md:44-47`). Words 0-5 are the delivery status, 6-12 the loss and
  event counters (EEXIST, E2BIG, unstable variants, bad flags, full walks), 13-15 reservation count, live
  and refused slots (`README.md:58-71`). The owner's delivery copies all words after each delivery
  (`nv_gpu_model_maps.cpp:792-798`); "Companion words are independent counters" (`README.md:137-138`).
  A tool reads it as an ordinary array: `bpf_map_lookup_elem(fd, &k, &w)` for k = 0..15
  (`W/proto/tools/pt_loader.c:52-67, 227-235`; tool side `W/proto/tools/pt_hash.bpf.c:78`).
- [measured-before] The companion's counts were exact in the hash round: "every map value equals the
  tool's hits plus its successful inserts and the companion's EEXIST its failed inserts"
  (`R/hash-build-20261127/README.md:88-90`); "each lost first touch is one EEXIST in the companion"
  (`:93-94`).
- [read] **gpu_ext's precedent**: a second dlsym'd symbol returning a stats struct with drop counts by
  reason (section 2). Not in the prototype.

---

## 5. (e) Requirement 5 and the consumer-API options

Quotes (`git -C /home/jetson/src/results show origin/main:RESEARCH_DIRECTIONS.md`, file last changed in
06669ffdf):
- Line 120: "5. A defined CPU-side view through the standard `bpf()` API, ideally per-CPU map semantics."
- Line 195 (open questions): "- The `bpf()` view of a map whose storage follows the hardware."
- Line 259: "What carries over is the programming model (eBPF, libbpf, standard map APIs, common idioms)."
- Lines 254-256: "**What CPU tools use** (57 libbpf-tools, `.bpf.c` files naming each): `bpf_ktime_get_ns`
  36, `bpf_get_current_comm` 35, `bpf_probe_read*` 25, `bpf_perf_event_output` 22, `bpf_get_stackid` 7;
  HASH maps 48."

Options. Build costs are lists of code sites; sizes are [estimate]. In every option the GPU-side ring
and the delivery into host memory are the same work and are not counted here. The choice is the user's
(BRIEF section 7).

| # | consumer API | tool source | loss channel | build cost on the CPU side | known limits |
|---|---|---|---|---|---|
| 1 | **Keep the bespoke poll**: the dlsym'd callback, walking whatever the delivery filled | loader stays bpftime-only, as all five callers today | none in the callback; needs one of rows A-C below | smallest: a new `drain_data` for the new storage behind the same symbol and chain (section 2). [estimate] one map class | not requirement 5: no `bpf()` view at all (lookups ENOTSUP, `nv_gpu_ringbuf_map.cpp:110-137`); callback has no room for a shard id or a count without a new symbol; measured ceiling 43.6M/s idle, 19M/s loaded (`R/rec-current-20261128/README.md:210, 250-251`) |
| 2 | **Bespoke poll, version 2**: a new symbol whose callback carries shard and sequence, or batches (pointer + count) | loader bpftime-only; gpu_ext's loaders would need the new name | can be in the same symbol (a stats call as gpu_ext's) | row 1 plus one exported symbol (`syscall-server.version:2`, `syscall_server_main.cpp:744-758`, three forwarding functions) | same as 1 for requirement 5 |
| 3 | **Standard ring buffer**, fed by a CPU feeder in the application process | loader is plain libbpf (`ring_buffer__new/poll`); the probe keeps helper 25 on the declared map, or uses 130 if registered | none in the API; needs row A, B or C | feeder (reserve + copy + submit per record, or a new batch insert that keeps the no-wrap padding rule of `ringbuf_map.cpp:352-373`); type reporting or a real RINGBUF map bound to the GPU ring (1.6); wakeups exist. [estimate] feeder + binding + 4 type checks | per-record feeder cost 164-173 ns measured through a helper, one producer (`U/remeasure-20261108/README.md:31, 35`) = at most 5.8-6.1M/s [computed] against A2's 52M/s; one stream, so shard and thread identity must be inside the record; the ring's size is the tool's `max_entries`; consumer stalls behind a BUSY record only if the feeder dies mid-record (recovered in `epoll_wait`, `ringbuf_map.cpp:432-462`) |
| 4 | **Standard perf buffer**, fed by the same feeder | the libbpf-tools form unchanged: PERF_EVENT_ARRAY map, `bpf_perf_event_output(ctx, &events, BPF_F_CURRENT_CPU, &rec, sizeof(rec))`, `perf_buffer__new(fd, pages, sample_cb, lost_cb, ...)` | **standard**: `lost_cb(ctx, cpu, cnt)` | feeder calling `bpftime_perf_event_output`; binding of a GPU ring to a type-4 map; a function that adds GPU drop counts to the feeder shard's `lost_samples` and one that flushes a trailing count as a lone `PERF_RECORD_LOST`; a key rule (which "cpu" a record goes to). [estimate] as row 3 plus two small functions | per-record feeder cost 396 ns (`U/remeasure-20261108/README.md:27`) = 2.5M/s [computed]; two more copies per record in the consumer's `epoll_wait` (`perf_event_handler.cpp:594-601`); buffers are `page_cnt` pages per key, chosen by the tool; "cpu" in the callbacks is the map key, not a GPU thread; no reason code in `lost_cb`, one number only |
| 5 | **Pull through `bpf()` commands** (lookup / lookup-and-delete on the map fd) | plain `bpf()` calls, no libbpf consumer object | status keys on the same fd (row B) | a pop or keyed lookup on the new map type (`syscall_context.cpp:942-1020`) | measured about 7M 40-B records/s through intercepted lookups and 7.50M/s QUEUE pops; `BPF_MAP_LOOKUP_BATCH` returns EINVAL (`R/step0-checks-20261115/e6-drain/README.md:28-42, 139`; the rates as cited by reader_af6844) |
| 6 | **Both**: a standard presentation (3 or 4) as the default view and the bespoke bulk poll (1 or 2) for rates the standard path cannot carry | tool chooses | per presentation | sum of the two; needs a rule that one record is delivered through exactly one of them | two consumers of one stream must not both advance it (today: "One poller per map", reader_aad0e7) |

Loss-channel rows that go with 1, 2, 3 and 5:

| | channel | precedent | build cost |
|---|---|---|---|
| A | companion status ARRAY named after the stream map, read with `bpf_map_lookup_elem` | 1533 (`P/runtime/src/bpf_map/gpu/README.md:44-71`; binding `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:536-628`) | reuse of the binding by name; the delivery writes the words. Works for any map type, including a real RINGBUF, because it is a separate map |
| B | status words at keys `max_entries + i` of the stream map itself | 1531/1532 (`nv_gpu_model_maps.hpp:16, 46-61`) | a lookup on the new type; not possible on a real RINGBUF or PERF_EVENT_ARRAY map without changing what their lookups mean (`ringbuf_map.cpp:112-118`; `perf_event_array_map.cpp:28-36`) |
| C | a stats symbol found by dlsym | gpu_ext (section 2) | one exported symbol; bpftime-only |
| D | `PERF_RECORD_LOST` -> `lost_cb` | the CPU perf path (section 4) | row 4 only |

"Per-CPU map semantics" in requirement 5, against the code [inferred]: among stream maps only
PERF_EVENT_ARRAY has a per-CPU key (the consumer gets `cpu`). libbpf's default opens keys 0-5 on this
board; the hardware shards are 8 SMs or 384 warp slots. A one-to-one "shard = cpu" view needs a loader
that names its keys (`p->cpus[i]`, `p->map_keys[i]`, `libbpf.c:13919-13920`), which is no longer the
unmodified `perf_buffer__new` call. With the default call, shards would be folded onto 6 keys.

---

## 6. Gaps

- Idle CPU of an unmodified libbpf consumer (`ring_buffer__poll` / `perf_buffer__poll` at 100 ms) in this
  tree, with the 1 ms slicing of `syscall_context.cpp:1619-1629`: not measured. The only figure found
  (0-10 ms of CPU per 10 s, `U/improve-20261106/README.md:242-244`) is from the old dev base with a change
  that is not in this tree.
- Throughput of a native (non-eBPF) feeder loop calling `ringbuf::reserve/submit` or
  `software_perf_event_data::output_data` directly, and of libbpf's two consumers with a light callback
  at tens of millions of records per second on this board: not measured. The 164-396 ns figures include a
  uprobe program's helper dispatch and are for 8-byte records.
- That the agent's delivery thread can call the ring buffer and perf producer entry points: inferred from
  the entry points' signatures and their use by CPU helpers in traced processes; never built.
- No dumped PTX has a helper 25 call with a record larger than 32 B, a non-constant size, a non-constant
  map, or a program that also holds a 1530-1533 map (routing pass active, by-value area). The call form in
  3.2 is from four unrouted programs.
- Whether ptxas inlines `_bpf_helper_ext_0025` into the probe function: not checked here (the dumps hold
  `probed.sass`, not read for this report).
- `struct bpftime_gpu_ringbuf_stats`: its definition was not found by a grep of gpu_ext's working tree
  (a sparse, blobless clone; blobs that are local but not checked out were not searched). Only the fields
  its loaders use are listed.
- gpu_ext's ring capacity per run: the file reads `max_entries` 256, reader_a190ad reports 44 entries from
  a run script patch; I did not re-read the patch.
- What the GPU program's return value (gpu_ext returns helper 25's result) is used for by the attach:
  not traced.
- libbpf's behaviour when a map of an unknown type number is created through bpftime is known only from
  1527 and 1530-1533 working today; no check was made of libbpf code paths that special-case types 4 and
  27 beyond the three cited (`ringbuf.c:96`, `libbpf.c:13856`, `libbpf.c:5532`).
- The order in which one feeder would interleave shards into a single standard stream, and the latency a
  standard consumer would see, depend on the delivery design and are outside this report.

## 7. Statements of earlier readers that this report supersedes

- reader_aad0e7, gaps: "No patched PTX dump with an actual helper 25 call site exists, so the callseq
  shape is inferred from helper 1 fixtures." Four such dumps exist since the 11-28 round
  (`W/proto/rec/dump/{rec,none,ldr,k2s}`); the shape is confirmed (3.2), and the fd is in `param1`, not
  `param0` as for helper 1.
- reader_aad0e7, facts: "The measurement harness has no 1527 probe and no ringbuf poll yet." It has both
  now: `W/proto/rec/pt_rec.bpf.c` and `W/proto/rec/pt_loader_rec.c`.
