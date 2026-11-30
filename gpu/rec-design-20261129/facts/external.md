# External designs for bounded record buffers, and what transfers to a GPU

Reader report for `proto/recdesign/BRIEF.md` (2026-11-29). Read-only: nothing built, nothing run on the
GPU, no git ref touched. Everything below is a quote or a paraphrase with file and line, a results
path, or a URL; anything marked [inferred] is my reasoning, not a source statement.

Path shorthands:

- `K` = `/home/jetson/src/l4t-r39.2.1/Linux_for_Tegra/source/kernel/kernel-noble` (Linux 6.8.12, `K/Makefile:2-4`)
- `L` = `/home/jetson/src/bpftime-proto-70f7/third_party/bpftool/libbpf/src`
- `GX` = `/home/jetson/src/refs-untrusted/gpu_ext` at `50a51ad4` (untrusted; read only; blobless clone, so
  files outside the sparse working tree were read with `git show HEAD:<path>` only after checking the
  blob is local)
- `GXP` = `/home/jetson/src/refs-untrusted/gbpf-paper`
- `R` = `/home/jetson/src/results/gpu`
- `S` = `/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad` (web downloads, see section 12)

Two questions run through every entry because the brief makes them the tightest constraints:
**(Q1)** what happens when a writer stalls between reserve and commit (the brief: gaps of about 2.5 ms
in which warps stand still, and "a reader must never wait without bound on a slot whose writer has
reserved and not committed"), and **(Q2)** does a failed reservation burn a position, and where is the
loss counted so the reader can see it.

## 0. One-page comparison

| design | reserve | commit | reader vs reserved-uncommitted (Q1) | when full | loss counted where (Q2) | shards, merge, order | wakeup | record size |
|---|---|---|---|---|---|---|---|---|
| BPF ringbuf | spinlock, advance `producer_pos`; header `len \| BUSY` | `xchg` clears BUSY, lockless | stops at the first BUSY record; later committed records wait behind it; a stalled writer also makes reservations fail once its record is a ring-length behind | reserve returns NULL / output `-EAGAIN`; no position burned | **nowhere in the kernel**; the program must count | one ring for all CPUs; order = reservation order | irq_work, only if the consumer has caught up; flags override | variable, 8-B header, 8-B aligned |
| perf buffer (+ BPF perf event array, libbpf `perf_buffer`) | per-CPU, preemption off, CPU-local cmpxchg on `head` | outermost nested writer publishes `data_head` | never sees it: head is published only when the outermost writer ends | drop new: `rb->lost++`, `-ENOSPC`; (or overwrite mode) | in-band `PERF_RECORD_LOST` in the same buffer on the next success; libbpf `lost_cb(cpu, cnt)` | one buffer per CPU; libbpf drains buffer by buffer, callback gets `cpu`; no cross-CPU order | irq_work every `wakeup_events` / watermark | variable, `header.size` |
| ftrace ring buffer | per-CPU, preemption off, `local_add_return` on page write index | outermost writer moves `commit` | reads only up to the commit; "nothing more to read" | two modes: drop new (`dropped_events`) or overwrite oldest page (`overrun`) | three per-CPU counters; reader gets `lost_events`; a read page carries `RB_MISSED_EVENTS` + count | per CPU; merge by smallest timestamp | irq_work when waiters are pending | variable, 4-B header + time delta |
| LTTng ring buffer | cmpxchg on a per-buffer `offset`; per-CPU or global sync | **unordered**: add slot size to the sub-buffer's commit counter | reader takes whole sub-buffers, only "fully committed" ones, else `-EAGAIN` (never waits); a writer stuck in the sub-buffer about to be reused costs later writers a counted drop, not a wait | discard new (`records_lost_full`) or overwrite oldest sub-buffer | three counters by reason, saved with each sub-buffer into the trace; overwrite mode: sub-buffer sequence numbers | per CPU; reader sorts by timestamp | by writer (irq_work), by timer, or none; switch timer flushes partial sub-buffers | variable, must fit a sub-buffer |
| DPDK `rte_ring` | CAS loop on `prod.head` by n | **in order**: waits until `prod.tail` == own start, then stores tail | reader sees only up to `prod.tail`; a stalled producer stalls every later producer's commit (documented "non-preemptive") | enqueue returns 0 (or a partial burst); no position burned | caller | one ring; FIFO | none (polled) | fixed elements, bursts of n |
| Vyukov bounded MPMC | CAS on `enqueue_pos` guarded by per-cell sequence | store cell sequence = pos+1 | dequeue returns false at an uncommitted cell (looks empty) | returns false; no position burned | caller | one queue; FIFO per producer | none | fixed cells |
| NVBit channel 1.8.2 | `fetch_add(nbytes)` on `head_bytes` (device scope) | `fetch_add(nbytes)` on `tail_bytes` (unordered sum) | host reads only a prefix announced through a doorbell after `tail == head` | **blocks**: the crossing writer flushes, all others spin | no drops by design; oversize / zero-size `push` returns silently | one channel per context; reservation order within a round | host thread busy-polls the doorbell | variable (bytes) |
| CUPTI activity buffers | driver internal | driver internal | default flush holds back buffers with incomplete records; forced flush returns them | drop when no client buffer / device buffer full | `cuptiActivityGetNumDroppedRecords` (reset on read) | buffers per context/stream; no order promise in the header | buffer-complete callback; flush thread | variable (typed records) |
| gpu_ext repo (device records) | (a) bpftime's per-thread 1527 ring; (b) tool-level plain `slot = *counter` in a 1503 array | (a) busy/dirty word; (b) plain `*counter = slot + 1` | (a) drain skips an odd dirty word; (b) read once after the run | (a), (b) drop new | (a) per-thread or per-reason words (revision branch); (b) plain `total_overflow += 1` | (a) one ring per launch-linear thread; (b) one slot per logical warp/thread of one known geometry | poll loop | fixed slots |

Sources for each cell are in the sections below.

## 1. BPF ring buffer (`BPF_MAP_TYPE_RINGBUF`)

Sources: `K/kernel/bpf/ringbuf.c`, `K/Documentation/bpf/ringbuf.rst`, `L/ringbuf.c`.

**Layout.** One ring shared by all CPUs. Positions are "two logical and ever-increasing counters"
(`ringbuf.rst:156-162`); consumer and producer positions sit on separate pages so they can be mapped
with different permissions (`ringbuf.c:49-75`), and `pending_pos` shares the producer page
(`ringbuf.c:54-55, 72-75`). The data area is mapped twice back to back so a record that wraps is
contiguous in virtual memory (`ringbuf.c:101-117`, `ringbuf.rst:185-192`). Size is a power of two of
pages (`ringbuf.c:196-199`).

**Reserve.** `__bpf_ringbuf_reserve` (`ringbuf.c:406-466`): `len = round_up(size + BPF_RINGBUF_HDR_SZ, 8)`
(`:415`); load `consumer_pos` with acquire (`:419`); take the ring's spinlock, or in NMI only try it:

```
	if (in_nmi()) {
		if (!raw_spin_trylock_irqsave(&rb->spinlock, flags))
			return NULL;
	} else {
		raw_spin_lock_irqsave(&rb->spinlock, flags);
	}
```
(`ringbuf.c:421-426`). Then it advances `pending_pos` over records that are no longer busy (`:432-441`),
checks space (`:449-453`), writes the header `hdr->len = size | BPF_RINGBUF_BUSY_BIT` (`:457`) and
publishes `producer_pos` with a release store (`:460-461`). The doc: "Producer counter increments are
serialized under spinlock, so there is a strict ordering between reservations. Commits, on the other
hand, are completely lockless and independent." (`ringbuf.rst:178-180`).

**Commit.** `bpf_ringbuf_commit` (`ringbuf.c:487-513`): `new_len = hdr->len ^ BPF_RINGBUF_BUSY_BIT`,
optionally `| BPF_RINGBUF_DISCARD_BIT`, then `xchg(&hdr->len, new_len)` (`:496-501`).
`bpf_ringbuf_output` is reserve + `memcpy` + commit (`:541-558`).

**Q1, reserved but uncommitted.** The consumer stops:

```
			/* sample not committed yet, bail out for now */
			if (len & BPF_RINGBUF_BUSY_BIT)
				goto done;
```
(`L/ringbuf.c:251-253`). The doc states the consequence: "All records become available to consumer in
the order of reservations, but only after all previous records where already committed. It is thus
possible for slow producers to temporarily hold off submitted records, that were reserved later."
(`ringbuf.rst:180-183`). A stalled writer also blocks other writers once the ring wraps to it: the
space check fails if "oldest not yet committed record until newest record does not span more than
(ringbuf_size - 1)" is violated (`ringbuf.c:443-453`, `new_prod_pos - pend_pos > rb->mask`). So one
uncommitted record gives head-of-line blocking for the reader and, a ring-length later, failures for
every writer.

**Full (Q2).** Reservation fails, nothing blocks: "if there is no more space left in ring buffer,
reservation fails, no blocking" (`ringbuf.rst:76-77`). `reserve` returns NULL (`ringbuf.c:449-453`),
`output` returns `-EAGAIN` (`:552-553`). A failed reservation does not move `producer_pos` (the unlock
at `:451` precedes any store). **There is no loss counter in the map**: `struct bpf_ringbuf`
(`ringbuf.c:26-76`) has none, and `bpf_ringbuf_query` exposes only available data, ring size and the
two positions (`:569-587`). The NMI path is a second drop cause without a counter: "in NMI context,
`bpf_ringbuf_reserve()` might fail to get a lock, in which case reservation will fail even if ring
buffer is not full" (`ringbuf.rst:152-154`).

**Order and merge.** One ring, so the order is the reservation order across all CPUs; the stated
motivation is "preserving ordering of events that happen sequentially in time, even across multiple
CPUs" (`ringbuf.rst:19-20`). Sharding is left to the user through map-in-map, e.g. "a small pool of
ring buffers with hashed task's tgid being a look up key to preserve order, but reduce contention"
(`ringbuf.rst:65-67`). libbpf's `ring_buffer` manager walks its rings one after another
(`L/ringbuf.c:292-303, 317-328`); it promises nothing across rings.

**Wakeup.** `irq_work` → `wake_up_all` (`ringbuf.c:150-155`). Self-pacing: notify "only if consumer has
already caught up right up to the record being committed" (`ringbuf.rst:194-199`; code
`ringbuf.c:506-512`), with `BPF_RB_NO_WAKEUP` / `BPF_RB_FORCE_WAKEUP` to override.

**Record size.** Variable. 8-byte header `{u32 len; u32 pg_off}` (`ringbuf.c:83-87`), records 8-byte
aligned (`:415`), max `UINT_MAX/4` (`:24`); two top bits of `len` are busy and discard
(`ringbuf.rst:166-170`). Discarded records are skipped by the consumer but still consume space
(`L/ringbuf.c:256-268`).

**A never-wait reader lock elsewhere in the same file.** The user-space-producer variant guards its
kernel consumer with a busy bit and returns instead of waiting: "we instead simply disallow concurrent
access to the ring buffer by kernel consumers, and return -EBUSY" (`ringbuf.c:43-46`); code
`if (!atomic_try_cmpxchg(&rb->busy, &busy, 1)) return -EBUSY;` (`:757-759`). This is the same shape as
today's 1527 busy word, applied on the consumer side.

**Measured elsewhere (not re-read, from `R/buffer-survey-20261111/notes.txt:181-186`, which cites kernel
commit c97099b0's message):** one shared ring under contention goes from 10.916 M records/s with 1
producer to about 2.0-2.1 M/s with 20-52 producers; with the consumer on the producer's CPU it
delivers about 3.05 M/s and drops 3.5-3.9 M/s.

## 2. perf ring buffer, `bpf_perf_event_output`, libbpf `perf_buffer`

Sources: `K/kernel/events/ring_buffer.c`, `K/kernel/trace/bpf_trace.c`, `K/include/uapi/linux/perf_event.h`,
`K/include/uapi/linux/bpf.h`, `L/libbpf.c`.

This is the contract helper 25 has in the kernel, so it is the one a standard consumer of today's
tools would expect.

**Which buffer.** The map is an array of perf events, one per CPU; the helper picks the current CPU
(`bpf_trace.c:633-634`), fails with `-E2BIG` for an index past the map, `-ENOENT` for an empty slot,
and `-EOPNOTSUPP` if `event->oncpu != cpu` (`bpf_trace.c:635-648`). Preemption is disabled around the
whole helper (`bpf_trace.c:678, 699`) and nesting is limited to three contexts, else `-EBUSY`
(`bpf_trace.c:656-664, 680-685`). The helper's documented return is "0 on success, or a negative error
in case of failure" (`bpf.h:2306-2307`).

**Reserve.** A CPU-local compare-and-swap loop on `rb->head`:

```
	offset = local_read(&rb->head);
	do {
		head = offset;
		tail = READ_ONCE(rb->user_page->data_tail);
		if (!rb->overwrite) {
			if (unlikely(!ring_buffer_has_space(head, tail,
							    perf_data_size(rb),
							    size, backward)))
				goto fail;
		}
		...
	} while (!local_try_cmpxchg(&rb->head, &offset, head));
```
(`ring_buffer.c:195-222`). `local_*` operations are atomic only against the same CPU's interrupts; the
design needs `preempt_disable()` (`ring_buffer.c:40`) so that concurrent writers are only nested ones.

**Commit, and Q1.** "We only publish the head (and generate a wakeup) when the outer-most event
completes." (`ring_buffer.c:28-35`). `perf_output_put_handle` returns early for nested writers
(`:60-64`), and the outermost issues `smp_wmb()` then `WRITE_ONCE(rb->user_page->data_head, head)`
(`:109-110`), re-checking for a nested writer that slipped in (`:112-128`). The reader therefore never
sees a reserved, uncommitted record: the published head lags until the whole nest is done. This works
only because writers on one CPU nest and the inner one finishes first (the ftrace code states the same
invariant in words: "the interruptions are in stack format (they finish before they come back to
us)", `K/kernel/trace/ring_buffer.c:3011-3012`); it has no meaning when writers are truly concurrent.

**Reader protocol.** Documented on the shared page: "User-space reading the @data_head value should
issue an smp_rmb(), after reading this value. When the mapping is PROT_WRITE the @data_tail value
should be written by userspace to reflect the last read data, after issueing an smp_mb() ... In this
case the kernel will not over-write unread data." (`perf_event.h:711-717`); the pairing table is in
`ring_buffer.c:84-108`. libbpf walks from `data_tail` to `data_head`, copies a record that wraps into a
scratch buffer, and writes the tail once at the end (`L/libbpf.c:13588-13633`).

**Full (Q2).** Non-overwrite mode drops the new record and counts it:

```
fail:
	local_inc(&rb->lost);
	atomic64_inc(&event->lost_samples);
	perf_output_put_handle(handle);
out:
	rcu_read_unlock();

	return -ENOSPC;
```
(`ring_buffer.c:259-266`); the error reaches the helper's caller (`K/kernel/events/core.c:7983-7993`).
The count is delivered **in band, in the same buffer, in front of the next record that fits**: on the
next successful reservation with `rb->lost != 0` the size is enlarged by a `lost_event`
(`ring_buffer.c:186-191`) and a `PERF_RECORD_LOST` record `{header, id, lost}` is written with
`lost_event.lost = local_xchg(&rb->lost, 0)` (`:244-255`; record layout `perf_event.h:881-889`). A
failed reservation does not move `head`. Overwrite mode exists (the buffer is overwrite when it is not
mapped writable, `ring_buffer.c:321-324`; the space check is skipped at `:199`).

**How the consumer sees it.** libbpf dispatches by record type: samples to
`sample_cb(ctx, cpu, data, size)`, losses to `lost_cb(ctx, cpu, lost_count)`
(`L/libbpf.c:13994-14008`). Both callbacks carry the CPU, i.e. the buffer identity.

**Merge and order.** None across buffers. `perf_buffer__poll` processes each buffer that epoll reports,
one at a time (`L/libbpf.c:14035-14053`); `perf_buffer__consume` loops over all buffers
(`:14120-14130`). The promise is per-buffer order plus the buffer's id. The ringbuf doc names this as
perf buffer's weakness (`ringbuf.rst:14-27`).

**Wakeup.** `irq_work` (`ring_buffer.c:20-26`), triggered when the head passes the watermark
(`:234-235`) or every `wakeup_events` samples; libbpf sets `attr.wakeup_events = sample_period`,
default 1 (`L/libbpf.c:13781-13790`).

**Record size.** Variable; each record starts with a `perf_event_header` whose `size` the reader uses to
step (`L/libbpf.c:13601-13626`).

## 3. ftrace ring buffer

Sources: `K/kernel/trace/ring_buffer.c`, `K/Documentation/trace/ring-buffer-design.rst`, `K/kernel/trace/trace.c`.

**Model.** One buffer per CPU made of linked pages. "No two writers can write at the same time (on the
same per-cpu buffer), but a writer may interrupt another writer, but it must finish writing before the
previous writer may continue. This is very important to the algorithm. The writers act like a
"stack"." (`ring-buffer-design.rst:80-84`). `ring_buffer_lock_reserve` disables preemption
(`ring_buffer.c:3808`) and takes a per-context recursion bit (`:3826`, `:3215-3231`).

**Reserve.** `write = local_add_return(info->length, &tail_page->write);` (`ring_buffer.c:3604`): an
add, not a compare-and-swap, so the position is claimed in one step; if it "shot pass the end of this
buffer page" the slow path `rb_move_tail` runs (`:3611-3615`). A reservation that crossed the page end
is backed out or padded (`:2646-2658`, `rb_reset_tail`).

**Commit, and Q1.** "The commit page only is updated by the outermost writer in the writer stack."
(`ring-buffer-design.rst:233-235`); code `rb_end_commit` → `rb_set_commit_to_write`
(`ring_buffer.c:3059-3089, 3002-3057`), whose comment says "We only race with interrupts and NMIs on
this CPU ... the interruptions are in stack format (they finish before they come back to us)"
(`:3007-3014`). The reader reads up to the commit only: "If the read meets the last commit (real commit
not pending or reserved), then there is nothing more to read. The buffer is considered empty until
another full commit finishes." (`ring-buffer-design.rst:368-370`).

**Reader takes pages, not records.** "The reader has its own page to use ... it will swap its page with
the head_page. The old reader page will become part of the ring buffer and the head_page will be
removed." (`ring-buffer-design.rst:120-126`), and "The reader cannot swap a page into the ring buffer
if the commit page is still on that page." (`:367-368`). Writers never take a lock for this
(`:484`).

**Full (Q2).** Two modes, stated in the doc: "Producer/consumer mode is where if the producer were to
fill up the buffer before the consumer could free up anything, the producer will stop writing to the
buffer. This will lose most recent events. Overwrite mode is where ... the producer will overwrite the
older data. This will lose the oldest events." (`ring-buffer-design.rst:72-78`). Code: in
producer/consumer mode `local_inc(&cpu_buffer->dropped_events)` (`ring_buffer.c:2715-2717`); in
overwrite mode the overwritten page's entry count goes to `overrun` (`local_add(entries, &cpu_buffer->overrun);`,
`:2459-2468`); a third
counter `commit_overrun` counts writes that wrapped onto an unfinished commit (`:2685-2687`,
`:2738-2743`). The three are separate fields (`:471-473`) with separate accessors
(`:4267-4330`).

**How the reader sees losses.** When the reader swaps a page it computes the overrun delta
(`ring_buffer.c:4631-4632, 4668-4671`), `ring_buffer_consume` returns it through `lost_events`
(`:5054-5082`), and a page handed to user space carries it in band: flag `RB_MISSED_EVENTS` in the
page's commit field and, if there is room, the count stored after the data (`:5836-5847`). The text
output prints `CPU:%d [LOST EVENTS]` (`K/kernel/trace/trace.c:4513-4515`).

**Merge and order.** Across CPUs by timestamp: "Pick the entry with the smallest timestamp"
(`trace.c:3742-3751`). Every event carries a 27-bit time delta (`ring_buffer.c:48-52`), and most of the
reserve path is timestamp bookkeeping for nested writers (`:3572-3674`).

**Wakeup.** `irq_work` only if a waiter registered (`ring_buffer.c:3111-3123`), plus "buffer is N% full"
waiters (`:3125-3142`).

**Record size.** Variable; 4-byte header `type_len:5, time_delta:27` plus `array` (`ring_buffer.c:46-60`).
Events are discarded by turning them into padding (`:3091-3102`).

## 4. LTTng ring buffer (web)

Sources: lttng-modules v2.13.14, fetched raw from
`https://raw.githubusercontent.com/lttng/lttng-modules/v2.13.14/` + `include/ringbuffer/frontend_api.h`,
`include/ringbuffer/config.h`, `include/ringbuffer/frontend_types.h`,
`src/lib/ringbuffer/ring_buffer_frontend.c` (copies in `S/dl-lttng/`); LTTng documentation
`https://lttng.org/docs/v2.13/` (sections "Event record loss modes" and "Timers").

**Model.** A channel has one buffer per CPU (or one global buffer); a buffer is divided into
sub-buffers; the consumer takes whole sub-buffers. The configuration separates *where buffers are
allocated* from *how writers synchronize*:

```
 * RING_BUFFER_ALLOC_PER_CPU and RING_BUFFER_SYNC_PER_CPU :
 *   Per-cpu buffers with per-cpu synchronization. Tracing must be performed
 *   with preemption disabled (lib_ring_buffer_get_cpu() and
 *   lib_ring_buffer_put_cpu()).
 *
 * RING_BUFFER_ALLOC_PER_CPU and RING_BUFFER_SYNC_GLOBAL :
 *   Per-cpu buffer with global synchronization. Tracing can be performed with
 *   preemption enabled, statistically stays on the local buffers.
```
(`config.h:80-87`); the enum comments read `RING_BUFFER_SYNC_PER_CPU, /* Wait-free */` and
`RING_BUFFER_SYNC_GLOBAL, /* Lock-free */` (`config.h:118-121`). The second pair is the same idea as
the brief's rule for hardware ids: the position spreads load, exclusivity comes from real atomics.

**Reserve.** "Atomic wait-free slot reservation." (`frontend_api.h:130`). Fast path: read `buf->offset`,
compute the end, and `v_cmpxchg(config, &ctx->priv.buf->offset, o_old, o_end)`; on failure go to the
slow path (`frontend_api.h:165-171`). Return codes distinguish causes: "-EAGAIN if channel is disabled.
-ENOSPC if event size is too large for packet. -ENOBUFS if there is currently not enough space in
buffer for the event. -EIO if data cannot be written into the buffer for any other reason."
(`frontend_api.h:135-138`).

**Commit is unordered and is a counter, not a flag.** "Atomic unordered slot commit. Increments the
commit count in the specified sub-buffer, and delivers it if necessary." (`frontend_api.h:227-228`);
code `v_add(config, ctx->priv.slot_size, &cc_hot->cc);` after ordering the payload stores before it
(`frontend_api.h:246-260`). Out-of-order commits are expected: "commit count read can race with
concurrent OOO commit count updates", and the delivery check is written so that "we can never miss a
sub-buffer delivery" (`frontend_api.h:262-279`). A sub-buffer is complete when its commit count has
caught up with what was reserved in it ("the commit count reaches back the reserve offset for a
specific sub-buffer, which is completely independent of the order", `:276-278`).

**Q1.** The reader never examines individual records. `lib_ring_buffer_get_subbuf` refuses a sub-buffer
unless it "has been already fully committed" and is not "the same subbuffer in which the writer head
is", and then returns `-EAGAIN` (`ring_buffer_frontend.c:1349-1366, 1388-1398`): it does not wait. On
the writer side, when the ring wraps onto a sub-buffer that still has an unfinished reservation, the
new record is dropped and counted, not delayed:

```
			/*
			 * Next subbuffer reserve offset does not match the
			 * commit offset, and this did not involve update to the
			 * reserve counter. Drop record in producer-consumer and
			 * overwrite mode.  Caused by either a writer OOPS or
			 * too many nested writes over a reserve/commit pair.
			 */
			v_inc(config, &buf->records_lost_wrap);
			return -EIO;
```
(`ring_buffer_frontend.c:2105-2113`).

**Full (Q2).** Two modes (`config.h:122-125`: `RING_BUFFER_OVERWRITE, /* Overwrite when buffer full */`,
`RING_BUFFER_DISCARD, /* Discard when buffer full */`). In discard mode: "We do not overwrite non
consumed buffers and we are full : record is lost." → `v_inc(config, &buf->records_lost_full); return
-ENOBUFS;` (`ring_buffer_frontend.c:2085-2095`). Too large for a sub-buffer →
`records_lost_big`, `-ENOSPC` (`:2124-2131`). Three counters by reason per buffer:
`records_lost_full /* Buffer full */`, `records_lost_wrap /* Nested wrap-around */`,
`records_lost_big /* Events too big */` (`frontend_types.h:144-146`). The reservation word is not
advanced on these failures: the slow path returns the error before its `v_cmpxchg(config,
&buf->offset, offsets.old, offsets.end)` (`ring_buffer_frontend.c:2204-2211`).

**How the reader sees losses.** The counters are snapshotted when a sub-buffer is closed ("Populate the
records lost counters prior to performing a sub-buffer switch.", `ring_buffer_frontend.c:1855-1861`)
and travel with it. Documentation: in discard mode "LTTng increments a count of lost event records
when an event record is lost and saves this count to the trace. A trace reader can use the saved
discarded event record count of the trace to decide whether or not to perform some analysis even if
trace data is known to be missing."; in overwrite mode "LTTng writes to a given sub-buffer its sequence
number within its data stream ... a trace reader can use such sequence numbers to report lost
packets", but "LTTng doesn't write to the trace the exact number of lost event records in the lost
sub-buffers." Also: "in overwrite mode, the tracer abandons a whole sub-buffer as soon as a there's no
space left for a new event record, whereas in discard mode, the tracer only discards the event record
that doesn't fit." (all from `https://lttng.org/docs/v2.13/`, "Event record loss modes").

**Policy statement.** "By default, LTTng-modules and LTTng-UST are non-blocking tracers: when there's no
available sub-buffer to record an event, it's acceptable to lose event records when the alternative
would be to cause substantial delays in the execution of the instrumented application." (same section).
A blocking timeout exists only for the user-space tracer and only with discard mode.

**Wakeup and delivery triggers.** Three wakeup modes: "RING_BUFFER_WAKEUP_BY_TIMER uses per-cpu timers to
poll the buffers and wake up readers if data is ready. Mainly useful for tracers which don't want to
call into the wakeup code on the tracing path."; "RING_BUFFER_WAKEUP_BY_WRITER directly wakes up
readers when a subbuffer is ready to read."; "RING_BUFFER_WAKEUP_NONE does not perform any wakeup
whatsoever. The client has the responsibility to perform wakeups." (`config.h:99-111`). Separately a
**switch timer** closes partially filled sub-buffers: "When this timer expires, a sub-buffer switch
happens: for each ring buffer of the channel, LTTng marks the current sub-buffer as consumable and
switches to an available one to record the next events. ... useful to ensure that LTTng consumes and
commits trace data ... periodically in case of a low event throughput." (docs, "Timers").

**Merge and order.** Per-CPU streams with timestamps in every record; the reader sorts ("prints all
their events, sorting them chronologically", docs, Babeltrace paragraph).

**Record size.** Variable with alignment; a record must fit in one sub-buffer (`frontend_api.h:100-107`).

## 5. DPDK `rte_ring` multi-producer enqueue (web)

Sources: DPDK v24.11, `https://raw.githubusercontent.com/DPDK/dpdk/v24.11/` + `lib/ring/rte_ring_c11_pvt.h`,
`lib/ring/rte_ring_elem_pvt.h`, `doc/guides/prog_guide/ring_lib.rst`,
`doc/guides/prog_guide/env_abstraction_layer.rst` (copies in `S/dl-dpdk/`).

**Reserve.** A compare-and-swap loop that moves `prod.head` by `n` elements in one step:
`*free_entries = (capacity + cons_tail - *old_head)`; if `n > *free_entries` then `n = (behavior ==
RTE_RING_QUEUE_FIXED) ? 0 : *free_entries`; `rte_atomic_compare_exchange_strong_explicit(&r->prod.head,
old_head, *new_head, ...)` retried until it succeeds (`rte_ring_c11_pvt.h:65-104`). A full ring returns
0 before the CAS, so no position is burned (`:86-92`).

**Commit is in order, and waits.** After copying its elements the producer updates the tail only when
its predecessors have:

```
	/*
	 * If there are other enqueues/dequeues in progress that preceded us,
	 * we need to wait for them to complete
	 */
	if (!single)
		rte_wait_until_equal_32((uint32_t *)(uintptr_t)&ht->tail, old_val,
			rte_memory_order_relaxed);

	rte_atomic_store_explicit(&ht->tail, new_val, rte_memory_order_release);
```
(`rte_ring_c11_pvt.h:20-28`; called from `rte_ring_elem_pvt.h:329-336`). The guide: "A core can only
update it if ring->prod_tail is equal to the prod_head local variable." (`ring_lib.rst:270-271`).

**Q1 is a documented hazard.** "rte_ring supports multi-producer enqueue and multi-consumer dequeue.
However, it is non-preemptive ... a pthread doing multi-producers enqueues on a given ring must not be
preempted by another pthread doing a multi-producer enqueue on the same ring. ... Bypassing this
constraint may cause the 2nd pthread to spin until the 1st one is scheduled again. Moreover, if the
1st pthread is preempted by a context that has an higher priority, it may even cause a dead lock."
(`env_abstraction_layer.rst:820-835`). Two later modes exist for this: relaxed tail sync, where the
"tail value is increased not by every thread that finished enqueue/dequeue, but only by the last one
... helps to avoid the Lock-Waiter-Preemption (LWP) problem on tail update", at the price of "2 64-bit
CAS for each enqueue(/dequeue) operation" (`ring_lib.rst:384-395`); and head/tail sync, "fully
serialized: at any given moment only one enqueue/dequeue operation can proceed" (`:402-411`).

**Reader.** Sees only up to `prod.tail`, so never an uncommitted element. No wakeups (polling). Fixed
element size; bursts of n.

## 6. Vyukov's bounded MPMC queue (web)

Source: the author's page, archived copy
`https://web.archive.org/web/20210124181739id_/http://www.1024cores.net/home/lock-free-algorithms/queues/bounded-mpmc-queue`
(copy in `S/dl-vyukov/`). The live `www.1024cores.net` URL returned unrelated gambling content on
2026-11-29, so only the archive was used.

**Description by the author.** "According to the classification it's MPMC, array-based, fails on
overflow, does not require GC, w/o priorities, causal FIFO, blocking producers and consumers queue.
... It's not lockfree in the official meaning, just implemented by means of atomic RMW operations w/o
mutexes. The cost of enqueue/dequeue is 1 CAS per operation."

**Protocol.** Each cell has a sequence word, initialised to its index. Enqueue: read
`cell->sequence_` (acquire); `dif = seq - pos`; if `dif == 0` try
`enqueue_pos_.compare_exchange_weak(pos, pos + 1)`; if `dif < 0` `return false` (full); otherwise reload
`pos`. After the CAS: `cell->data_ = data; cell->sequence_.store(pos + 1, std::memory_order_release);`
(commit). Dequeue mirrors it with `dif = seq - (pos + 1)` and finally
`cell->sequence_.store(pos + buffer_mask_ + 1, ...)` (frees the cell for the next lap).

**Q1.** A cell whose writer won the CAS but has not stored `pos + 1` yet makes dequeue see `dif < 0` and
return false: the queue looks empty at that cell, and committed cells behind it are not reachable.
That is why the author calls it "blocking producers and consumers".

**Q2.** Full returns false without moving `enqueue_pos_`; counting is the caller's job.

**What is specific here.** The per-cell sequence word is both the commit mark and a lap number: a reader
can tell "written in this lap", "not yet written" and "left over from an earlier lap" from one word
per cell, without a global commit position.

## 7. NVBit's GPU-to-CPU channel (web)

Source: NVBit release v1.8.2 (published 2026-11-18),
`https://github.com/NVlabs/NVBit/releases/download/v1.8.2/nvbit-Linux-aarch64-1.8.2.tar.bz2`
(sha256 `c8d2459f060540107425b54c8f9293c89110fa5f191ec5ecb2b604b2b9590e98`), files
`core/utils/channel.hpp`, `tools/mem_trace/mem_trace.cu`, `tools/mem_trace/inject_funcs.cu`,
`tools/mem_trace/common.h` (extracted to `S/dl-nvbit/`; nothing from it was executed). The 11-11
survey read v1.8.1 (`R/buffer-survey-20261111/notes.txt:30-38`); line numbers below are for v1.8.2.

**Design comment, verbatim** (`channel.hpp:78-98`):

```
 * Head-sealed single-buffer GPU->CPU channel.
 *
 * Producers reserve bytes by incrementing head_bytes, write their packet into
 * the buffer, then advance tail_bytes to publish completion. head_bytes is the
 * reserved prefix of the current round; tail_bytes is the published prefix.
 *
 * When a reservation no longer fits, the first producer whose reservation
 * starts in the current buffer flushes prefix [0, curr). It waits until
 * tail_bytes == curr, rings the host-visible doorbell, and the host drains the
 * announced bytes and clears the doorbell. The flusher then resets tail_bytes
 * and head_bytes to start the next round.
 *
 * Invariants:
 * - 0 <= tail_bytes <= head_bytes while the round is open
 * - head_bytes > buff_size means the round is sealed / flushing
 * - reset is tail_bytes = 0, head_bytes = 0
```

**Reserve.** One fetch-add, no compare-and-swap, with device-scope atomics:
`cuda::atomic_ref<unsigned long long, cuda::thread_scope_device>` (`channel.hpp:120-121`);
`curr = head.fetch_add(nbytes, cuda::memory_order_relaxed); if (curr + nbytes <= buff_size) break;`
(`:133-139`). A reservation that does not fit **has already moved head** past `buff_size`; that is what
"sealed" means, and the burned bytes are thrown away at the reset.

**Commit.** `std::memcpy(buff + curr, packet, nbytes);` then
`tail.fetch_add(nbytes, cuda::memory_order_release);` (`:154-159`). Like LTTng, the commit is an
unordered sum: "all committed" is `tail == reserved prefix`.

**Full: block.** The writer whose reservation started inside the buffer spins until all earlier writers
have committed (`while (tail.load(...) != curr) {}`, `:143-146`), stores the byte count into the
doorbell with a system-scope atomic (`cuda::atomic_ref<int, cuda::thread_scope_system>`, `:208-209,
:224`), spins until the host writes 0 back (`:226-228`), and resets tail then head (`:230-232`). Every
other writer spins `while (head.load(...) > buff_size) {}` (`:147-151`). There is no drop path and no
timeout: a writer that never commits (Q1) stalls the flusher, and with it every thread that writes.

**Silent class.** `if (nbytes == 0 || nbytes > buff_size) { return; }` (`:123-125`): an oversize packet is
discarded without a counter.

**Reader.** One host thread per context busy-polls `recv` (`mem_trace.cu:477-479`), which reads the
doorbell (`channel.hpp:369-372`) and copies the announced prefix: plain `memcpy` from mapped pinned
host memory by default (`:387`), or, with `USE_ASYNC_STREAM`, `cudaMemcpyAsync(... cudaMemcpyDeviceToHost,
stream)` + `cudaStreamSynchronize(stream)` on a stream created with the highest priority
(`:291-298, :379-385`) **while the writing kernel is still running and spinning on the doorbell**. The
reader never sees an uncommitted packet because the doorbell is rung only after `tail == nbytes`
(`:219-224`).

**Where the words live.** The payload buffer: `cudaHostAlloc(..., cudaHostAllocMapped)` by default, or
`cudaMalloc` (`channel.hpp:306-313`). The doorbell: always mapped pinned host memory (`:300-304`).
`head_bytes` / `tail_bytes` are members of `ChannelDev` (`:113-114`), which mem_trace allocates with
`cudaMallocManaged` (`mem_trace.cu:235-236`). Size: `#define CHANNEL_SIZE (1l << 20)`
(`mem_trace.cu:72`).

**Known deadlock of the device-memory variant** (`mem_trace.cu:51-60`): "USE_ASYNC_STREAM version of
channel.hpp can cause deadlock if two kernels have some dependency, since after each kernel launch, a
device synchronization is needed for USE_ASYNC_STREAM version. Otherwise, the async copy in
ChannelHost->recv() and a CUDA API call following a kernel launch can cause a deadlock, where the CUDA
API call can take the CUDA context lock and waits for the kernel to finish, but the async copy in
ChannelHost->recv() is waiting for the aforementioned CUDA context lock, thus stalling the kernel to
finish". The tool's remedy is `cudaDeviceSynchronize()` after every launch plus a flush kernel
(`mem_trace.cu:304-316`).

**Per-warp records are the tool's choice, not the channel's.** mem_trace gathers 32 addresses with
`__shfl_sync` under `__ballot_sync(__activemask(), 1)` and "first active lane pushes information on the
channel" (`inject_funcs.cu:52-75`); the record is 8 + 5x4 + 4 (padding) + 32x8 = 288 B
(`common.h:36-44`, [arithmetic]). gpu_ext's NVBit adapter pushes one record per calling thread through
the same `push` (`GX` `git show HEAD:workloads/llama.cpp/observability_overhead/revision-rq4/nvbit_adapters/observability/inject_funcs.cu:17-27`).

**End of run.** A one-thread `flush_channel` kernel calls `channel->flush()`, which seals the round with
a CAS on head and flushes (`channel.hpp:162-202`); mem_trace launches it at context termination
(`mem_trace.cu:541-548`).

**Order.** One channel per context; within a round the byte order is the reservation order; packets
carry `grid_launch_id`, CTA and warp ids because the channel itself adds no identity
(`common.h:36-44`).

**Not measured by its authors** (`R/buffer-survey-20261111/notes.txt:38`): channel throughput, stall
counts and durations.

## 8. CUPTI activity buffers (local header)

Source: `/usr/local/cuda-13.2/targets/sbsa-linux/include/cupti_activity.h`. These buffers hold
driver-level records (kernels, memcpys, memsets), not records written by GPU threads; they are here
for the API shape.

- **Buffers are handed over whole, through two callbacks.** A request callback gives CUPTI an empty
  buffer and "can decline the request by setting *buffer to NULL. In this case CUPTI may drop activity
  records." (`:10823-10827`); a completion callback returns "a buffer containing activity records. The
  buffer contains validSize bytes of activity records ... The number of dropped records can be read
  using cuptiActivityGetNumDroppedRecords. After this call CUPTI relinquished ownership of the buffer"
  (`:10846-10853`).
- **Drops are counted and read through a query that resets**: "Get the number of records that were
  dropped because of insufficient buffer space. ... The dropped count maintained for the queue is reset
  to zero when this function is called." (`:10751-10760`), per context and stream (`:10762-10765`).
- **Incomplete records at flush time**: default flush "returns all the activity buffers which have all
  the activity records completed, buffers need not to be full though. It doesn't return buffers which
  have one or more incomplete records. Default flush can be done at a regular interval in a separate
  thread." Forced flush "returns all the activity buffers including the ones which have one or more
  incomplete activity records. It's suggested for clients to do the force flush before the termination
  of the profiling session ... In general, it can be done in the at-exit handler." (`:11066-11075`).
  The flush "doesn't issue any CUDA synchronization calls implicitly thus it's not guaranteed that all
  activities are completed on the underlying devices ... It is the client's responsibility to issue
  necessary CUDA synchronization calls before calling this function" (`:11058-11064`).
- **Device-side pool with a bound**: device buffer default "3200000 (~3MB) which can accommodate
  profiling data up to 100,000 kernels, memcopies and memsets combined" (`:9895-9896`), pool limit
  default 250 (`:9942`), buffers reused so that "memory footprint does not scale with the kernel count"
  (`:9876-9878`); "Having smaller buffer size increases the risk of dropping timestamps for records if
  too many kernels or memcopies or memsets are launched at one time." (`:9889-9890`).
- PC sampling reports hardware drops next to the data: `droppedSamples`, "Number of samples that were
  dropped by hardware due to backpressure/overflow." (`:6290-6293`).

## 9. gpu_ext: what its repository implements for records, against what its paper describes

### 9.1 Repository (`GX` at 50a51ad4)

The device-side runtime is not in this repository. `.gitmodules` lists libbpf, bpftool, the kernel
module fork, faiss, llama.cpp, vllm and the paper, and no bpftime (`GX` `git show HEAD:.gitmodules`).
What exists falls into three separate things:

**(a) Kernel-side tools on the ordinary kernel ring buffer.** `extension/gpu_sched_trace.bpf.c:57`
(`BPF_MAP_TYPE_RINGBUF`), `:97` (`bpf_ringbuf_reserve`), `:130` (`bpf_ringbuf_submit`) on kprobes of
driver functions (`:89, 141, 195, 246`); the same in `extension/prefetch_trace.bpf.c:40, 164, 225` and
`extension/chunk_trace.bpf.c:22, 56`. These are CPU programs on driver hooks. They are not GPU
records.

**(b) Device records through bpftime's per-thread 1527 ring.** The tool
`workloads/llama.cpp/observability_overhead/revision-rq4/results-table1-warp-plt-575-03/gpubpf_tool_build/kernelretsnoop/kernelretsnoop.bpf.c`
declares `BPF_MAP_TYPE_GPU_RINGBUF_MAP 1527` with `max_entries 256` and a 32-B value (`:7, :14-19`),
filters to lane 0 by index arithmetic (`if ((linear_thread & 31) != 0) return 0;`, `:42-43`) and calls
`bpf_perf_event_output(NULL, &rb, 0, &data, sizeof(struct data))` (`:49-50`). The ring is still one
ring per launch-linear thread, sized by hand (524,288 slots; 892 MiB for 22 MiB of records,
`R/buffer-survey-20261111/notes.txt:137`).
- The only ring code in `GX` is a **host-side** patch,
  `git show HEAD:workloads/llama.cpp/observability_overhead/revision-rq4/transport-soa-20260908/host-transport-soa.patch`:
  it edits `runtime/src/bpf_map/gpu/nv_gpu_ringbuf_map.cpp` so the drain reassembles "transposed"
  records (patch lines 44-110) and documents the levels: "2 = encoded tail publication: an unlocked
  dirty word carries the published tail shifted left by one (odd = an in-progress producer, skipped by
  the drain), 3 = that publication with records transposed so the host reassembles each record into
  local_buffer before delivery" (patch lines 133-139), "all levels stay per-event publication schemes,
  not warp-level record batching" (patch lines 13-14).
- The matching **device-side writer is not in `GX`**. It is in bpftime commit `886b4ca3` ("feat(gpu): add
  record-preserving transposed ring transport", 2026-09-08), which a local clone has only on the remote
  branch `official/revision/automatic-warp-execution` (`git -C /home/jetson/src/bpftime-proto-70f7
  branch -r --contains 886b4ca`); it is not an ancestor of `official/master` (350155372;
  `git merge-base --is-ancestor 886b4ca official/master` exits 1) nor of the prototype tip 004216068.
  In that commit's `attach/nv_attach_impl/trampoline/default_trampoline.cu`:
  - a per-map block of drop counters by reason, `struct ringbuf_error_counters { oob_drops; full_drops;
    bad_size_drops; other_drops; }` (`:440-445`), placed after the last thread's ring (`:473-475`) and
    incremented with `atomicAdd_system` (`:477-491`); a thread past the thread count is counted
    (`oob_drops`, `:477-481`), unlike today's prototype;
  - an opt-in flag "Bit 63 of bpf_perf_event_output flags: opt-in GPU-only per-active-warp output. When
    set, only the first active lane of the calling warp runs the ring-buffer reserve/copy path; all
    other active lanes return 0." (`:447-450`), implemented with `__activemask()` and `__ffs`
    (`:459-466`);
  - the level-2 protocol: read the dirty word; odd → `other_drops`, return 4; `atomicCAS_system(dirty,
    pre, pre | 1)`; `membar.sys`; read head; `membar.sys`; full → `full_drops`, restore, return 2;
    write; `membar.sys`; `atomicExch_system(dirty, (tail + 1) << 1)` (`:599-634`). Its comment: "A crash
    while locked leaves the word odd, the slot skipped forever by the drain and later calls of the same
    thread dropped with the collision color" (`:591-593`).
  This is still one ring per thread index in host-registered memory with system-scope atomics; only the
  layout and the publication word changed. Measured by its authors (RTX 5090): transport 2 → 3 is
  1.65x, and transport 3 still loses 99.10% of throughput with full records
  (`git show HEAD:.../revision-rq4/results-transport23-20260908.md:7-15`;
  `R/buffer-survey-20261111/notes.txt:148-149`).

**(c) Two hand-written tool-level buffers in a device-memory array (map type 1503).** They are BPF
program code, not runtime support.
- `workloads/llama.cpp/observability_overhead/revision-rq4/onevalue-array-candidate/onevalue-array.bpf.c`:
  one map value holds everything (`max_entries 1`, `:15-20`); lane 0 only (`:41-42`); the slot is the
  **logical** warp coordinate `block_x * warps_per_block + (linear_thread >> 5)` (`:43-44`); reservation
  and commit are plain loads and stores, `slot = *counter;` ... `*counter = slot + 1;` (`:57-58, :70`);
  drops are plain increments on one shared word each, `value->total_out_of_range += 1;` (`:54`) and
  `value->total_overflow += 1;` (`:60`). Sizes are constants fitted to one launch geometry:
  `ONEVALUE_ARRAY_MAX_WARPS 16384ULL`, `ONEVALUE_ARRAY_MAX_EVENTS_PER_WARP 44ULL`
  (`onevalue_array_value.h:18-19`), 23,199,768 B (`:43-44`); its README: "Frozen capacity: 16384 warps x
  44 launches = 720896 events, matching the existing Table 1 pp512 geometry" (`README.md:24-27`) and
  "the whole result comes back as one host lookup of the single value" (`README.md:5-7`).
- `.../revision-rq4/full-record-device-buffer/full-record-device-buffer.bpf.c`: 32 banks x 16,384 thread
  slots x 256 records x 80 B (`full_record_device_buffer_value.h:42-45`, about 10 GiB, `:8-9`); slot =
  launch-linear thread id (`.bpf.c:67-73`); same plain counter (`:92-95, :139`) and plain
  `total_overflow += 1` / `total_out_of_range += 1` (`:82, :94`).
- [inferred] The per-slot counter is safe only because each slot has exactly one logical writer and
  launches of that kernel do not overlap; the shared `total_overflow` / `total_out_of_range` words are
  incremented without atomics by any number of lanes at once, so under concurrency their values are
  lower bounds, not exact counts. In the measured runs both were 0 ("0 overflow and 0 out-of-range",
  `R/buffer-survey-20261111/notes.txt:138`), so this was never exercised.
- Nothing drains during the run: the array is read once after the client exits (10.4-10.6 ms for
  22 MiB, 1.49 s for 10.7 GB; `R/buffer-survey-20261111/notes.txt:142, 150`). Capacity was tuned by
  hand, and a mis-set run lost data ("a pp32 preflight dropped 450,560 events out of range",
  `R/overlap-survey-20261113/README.md:33`).

### 9.2 Paper

- arXiv v2 (`GXP/arxiv/v2.txt:625`): "Map shards are placed according to access patterns: cold global
  state resides in host DRAM and is periodically refreshed from GPU-side snapshots; frequently accessed
  state resides in GPU global memory and is asynchronously flushed to host; hot per-warp or per-SM data
  is cached in GPU shared memory for low latency. ... A runtime daemon asynchronously flushes GPU-local
  shards to host-visible canonical map instances ... Shard updates occur strictly at warp granularity
  through warp-leader threads without GPU atomic operations."
- Camera-ready source (`GXP/paper-cr/tex/implementation.tex:73-77`) and revision source
  (`GXP/paper-main/tex-revision/implementation.tex:79-83`) say the same; the revision adds one sentence
  about records: "Maps can hold individual records for host or GPU access and counters that merge
  across shards through associative operations such as addition."
  (`GXP/paper-main/tex-revision/design.tex:239`). Warp-leader selection is described as
  `__ffs(__activemask())` with ballot and shuffle (`GXP/paper-cr/tex/implementation.tex:63`).
- The evaluation names the tool only: "kernel-ret-snoop (153 LOC) records GPU kernel return
  timestamps" and reports 5.57% for it on the RTX 5090 (`GXP/paper-main/tex-revision/eval.tex:498-506`):
  that number is the hand-written per-warp array of 9.1(c) (`R/buffer-survey-20261111/notes.txt:139`),
  not a ring.
- None of the paper texts on disk describes a record ring: the strings "ring buffer" / "ringbuf" do not
  occur in `GXP/arxiv/v1.txt`, `main.txt`, `v2.txt`, `v2pdf.txt`, nor in any `.tex` file under
  `GXP/paper-cr` and `GXP/paper-main/tex-revision` (case-insensitive grep, 2026-11-29); there is no
  reservation protocol, capacity, behaviour when full, drop count or ordering promise for records.
  The GPU ring buffer appears only as a bar of a figure: "The paper shows the per-thread array and
  the GPU ringbuf only as two bars of Fig. 12(a)" (`R/overlap-survey-20261113/README.md:38`). The
  ASPLOS '27 camera-ready PDF itself was not opened; `paper-cr` is its source tree.

### 9.3 Difference in one paragraph

The paper describes shards per warp / per SM, flushed by a daemon at kernel completion, updated by a
warp leader without atomics. The repository's own audit says of the device-side figure that "The
retained data are not sufficient to call either panel a reproduction" and that it "has no pinned
warp-aggregation implementation" (`GX/microbench/fig15-device/legacy-evidence-audit.md:9-10`), and the
earlier survey found "per-warp / per-SM shards in prose only, no sizes, not evaluated"
(`R/overlap-survey-20261113/README.md:35`). For records specifically the repository has: the grid-sized
per-thread ring of bpftime (with better accounting and a seqlock-like publication word only on an
unmerged bpftime branch), and two tool-level arrays indexed by logical coordinates of one known launch,
read once at the end. It has no buffer bounded by hardware, no reservation that is correct with more
than one writer per slot, no exact drop count under concurrency, and no delivery during the run other
than the per-thread ring's poll.

## 10. Nearer GPU neighbours (from the 11-11 survey, not re-read today)

Source for this whole section: `R/buffer-survey-20261111/workflow-results.json` (the `design` fields;
flattened in `notes.txt` at the lines given). These were verified by that survey's checker pass, not by
me.

- **compute-sanitizer MemoryTracker sample** (`notes.txt:59-62`): per-launch buffer of 1,024 x 32-B
  entries; "The device callback reserves with a single atomicAdd(&currentEntry,1). If old >= maxEntry
  it returns SUCCESS and silently drops the record, but currentEntry keeps counting, so drops =
  currentEntry - maxEntry can be recovered. The host copies min(currentEntry,maxEntry) records at
  stream or context sync. There is no mid-kernel flush and no blocking."
- **GVProf** (SC'20, `notes.txt:63-68`): one queue per stream, 72 MB; "The first active lane reserves a
  slot for the warp and broadcasts it with a shuffle, all lanes write, then the leader marks the slot
  filled. When full it BLOCKS: the kernel is paused while a priority stream copies all records to the
  CPU". Whole-run overhead without sampling: median 31x.
- **BARRACUDA** (PLDI'17, `notes.txt:121-125`): "Lock-free ring queues of fixed-size records with a
  write head, commit index and read head ... A leader lane reserves the slot, all lanes fill their
  addresses, and the leader commits with system-level fences. When the queue is full, the leader WAITS
  for the CPU"; "about 1.1-1.5 queues per SM found optimal".
- **WarpGuard** (arXiv 2607.13640, on a Jetson Orin Nano, `notes.txt:116-120`): "only the lowest active
  lane writes (warp_key, addr_id) to its SM's ring buffer. The buffer is in pinned, mapped host memory
  ... When a ring fills, the warp flushes it to the CPU-side prover and waits on a doorbell"; "Per-SM
  sharding 'turned out to be a key improvement to reduce synchronization overhead'"; no ring cost, size
  sweep or drop count reported; two models fell to 0.22 and 0.32 QPS "because the CPU drain thread
  cannot forward ring-buffer records fast enough".
- **hip-analyzer** (AMD MI210, thesis, `notes.txt:87-95`): four schemes on one instrumentation; "one
  atomic reserves a fixed-size sub-buffer, then the wavefront writes events with a register-held
  offset"; mean / median kernel slowdown: one global atomic buffer 3.73x / 1.96x, per-CU atomic buffers
  2.47x / 1.60x, global chunk allocator 1.79x / 1.33x, per-CU chunk allocator 1.77x / 1.32x; 4 KiB
  chunks are where the benefit levels off; "When full, the buffer behaves as a flight recorder and
  overwrites old events. The host detects overwrites from the index delta at kernel end"; "A blocking
  mode is called impossible without deadlock or a costly host call". The thesis is unpublished work;
  re-check before citing (`RESEARCH_DIRECTIONS.md` on `origin/main`, lines 98-99).
- **KPerfIR / Proton** (`notes.txt:111-115`): per-warp-group slice of a shared-memory buffer, offsets
  fixed at compile time, circular (overwrite oldest) by default, copied to global memory at kernel end.
- **Neutrino** (OSDI'25, `notes.txt:2-10`): per-launch arrays sized from the grid, copied back after each
  launch; an overflowing SAVE is not bounds-checked.

## 11. What transfers to a GPU, and what does not

All of this section is [inferred] from the sources above and the brief's established facts
(`BRIEF.md` sections 3 and 4); none of it was measured here.

### 11.1 Does not transfer

1. **Exclusivity by position (per-CPU buffers with preemption off).** perf, ftrace and LTTng's default
   mode get single-writer buffers from `preempt_disable()` and use CPU-local operations
   (`K/kernel/events/ring_buffer.c:40, 222`; `K/kernel/trace/ring_buffer.c:3808, 3604`; LTTng
   `config.h:80-83`). Their commit logic depends on writers nesting like a stack
   (`ring-buffer-design.rst:80-84`; `ring_buffer.c:28-35`). A GPU has no documented exclusive position
   (the brief: `%smid`/`%warpid` uniqueness and stability are not documented) and its writers are truly
   concurrent: 32 lanes of a warp run the same instruction, and other warps of the same SM interleave.
   "Outermost writer publishes" has no meaning there. What does carry over from this family is LTTng's
   other configuration: buffers allocated per position, **synchronized globally** with real atomics,
   where the position only makes writers "statistically stay on the local buffers" (`config.h:85-87`).
2. **A lock around reservation.** The BPF ring buffer serializes reservations with a spinlock and, where
   it cannot wait (NMI), fails the reservation (`K/kernel/bpf/ringbuf.c:421-426`). A GPU writer can
   never wait safely: a lane holding the lock can stand still for milliseconds, and it cannot be made
   non-preemptible. The no-wait form is a try-lock with a drop, which is today's 1527 busy word and
   costs 19.1% / 48.0% of two streams' records (`BRIEF.md` A5).
3. **In-order publication.** The BPF ring buffer's consumer stops at the first busy record
   (`L/ringbuf.c:251-253`); DPDK's producer waits for its predecessor before moving the tail
   (`rte_ring_c11_pvt.h:20-28`) and DPDK documents that this must not be combined with preemption
   (`env_abstraction_layer.rst:820-835`); Vyukov's dequeue stops at an unwritten cell. Each lets one
   stalled writer hold back everything reserved after it. With stalls of about 2.5 ms that nobody can
   prevent, any design in which the reader's progress depends on a single position advancing in
   reservation order makes the reader wait on a stalled writer, which the brief forbids. DPDK's own
   remedies (relaxed tail sync, two 64-bit CAS per operation; or full serialization) trade this for
   more atomics or for one writer at a time (`ring_lib.rst:384-411`).
4. **Blocking when full.** NVBit, GVProf, BARRACUDA and WarpGuard all make writers wait for the host.
   That needs a drain inside a launch, which the brief rules out as a promise (same-context stream
   priority never preempted a running kernel; NVBit's device-memory variant needs a device synchronize
   after every launch to avoid a deadlock, `mem_trace.cu:51-60, 304-316`), and it ties the
   application's speed to the consumer's (A2, A3, A7). WarpGuard's 0.22-0.32 QPS on this board model is
   that effect.
5. **Wakeups.** `irq_work` and epoll have no GPU counterpart; a GPU thread cannot wake a CPU thread. The
   transferable forms are polling a word (NVBit's doorbell, busy-polled) and LTTng's timer mode ("uses
   per-cpu timers to poll the buffers ... Mainly useful for tracers which don't want to call into the
   wakeup code on the tracing path", `config.h:99-102`). The BPF ring buffer's self-pacing rule (wake
   only if the consumer has caught up) reads the consumer position on every commit
   (`K/kernel/bpf/ringbuf.c:506-512`), which is exactly the cross-domain read a GPU writer cannot do
   cheaply.
6. **A ring freed record by record by a reader in another address space.** BPF ringbuf, perf and DPDK
   writers read the consumer's position on every reservation (`ringbuf.c:419`; `ring_buffer.c:198`;
   `rte_ring_c11_pvt.h:76-77`), and the consumer reads producer memory directly through a mapping. Here
   the reservation words must be in device memory (`BRIEF.md` section 4: atomics in registered memory
   serialize at 82-106 ns), the CPU cannot see them without a copy, and a CPU read of memory that
   running kernels write rests on an undocumented assumption (`BRIEF.md` section 3). A consumer position
   could only come from a GPU-side reader (a delivery kernel) publishing it with a gpu-scope atomic. The
   designs whose unit of hand-over is a **whole buffer** (LTTng sub-buffers, ftrace's reader-page swap,
   CUPTI's buffer pool, NVBit's rounds) do not need a per-record consumer position at all.
7. **Variable-length records chained by length headers.** BPF ringbuf and perf readers find record n+1
   from record n's length. That is sound only because publication is in order (item 3). With unordered
   commits and a reader that must not wait, a reader cannot step over a reserved, unwritten record
   unless its length is already there and trusted. Fixed slots let a reader judge every slot by itself.
   NVBit keeps variable sizes only because its reader takes nothing until the whole prefix is committed,
   i.e. because it blocks.
8. **The double mapping** that makes wrapped records contiguous (`K/kernel/bpf/ringbuf.c:101-117`) needs
   control over virtual mappings, which device memory does not offer; fixed slots avoid the problem.
9. **Scale.** The CPU designs were measured with tens of producers (BPF ringbuf: one shared ring falls
   from 10.9 M/s with 1 producer to about 2 M/s with 20-52, `notes.txt:185`). The Orin has 12,288 lane
   slots; a single shared reservation word is the configuration every GPU study that compared found
   worst (hip-analyzer: 3.73x mean for one global atomic against 2.47x per CU and 1.79x with chunks;
   BARRACUDA: "orders of magnitude better throughput" with multiple queues, about 1.1-1.5 per SM).

### 11.2 Worth borrowing for a per-lane reservation with counted drops

1. **Reserve with one fetch-add and no retry** (NVBit `head.fetch_add`, `channel.hpp:133-135`;
   MemoryTracker's `atomicAdd(&currentEntry,1)`; ftrace's `local_add_return`,
   `ring_buffer.c:3604`). It is wait-free per lane, fits a helper (no tool-written CAS, no loop), and
   under 32 lanes hitting one word it costs 32 serialized adds instead of up to 32 rounds of failed
   compare-and-swaps. The CAS-based reservations (perf, LTTng, DPDK, Vyukov) avoid burning positions on
   failure but need a retry loop whose length grows with the number of simultaneous writers.
2. **Let the burned positions be the drop counter** (MemoryTracker: "drops = currentEntry - maxEntry can
   be recovered"; the same rule in `R/dir1-design-space-20261115/README.md:108`, "Drops per slot are
   exactly `cursor - K`"). The reservation word then gives both numbers exactly, written = min(cursor,
   capacity) and full-drops = max(0, cursor - capacity), with one atomic on the success path and the
   same one atomic on the drop path, and with no separate counter that could be lost (compare gpu_ext's
   plain `total_overflow += 1`, 9.1(c)). The price: a dropped attempt still costs one atomic, the word
   must be wide enough never to wrap between two deliveries, and "reserved" must be clamped by the
   reader. NVBit shows the other use of the same overshoot: a head above the capacity is the "sealed"
   state (`channel.hpp:91-94`).
3. **Commit by a sum, not by a flag chain** (LTTng `v_add(slot_size, &cc_hot->cc)`,
   `frontend_api.h:260`; NVBit `tail.fetch_add`, `channel.hpp:157-159`). The reader's whole test for "this
   buffer is complete" is one comparison, committed == min(reserved, capacity); commits may arrive in
   any order; and a stalled writer delays only the buffer it is in. The alternative that keeps partial
   delivery is a **per-slot commit word that doubles as a lap or round stamp** (Vyukov's cell sequence;
   the BPF ring buffer's busy bit; gpu_ext's "odd = an in-progress producer, skipped by the drain"):
   one extra plain store per record, in the slot itself, and the reader can deliver the committed slots
   of an incomplete buffer and skip the others without waiting. The two can be combined (a sum for the
   fast "complete" test, a per-slot stamp for the forced end-of-run delivery).
4. **Switch buffers and hand them over whole** (LTTng sub-buffers and switch timer; ftrace's spare
   reader page, `ring-buffer-design.rst:120-126`; CUPTI's request/complete callbacks; NVBit's rounds).
   Writers and the reader then never touch the same memory at the same time, which is the property the
   brief's documented routes need ("a copy ordered after the writer's completion", or a GPU-side reader
   with gpu-scope atomics). **How a buffer is retired matters.** If "which buffer is active" is one
   word and the reservation cursor another, a lane can stand still for milliseconds between reading
   the first and adding to the second; the reader's "complete" test can then pass before that late
   reservation lands in a buffer already retired, copied or recycled, which would be a silent loss.
   Both sources close this window by making *select* and *reserve* one atomic step on one word:
   - LTTng: the sub-buffer is not selected separately; it is the high part of the same `offset` word
     that the reservation compare-and-swaps (`*o_begin = v_read(config, &buf->offset)`,
     `subbuf_offset(*o_begin, chan)` / `subbuf_index(...)`, then `v_cmpxchg(config,
     &ctx->priv.buf->offset, o_old, o_end)`; `frontend_api.h:80, 92-107, 165-171`).
   - NVBit: the flusher retires the round by pushing the reservation word itself past the capacity
     ("Seal the round. No later producer may join this round after this.", CAS of `head` to
     `buff_size + 1`, `channel.hpp:184-193`; an overflowing `fetch_add` seals the same way,
     `:137-151`), and the word is reset only while every writer is spinning on it (`:230-232`).
   Consequence: retire a buffer by **sealing its cursor** (an atomic that leaves the cursor above the
   capacity, so every later fetch-add on it overshoots and is a counted drop or a redirect to the new
   buffer), never by a plain-store reset under live writers; a reset is safe only once no writer can
   still hold the old cursor's address, which on a GPU means after the writers' kernels have completed.
   Overshoot after a seal then needs its own drop reason ("retired"), separate from "full", or the
   writer re-reads the active buffer once and retries there (bounded to one retry). The reader's rule for a retired buffer that still has an uncommitted reservation is
   LTTng's: do not take it now (`-EAGAIN`, `ring_buffer_frontend.c:1349-1358, 1397-1398`), never wait;
   and the writers' rule when the buffer they would move into is still unfinished is also LTTng's: drop
   and count under its own reason (`records_lost_wrap`, `:2105-2113`).
5. **Delivery triggers from LTTng and CUPTI**: a switch timer for low rates ("periodically in case of a
   low event throughput"), a regular flush "at a regular interval in a separate thread" that returns
   only complete buffers, and a forced flush at the end that returns incomplete buffers marked as such
   (`cupti_activity.h:11066-11075`), after the client has synchronized ("It is the client's
   responsibility to issue necessary CUDA synchronization calls", `:11062-11064`). This is the same
   split as the brief's A9: delivery inside the application's synchronize is complete, the exit path is
   best effort.
6. **Drop reasons as separate counters** (LTTng: full / wrap / too big, `frontend_types.h:144-146`;
   ftrace: overrun / commit_overrun / dropped_events, `ring_buffer.c:471-473`; the bpftime revision
   branch: oob / full / bad_size / other, 9.1(b)).
7. **A loss channel the consumer already understands.** Three precedents:
   - in band, in the same buffer, as a typed record carrying a count (`PERF_RECORD_LOST` →
     `lost_cb(ctx, cpu, cnt)`, section 2);
   - in the header of each delivered buffer as cumulative counts (LTTng's saved counts; ftrace's
     `RB_MISSED_EVENTS` + count in the page, `ring_buffer.c:5836-5847`), from which the reader takes
     differences and which survive a lost buffer;
   - a query (CUPTI `cuptiActivityGetNumDroppedRecords`, reset on read).
   The BPF ring buffer offers none of these (section 1), so a design that wants `ring_buffer__poll`
   semantics must add its own channel, while helper 25's native contract (`perf_buffer`) already has a
   per-buffer lost callback and promises order only within a buffer. Per-shard buffers plus per-shard
   lost counts have the same *shape* as `perf_buffer`'s `(cpu, data)` / `(cpu, lost)` callbacks, with a
   shard index in the place of the CPU number, but the mapping is not one to one in a stock consumer:
   `perf_buffer__new` opens one buffer per possible CPU (`pb->cpu_cnt = libbpf_num_possible_cpus()`,
   capped by the map's `max_entries`; `L/libbpf.c:13884-13894`), each with its own
   `perf_event_open`, mmap and epoll entry (`:13915-13957`), and this board has 6 CPUs (`nproc`). An
   unmodified tool therefore expects at most 6 buffers, not 8, 384 or 12,288. Only the raw API lets a
   consumer name its own list (`cpu_cnt`, `cpus[]`, `map_keys[]`, `:13816, :13919-13920`). So a
   `perf_buffer` view forces one of: fold the shards into at most CPU-count consumer-visible buffers on
   the delivery side (the `cpu` argument then stops meaning "shard"), or have the tool's loader use
   the raw API or a bpftime-specific poll. Which of these bpftime's syscall server can serve was not
   traced (section 12). Today's helper also returns positive codes 1/2/3
   (`R/rec-current-20261128/survey/reader_aad0e7.md`, "Return codes are positive"), where the kernel
   contract is "0 on success, or a negative error" (`bpf.h:2306-2307`).
8. **Shards as a statistical spread** (LTTng `ALLOC_PER_CPU` + `SYNC_GLOBAL`; hip-analyzer's per-CU
   buffers chosen by a hardware id register; BARRACUDA's and WarpGuard's per-SM queues; GT-Pin's
   power-of-two thread buckets "to minimize contention", `notes.txt:45-52`). All use the position to cut
   contention and none relies on it for correctness except through atomics.
9. **Order promise.** The CPU world has exactly two: total reservation order in one shared ring (BPF
   ringbuf), or per-buffer order with either the buffer id handed to the consumer (perf) or timestamps
   merged by the reader (ftrace, LTTng). The second is the only one a sharded design can give. Because
   ids may change mid-kernel (`BRIEF.md` section 3), "per buffer" cannot be strengthened to "per thread"
   unless records carry their own sequence; tools that want time order already carry `globaltimer`
   (kernelretsnoop).
10. **Burst reservation** (DPDK moves head by n; hip-analyzer reserves a 4 KiB chunk per wavefront;
    GVProf and BARRACUDA reserve one slot per warp). On the per-lane baseline this is a later stage:
    entry and exit probes give a thread one or two records per launch
    (`RESEARCH_DIRECTIONS.md` on `origin/main`, line 179), so a per-thread chunk saves nothing there, and
    a per-warp claim needs the constructed-mask path the brief keeps out of the baseline.

### 11.3 What a hardware-bounded GPU record ring would add over gpu_ext and NVBit

Bounded by what was read (sections 7, 9, 10); a claim of novelty needs the usual literature check.

Against **gpu_ext**: its repository has no record buffer whose size comes from the hardware or a
budget; its ring is bpftime's grid-indexed one, and its two cheap buffers are tool code fitted to one
launch geometry, correct only with one writer per slot, counted with non-atomic words, and read once
after the run. Its paper describes shard placement and a flushing daemon for counters and never
specifies a record stream (9.2). So against gpu_ext everything on this list is new: (i) storage
independent of the grid; (ii) a reservation that is correct with any number of writers per shard and
is argued from the documented PTX memory model; (iii) exact, reason-split drop counts that the reader
sees; (iv) delivery during the run with a stated budget; (v) a stated order promise; (vi) the same
`bpf_perf_event_output` call in the tool, with the buffer provided by the runtime, not hand-written
in each tool.

Against **NVBit**: the channel already has the fetch-add reservation and the sum commit. What it does
not have: (i) more than one shard (one channel per context, one pair of words for every writer);
(ii) a non-blocking path, so its cost is the consumer's speed and a stalled writer stalls all; (iii) any
drop accounting (its only loss, an oversize packet, is silent); (iv) a bound related to the hardware
(a 1 MiB constant chosen by the tool); (v) a reader that stays inside documented behaviour when the
payload is in device memory (it copies while the writing kernel spins, and documents a deadlock);
(vi) an eBPF map interface or any standard consumer contract.

What limits the claim are the neighbours of section 10: WarpGuard already has per-SM rings on an Orin
Nano (in mapped host memory, lowest-active-lane writers, blocking); hip-analyzer already has per-CU
buffers with a chunk allocator and flight-recorder overwrite (AMD, read at kernel boundaries only);
MemoryTracker already recovers its drop count from an overshooting fetch-add (per-launch buffer, no
delivery during a kernel); BARRACUDA already has multiple queues with a commit index (blocking). I
found none that combines hardware-bounded shards, never blocking, exact counted drops by reason visible
to the reader, delivery decoupled from both the grid and the consumer, and a standard eBPF consumer
contract; and none that reports the buffer's own cost on an integrated GPU
(`RESEARCH_DIRECTIONS.md` on `origin/main`, lines 108-109: "The 11-11 survey found no buffer
measurements on an integrated GPU.").

## 12. Gaps, and how the web sources were obtained

**Not found or not read.**
- Vyukov's page: the live site served unrelated content; only the 2021-01-24 archive copy was read. The
  attached `mpmc_queue.cc` was not fetched.
- LTTng: the client code that writes the lost-record counts into the packet header
  (`lttng-ring-buffer-client.h`) was not read; that the counts are saved with the trace is from the
  documentation and from `ring_buffer_frontend.c:1855-1861` only. LTTng-UST's blocking-timeout code was
  not read.
- perf's overwrite/backward mode: only its existence was read (`ring_buffer.c:199, 321-324`), not the
  reader protocol for it.
- NVBit: how `cuda::atomic_ref<..., thread_scope_device>` lowers to PTX was not checked (libcu++ is not
  part of the tarball). No published throughput or stall numbers exist for the channel.
- GVProf, BARRACUDA, WarpGuard, hip-analyzer, KPerfIR/Proton, Neutrino, MemoryTracker: quoted from the
  11-11 survey's structured results, not opened again today.
- gpu_ext: the clone is blobless (4,883 blobs local); only local blobs were read, and the authors'
  private trees are unknown. In bpftime commit 886b4ca3 the transport-3 device body
  (`default_trampoline.cu:493-578`) was not read line by line, only transport 2 (`:581-634`) and the
  header and counters.
- No source of any kind gives the cost of a per-lane fetch-add reservation with drops under thousands
  of concurrent writers on an integrated GPU, nor of a switch-and-deliver scheme driven by synchronize
  calls and a timer. That combination is unmeasured everywhere I looked (and locally, `BRIEF.md`
  section 7).
- Whether a `perf_buffer`-shaped consumer view can be offered through bpftime's syscall server (what its
  mocked `perf_event_open` / `mmap` / epoll path would need) was not traced here; the 11-15 survey only
  notes that "epoll covers ordinary RINGBUF and software perf events, not 1527"
  (`R/dir1-design-space-20261115/README.md:78`).

**Procedure note (files created outside the report).** Web sources were downloaded with `curl` (generic
user agent, no project information in any request) into new, empty directories under `S`:
`S/dl-dpdk/`, `S/dl-lttng/`, `S/dl-vyukov/`, `S/dl-nvbit/` (the NVBit tarball; four files extracted,
nothing executed). Also in `S`: `local_blobs.txt` and `tree.txt` (the list of locally present gpu_ext
blobs), `tramp_886b4ca.cu` (`git show 886b4ca:attach/nv_attach_impl/trampoline/default_trampoline.cu`),
and two helper scripts in `S/scripts/` (HTML to text; reading the 11-11 survey's JSON), run with
`python3 -I`. `S` is shared with other readers and is not durable (a copy of `RESEARCH_DIRECTIONS.md`
I had placed there was gone before I finished), so every quote above also names its URL or its git
object; re-fetch from those, do not rely on `S`. No file other than this report was written outside
`S`, and the directory `proto/recdesign/facts/` was created to hold it.
