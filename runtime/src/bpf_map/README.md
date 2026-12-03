# bpf maps source

- shared: maps between kernel and userspace
- userspace: maps runs only in userspace

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### Software Perf Event Output

A sample that does not fit in its producer shard is dropped the kernel way:
`bpf_perf_event_output` returns `-ENOSPC`, and the shard counts the drop.
The count is reported by a 24-byte `PERF_RECORD_LOST` (no `sample_id`)
published atomically with the next sample that fits, never on its own and
never silently discarded. Output without a mapped ring also returns `-ENOSPC`
(the kernel's behavior); it is not counted as lost. A pending count is lost
with its shard only when the shard is reclaimed (dead thread or consumer
remap), as kernel counts are lost with their ring.

Consumers in `bpftime_epoll_wait` sleep on the shared futex word
`bpftime_perf_wakeup_state`: register in `waiters`, fence, re-check, then
`FUTEX_WAIT`, up to the caller's timeout and at most 100 ms (libbpf's tools
poll with 100 ms). What no producer wakes for is found then: ring buffer
records submitted with `BPF_RB_NO_WAKEUP`, perf events made without wakeup
settings below the watermark, and a dead producer's reservation (recovered
up to 100 ms later). Until 11-06 the timeout was 1 ms, and an idle tool
scanned every ring and shard a thousand times a second (2-7 ms of CPU a
second; with 493 shards and their sweeps 36% of a core;
`uprobe/more-dims-20261106`, n5-footprint). Test "An idle consumer sleeps
through the caller's timeout" (572 drains in 300 ms at 1 ms, under 10 now). A producer asks for a wakeup as the
kernel decides from the consumer's `perf_event_attr` (`watermark`,
`wakeup_events` / `wakeup_watermark`, passed from `perf_event_open` into the
event: `software_perf_event_wakeup`): when a sample was dropped or its shard
is past the watermark right after publishing (measured from the tail read
before publishing; `wakeup_watermark` bytes with `watermark` set, else half
the shard), and without `watermark` every `wakeup_events` samples, counted
per shard. libbpf's perf_buffer asks for every sample (`wakeup_events =
sample_period = 1`). From db3d475f to 11-06 only the half-shard rule
existed (waking on every sample had cost ssl-nginx 8-9% of its requests per
second), and libbpf's tools got their samples by the 1 ms timeout: 0.5 ms
late on average (gethostlatency 540-572 us against bpf's 19-44,
`uprobe/output-dims-20261106`, findings 6 and 15). An event made without
the settings (`bpftime_add_software_perf_event`) keeps the half-shard rule
only. Tests "Software perf event wakes as the consumer's attr asks", "Small
output wakes a consumer that asks for every sample" (both fail with the
settings ignored).

Waking the consumer for every sample costs the traced process a
`FUTEX_WAKE` system call per sample (the kernel raises an irq_work
instead): ssl-nginx under sslsniff lost 10% of its requests per second,
`futex_wake` alone 4.7% of nginx's time (`uprobe/improve-20261106`, item 3).
So for a while after it found records (`BPFTIME_CONSUMER_NAP_WINDOW_US`,
2 ms) the consumer naps (`BPFTIME_CONSUMER_NAP_US`, 100 us, a futex wait
with that timeout) registered in `nappers`, not `waiters`: a perf producer
wakes a napping consumer only past the watermark or on a drop (`urgent`), so
under a steady stream it makes no system call and the nap bounds the delay;
ring buffer records wake it by bpf's rule as a waiting one (woken only at
half a ring, a shared ring lost records in bursts: 8,240-byte records on 4
threads, 89%). Idle longer than the window, the consumer sleeps until woken,
so the first record of a burst wakes it at once. Measured (checks on):
ssl-nginx 12,673 req/s against 11,505 waking for every sample and 12,854
waking at half a shard (kernel 12,150), sslsniff 10% of a core (21%, 5%;
kernel 12%); gethostlatency's lines p50 90 us, p99 170 us (every sample:
21 / 47-150 us; half a shard: 540 / 1,070 us; kernel 19 / 44-79 us).
`BPFTIME_CONSUMER_NAP_US=0` turns the naps off (every sample wakes the
consumer, as the kernel). Opt-in `BPFTIME_CONSUMER_POLL_US`: poll that long
after records instead (unregistered, `sched_yield` between polls): the
latency was below the kernel's (p50 13 us) with the throughput of the naps,
but the consumer kept a core busy (100% under ssl-nginx); polling without
yielding the CPU delayed the traced processes sharing it (gethostlatency p99
1 ms in 2 of 3 runs). Tests "Napping consumers are woken only when a buffer
fills" (mutations: perf output ignoring `nappers`, ring buffers ignoring
them, no nap). Asking for a wakeup on every sample costs every output the
fence and the `waiters` load (perf 8 B on one thread 538 -> 597 ns, kernel
2,759); on aarch64 the store-release that publishes the record already orders a
following load-acquire, so the fence could be dropped there (not done; x86
needs it). The producer fences and issues `FUTEX_WAKE`
only when `waiters` is non-zero; keep both fences, or a wakeup can be missed
until the timeout. `bpftime_epoll_wait` leaves signals to the
kernel, as bpf's epoll_wait does: it neither blocks nor collects any, and a
handler that runs in the polling thread during the sleep or the nap ends the
futex wait (with a timeout it ends with EINTR even under SA_RESTART), so the
call returns -1 with EINTR; with no wakeup object it sleeps with nanosleep, the
same way. A handler that runs while the thread scans waits for the next timeout,
as with bpf for a signal just before epoll_wait. Do not block signals there: it
used to block SIGINT/SIGTERM and take a pending one with `sigtimedwait`, calling
the handler itself, which took a process-directed SIGINT meant for another
thread (outattach's main thread stayed in `pause()`, the tool never exited;
`uprobe/improve-20261106`, investigations), did nothing for `SIG_DFL` and called
`SIG_IGN` as a function (SIGBUS); test "A consumer leaves signals to the threads
they are meant for". Ring buffer records follow bpf's rule (`bpf_ringbuf_commit`): a
consumer is woken when it has caught up with the record (it may be asleep), or
with `BPF_RB_FORCE_WAKEUP`, never with `BPF_RB_NO_WAKEUP`; discards too, since
the consumer must pass them. The data area is mapped once (bpf maps it twice),
so a record that would cross the end goes to offset 0 behind a padding record
(a discard filling the end), published with it; a consumer standing at that
padding has caught up too (`consumer_at` reads the header it stands at: a
discard ending exactly at the end, before a record at 0). Comparing with the
record alone woke nobody at a wrap, and the consumer slept to its timeout
while the ring filled: 4 KB records in bursts of 100 on 4 threads delivered
60% (bpf 99%), variable sizes 71-96%, and opensnoop's 8,248-byte records pad
every 31 (`uprobe/output-dims-20261106`, finding 5). Test "A record behind the
end padding wakes a consumer at the padding" (fails without the padding case).
After publishing, the producer fences and loads
`waiters` (acquire), and only with a consumer waiting reads `consumer_pos`
(`notify_ringbuf_consumers`): a running consumer writes that line for every
record, and reading it on every submit (with a second fence) made single-thread
ringbuf output 9.7% slower (639 -> 701 ns per call; the futex wakes, 964 in a
6 s run, cost nothing measurable). As it is: 640 -> 683 ns per call on one
thread (+6.7%; fencing and loading `waiters` without ever waking, 657: the rest
is the consumer draining as records come instead of in 1 ms batches), and
faster on six (6,617-6,770 -> 6,294-6,361); results
`reviews-20261105/fixes/output-ab`. Every change of `waiters` is a
read-modify-write, so a load that sees a registration also sees the position
the consumer stored before it. Nothing more is read before the publishing
exchange (see the submit's note on owner-slot loads). Before, ring buffers were found
by the 1 ms timeout only: a burst larger than the ring within it lost the rest
at reserve (opensnoop: 8,240-byte records, 31 per 256 KiB ring, 48% of the
opens delivered in bursts of 100 against bpf's 99.8%;
`uprobe/opensnoop-loss-20261105`). Test: "Ring buffer records wake a consumer
that caught up" (fails with the notify removed). Segments without the wakeup
object (older servers) fall back to polling.

A producer finds its shard by (pid, tid) on every sample. Both are cached per
thread (getpid and gettid are system calls); the atfork child handler clears
the cache, and the shard match still compares pid and tid. Keep both, or a
fork child would write into its parent's shard. The cache
(`producer_identity.cpp`) also serves `bpf_get_current_pid_tgid` and ringbuf
reservations.

A vfork or posix_spawn child (CLONE_VM without CLONE_SETTLS) shares its parent
thread's memory and TLS, and no fork handler runs for it: it reported its
parent thread's ids, or filled an empty cache with its own, which the parent
then kept (its perf shard keyed to the dead child was reclaimed while it wrote
to it). On aarch64 the syscall-trace hook calls `note_clone_syscall` before
clone and clone3 take the direct path (the direct path restores every
register from the frame, so the call is invisible to the child); for such a
clone it bumps the agent's exported `bpftime_identity_epoch` (found with
dlsym after loading). It also bumps for any clone without `CLONE_THREAD`: a
raw `clone(SIGCHLD)` or glibc's `clone()` runs no fork handler, and its child
kept the forking thread's ids (its perf output went to that thread's shard,
and once that thread exited the tool recovered the child's live ringbuf
reservation as a dead thread's); glibc's fork bumps too (one re-read per
thread). The hook makes no system call there: clone3's flags are read
directly when `clone_args` lies 8-byte aligned within the 1 KiB above the
application's sp (the caller's frame, where glibc keeps it; live, mapped
stack), and anywhere else the epoch is bumped (a bad pointer stays the
kernel's EFAULT). It used `getpid` and `process_vm_readv`, which an
application's seccomp filter sees: a filter killing on `process_vm_readv`
killed the process at `pthread_create`, one denying it (Docker's default
profile) lost the bump (test "the clone hook makes no system call an
application may forbid"). A cached identity older than the epoch
is read again, and cached only if its pid is the process's (`process_pid`,
refreshed in fork children only, so in a vfork child still the parent's):
the child gets its own ids uncached (a raw-clone child: on every call),
the parent refreshes once. The fast
path is inline (`producer_identity.hpp`) on one `__thread` struct: in the
dlmopen-ed agent each TLS variable needs a descriptor call, and three
separate `thread_local`s in another file cost 8 ns per
`bpf_get_current_pid_tgid` (results `reviews-20261031/refixes/output-ab`).
Costs: about 4.5 ns per identity read on the Jetson (the epoch load and
compare). Not covered: uprobe (Frida) mode and x86, which have no
such marker; a vfork or raw-clone child there still uses its parent
thread's identity.
Tests: "bpf_get_current_pid_tgid in a vfork child and its parent after it"
(runtime, the bump by hand), "clones that share the thread's TLS bump the
identity epoch" (transformer).

Idle shards of dead threads are reclaimed by probing (pid, tid) with tgkill,
at most every 100 ms per event (`last_reclaim_ns`), and at most every 10 ms
when a new producer finds shared memory full. From 64 shards on, every drain
and every new producer swept them all: an idle tool with 493 shards made about
a million tgkill calls a second, 36% of a core (`uprobe/more-dims-20261106`,
n5-footprint; test "Software perf event looks for dead threads' shards at most
every 100 ms", "Software perf event output reclaims dead threads' shards when
memory runs out"). Each shard records its producer's pid namespace (inode of `/proc/self/ns/pid`;
without /proc a random id with the top bit set, drawn per process: 0 for
every such process made two namespaces' producers share shards, test "An
unknown pid namespace equals no other process's");
a reclaimer probes only shards of its own namespace. A producer in a container
sharing `/dev/shm` with the tool used to lose its live, idle shard (tgkill from
the host: ESRCH) and the lost-sample count in it. Test: "Software perf event
shards of another pid namespace are not reclaimed".

The shard search compares the namespace too (cached per process, cleared in
fork children: a child forked after `unshare(CLONE_NEWPID)` is in another
one). Matching (pid, tid) alone put two containers' pid 1 into one
single-producer ring: torn samples delivered as valid, garbage LOST counts,
shards dropped as invalid. The per-thread shard cache is matched by pid and
tid, so its entries carry a fork generation that the fork child handler
bumps: a pid 1 forking after `unshare(CLONE_NEWPID)` has a pid 1 child, and
the inherited entry put it into its parent's ring (test "Software perf event
shard caches are not inherited by fork children"). Tests: "Software perf event shards are matched within a pid
namespace", "Producers in two pid namespaces with the same pid write apart"
(root: two `unshare` children's pid 1 writing at once).

Shards of other pid namespaces are never reclaimed (above), so shared memory
can run out; so can many live threads (a shard per thread per CPU it ran on,
each the consumer's mapping in size: about 500 libbpf-sized shards fill the
default 128 MB). A thread that gets no shard writes to the event's overflow
shard, made with the consumer's buffer (and again when it is mapped with
another size), under `overflow_lock`, one producer at a time, and tries for
a shard of its own again after 10 ms (the decision is cached per thread). It
used to fail with ENOSPC (600 threads: 107 of 600 samples, n5-footprint);
test "Software perf event output without a shard goes to the overflow
shard". Only with no overflow shard (the segment was full already when the
consumer mapped its buffer) does output fail with ENOSPC (no shard, so no
lost count); Boost's `bad_alloc` used to escape the helper into the traced
process. A shard whose data area does not fit (the
shard catches that allocation itself) is removed at once and the next
output tries again: it was kept and cached without data, and its thread got
ENOSPC for ever (test "Software perf event output retries a shard whose
data did not fit"). Safely reclaiming a live foreign producer's
idle shard would need an atomic flag on every output. Test: "Software perf
event output survives a full shared memory".

Each drain starts one shard further (`drain_start`). When the consumer ring
fills up, the shards drained last keep their samples and then drop new ones
(ENOSPC, LOST); a fixed order starved the same threads every time. Test:
"Software perf event drains start at a different shard each time". Not
handled: a tool that calls `perf_buffer__consume()` without epoll never
triggers a drain, and mapping the consumer buffer a second time with a
larger size reallocates it under libbpf (tools map it once).

A ringbuf reservation records its owner (pid, tid, pid namespace) in a
256-slot table in the ring (`reservation_owner`), searched from the slot of
the thread's tid (a shared next-slot cursor made 6-thread output 7% slower);
the record header's second
word (the kernel's pg_off, unread by libbpf) is a tag (`ringbuf_record_tag`):
the map's fd above the low 9 bits, the slot plus one in them (0 when the table
is full). `bpf_ringbuf_submit` and `bpf_ringbuf_discard` take the fd from the
sample's tag (`bpftime_ringbuf_record_fd`); when the slot alone was stored
there (5920d5f9), they looked the slot up as a map fd, so every record reserved
with `bpf_ringbuf_reserve` stayed busy until the reclaim discarded it
(get_stack_id delivered 0-70 of ~1,300 events; test "Ringbuf helpers submit
and discard through the sample's map"). The tool's epoll wait calls
`recover_dead_reservation()` before `has_data()`: if the next record is still
busy and its owner is a thread of the tool's pid namespace that is gone
(`is_thread_gone`: tgkill ESRCH, or Z/X in `/proc/<pid>/task/<tid>/stat`,
since tgkill finds an unreaped thread-group leader), the record is marked
discarded and the ones behind it are delivered. Submit reads the slot from
the header before publishing (afterwards, a lap later, the bytes may be
another record's header or padding, and it freed that slot), publishes
with one exchange and releases the slot only if the record was still BUSY
(else recovery took it and freed the slot). A slot whose record was
consumed a lap ago is free (a producer killed between publishing and
releasing leaked it); a lap, because submit releases with a plain store
right after publishing. Keep submit to the header exchange and that store:
an ownership check reading the owner slot before the exchange (a646180d)
made single-thread output 12% slower in about 40% of runs with the
consumer on the other CPU cluster (results `reviews-20261031/refixes2`).
Tests: "Ringbuf submit leaves a recovered record alone", "Ringbuf owner
slots of consumed records are reused", "Ringbuf recovers a dead producer
before it is reaped". Not covered: a live producer whose record was
recovered (a stale identity) and lapped before its submit clears another
record's BUSY, as before the owner table.
A producer killed between `bpf_ringbuf_reserve` and submit used to hold
back every later record forever, with no error (the kernel cannot have
this). Still wedged: an owner in another pid namespace, a full table, and a
tool that calls `ring_buffer__consume()` without polling (libbpf reads the
ring itself). The owner identity comes from `producer_identity.cpp`, shared
with perf output. Test: "Ringbuf skips the record of a producer that died
before submitting".

Reserve takes its lock with glibc's protocol inline (`spin_lock_guard`,
`ringbuf_map.cpp`), and a waiter calls `sched_yield` after 2,048 polls of the
held lock: the kernel holds its ring buffer lock with preemption off, and with
64 producer processes on 6 CPUs the waiters on a descheduled holder's CPU spun
through their time slices (a call waited 40 ms at p99.9 and the workload made
15% fewer calls; now 0.2-1 ms and as many calls as under the kernel). The lock
word and the two positions reserve keeps sit on one 64-byte aligned line of
their own (`reserve_line()`, the aligned part of `reserve_area`; mappings are
page aligned, so it is the same bytes in every process): the producer
position as reserve last stored it, and the consumer position it read last.
The consumer only moves forward, so space computed from the cached position is
never more than there is, and the lock orders it after the acquire that read
it; `consumer_pos` (written by the consumer for every record) is read again
only when that space is too small or the owner table looks full (slots of
records consumed a lap ago are free). Any new check in reserve that depends on
the consumer's position must allow for a stale one. `try_get_ringbuf_map_impl`
reads the handler once (`get_handler_at_valid_fd`); through
`is_ringbuf_map_fd` every reserve and submit passed `get_handler`'s
static-local init guard three times. Costs (`uprobe/improve-20261106`, item
4; ns per call): one thread 719 -> 518 (kernel 2,041), four processes 4,040 ->
2,991 (kernel 3,272), four threads of one process 3,990 -> 3,168. Tests:
"Ringbuf producers in several processes deliver every record once" (no lock:
torn and missing records), "Ringbuf reserve lock has a cache line of its
own", "Ringbuf reserve finds space the consumer freed" (never re-reading the
consumer position: nothing reserved after the first lap), section "Only ring
buffer fds reserve".

Not handled (documented): a process killed while holding `shard_lock`, the
ringbuf's reserve lock (`reserve_line().lock`), a map's `map_lock` or the per-CPU hash's
`pool_lock` (inserts and deletes) leaves every later user spinning, like the hash map stripes. A
consumer killed between delivering a record and releasing the shard tail
redelivers it on the next drain, and one killed while waiting leaves
`waiters` (or `nappers`) above zero (every output that asks for a wakeup
then pays a futex wake).
`map_lock` is initialized `PTHREAD_PROCESS_SHARED` (glibc ignores the flag for
spin locks; the lock is shared between processes).

### Hash Map Update Flags

`fix_size_hash_map_impl` (the default `BPF_MAP_TYPE_HASH`) follows the kernel
htab: `BPF_NOEXIST` on an existing key fails with `EEXIST`, `BPF_EXIST` on a
missing key with `ENOENT`, a new key in a full map with `E2BIG`, flags above
`BPF_EXIST` with `EINVAL`, and deleting a missing key with `ENOENT` (all as -1
plus errno, the convention of the other maps). `BPF_F_LOCK` is still ignored.
Every mode walks the key's chain once under its stripe lock, which also does
the existence check of `BPF_NOEXIST`/`BPF_EXIST`. Lookup-then-update counters
depend on `BPF_EXIST`: when a reader deletes the key in between, ignoring the
flag re-inserted the stale count (the malloc example counted up to 20% too many
calls).

### Hash Map Concurrency

`fix_size_hash_map_impl` locks itself (`should_lock = false`); callers, the
typed helper entry points included, must not take the handler's map lock for
it. The handler's single lock used to serialize every operation, lookups
included: with one key per thread the map cost per probe hit went from 0.12
us (1 thread) to 10.7 us (6 threads, both clusters), lookup-only counters to
1.4 us.

`bpftime_hash_map` (11-03) is the kernel's preallocated htab in offsets:
`max_entries` preallocated elements `{word, next, key, value}` plus a spare
per stripe, and a power of two (at least `max_entries`) of u32 chain heads, each the index of its
chain's first element or a terminator naming the bucket (`NULLS | bucket`).
The bucket is the top bits of one multiply of the key (4 and 8 B keys are
their own hash XORed with a per-map random seed, longer ones mixed 8 bytes
at a time from the seed; the kernel's `hashrnd`). Without the seed, keys
computed to share one chain were trivial (1000 keys `j * phi^-1`: one chain,
2.2 us per insert); test "hash map chains stay short for keys made to
collide" (mutation: seed 0, 1000-element chains). The seed costs ~2 ns per
lookup (suite hash lookup +12.7%, per-CPU hash +4.5%; kept): it is loaded
from the map object, whose pointer arrives late, so load, XOR, multiply now
precede the head load, where the multiply used to overlap that pointer's load
(results `uprobe/dev-b7ded27a-20261103`). More for structured keys: unseeded,
the Fibonacci multiply spreads keys built from an arithmetic progression
(addresses, ids) better than at random; seeded they spread at random, as with
the kernel's jhash. Key-pattern matrix on 518a6b99: 8-byte addresses 11-28%
slower than unseeded (0.245 -> 0.313 us at 102400 / 90%), still 0.28-0.68x
the kernel; random keys unchanged (`uprobe/dev-518a6b99-20261103`). Seed 0
with the kernel's `BPF_F_ZERO_SEED` (map flag; the kernel's is for tests and
CAP_SYS_ADMIN only) or with `BPFTIME_HASH_ZERO_SEED` set to anything but 0
in the process that creates the map (bpftime's, for trusted keys); hash and
per-CPU hash (`hash_zero_seed`, `map_handler.cpp`). Test "Hash maps without
a seed on BPF_F_ZERO_SEED or BPFTIME_HASH_ZERO_SEED" (next_key orders of two
maps; mutations: flag ignored, variable ignored). One buffer holds
stripe locks, free lists, heads and elements, resolved once per operation
(`view`). It replaced the upstream open-addressing table (linear probing,
key and value inline in twice `max_entries` buckets, tombstones, the
per-byte `hash_func`): keys with fixed low bits (`id << 12`) clustered into
runs of thousands of buckets (1.7 us lookups, 6.9 us misses at 90% full),
tombstones piled up under churn (empty buckets 55% -> 21-43%), every value
was stored twice, and its striped writers needed probe-range locking and
exact-capacity bookkeeping whose token version had a cliff near capacity
(results `uprobe/hash-redesign-survey-20261102`, `uprobe/hash-keypattern-20261103`).

Lookups take no lock and write nothing shared. An element's word holds a
generation (every delete adds one step) and the in-use bit. A lookup walks
its chain: at each element it reads the word (acquire), restarts unless the
element is in use, compares the key (a four-byte key with an acquire load,
otherwise memcmp then an acquire fence) and accepts a match only if the word
is unchanged (`lookup_read`'s reader runs before that re-check). Past a
mismatch it loads `next` (acquire for four-byte keys; relaxed and an acquire
fence after a memcmp) and follows it only if the link it came through (the
head or the previous element's `next`, reloaded with acquire) still points
to the element and the word is still unchanged: updates reuse a retired
element in place of another element of the same chain, so an element
reached through a link read before its retirement but read after its reuse
further down the chain (its word alone looks fine), or retired while the
lookup stands on it, would skip the elements in between. Without the link
check 1-25 lookups per 2 s round still missed on the NUC (7f35edec); with
it 0 in 3.5 billion. Cost against 518a6b99 (link at head, no checks): suite
hash lookup -2.8%, update -7.9%, delete +1.4% (chains of about one); key
pattern matrix through BPF programs 0.97-1.04x, up to +11 ns at 90% load
(rand32, 102400), one cell 1.14x (10240 / 50% / shl12); NUC full ten within
noise (results `uprobe/dev-7ad5a152-20261104`, x86:
`uprobe/x86-nuc-r1-miss-20261104`). A `next` read before a retirement leads into
a free list (not in use; the lists end in `NULLS | n_heads`, a bucket that
does not exist), the rest of its old chain, or another chain, which ends in
another bucket's terminator; the lookup then starts again. A step cap
restarts runaway walks. A key's element is only in its own bucket's chain,
so a wrong chain cannot produce a false hit. (The per-step re-check had
been dropped in e5ba4aa7, when nothing reused an element in place and no
test could tell; it came back with updates in place.) Inserts write key and
value after a release
fence (a lookup that read the element's previous key and sees new bytes
also sees the delete's generation), then `next`, the word (release), the
head (release). A delete unlinks (release store), then sets the word's new
generation (release), and gives the element back after unlocking the
stripe. In the other order (e5ba4aa7) a deleter stopped between the two
stores left an element in its chain that was not in use, and every lookup
reaching it restarted: until the deleter ran again, forever if it was
killed (review `uprobe/dev-e5ba4aa7-20261103/REVIEW.md`, 1, reproduced).
Now such an element is out of the chain and still in use; test "hash map
lookups pass a delete stopped halfway" (mutation: the stores swapped).

Writers lock the stripe of the key's head (16 heads per stripe, at most 4096
stripes, one cache line per lock): one lock per operation, no ranges or
retries. Free elements are in per-CPU lists (the kernel's `pcpu_freelist`,
one lock and line each, at most 64): an insert pops from its thread's list
(chosen from the thread pointer: no system call, no TLS variable), else
from the others one at a time (try-locked first, then waiting for each
lock, since a busy list may hold the last elements); a delete pushes to its
thread's list. The free elements are the capacity: E2BIG when an insert
found none, so no count is kept. Exact without concurrent deletes; with
them an insert can miss an element pushed to a list it already passed and
fail with elements left (the window of the kernel's `pcpu_freelist`; not
reproduced in 22-40 million inserts with 1-28 free) (`get_elem_count` sums the lists, exact without concurrent
writers). Lock order: stripe, then list; a list is never held while taking
a stripe. Step 1 of the redesign (42595149) had replaced the tokens with one
shared atomic count, which cost an atomic per insert and delete (suite hash
delete 33.9 -> 40.6 ns). Against the table before both steps (a4ac0d31;
results `uprobe/dev-e5ba4aa7-20261103`): suite hash lookup -28%, update -9%,
delete +8% (the stripe lock, then a list lock); per-CPU hash lookup -8%,
update -6%, delete +12%. Delete + insert through BPF programs at 90% load,
one thread: 0.14-0.28 us, 0.27-0.62x the kernel (a4ac0d31: 2.9-34 us).

The stripe and free-list locks and the handler's `map_lock`
(`bpftime_lock_guard`) are taken with `bpftime_spin_lock`
(`map_common_def.hpp`; the ring buffer's reserve lock uses the same protocol
inline with a yield, above: 4-6 producers spent 67-75% of their samples in
glibc's lock, `uprobe/output-dims-20261106` finding 13): glibc's protocol on the
`pthread_spinlock_t` word (exchange 1 to take, release store 0), inline, so
pthread_spin_lock on the same word still excludes (test "bpftime spin locks
exclude each other and pthread spin locks"). Through glibc each lock was a
PLT call, glibc's function and its out-of-line atomic: 1-4 ns per map
operation. The exchange stays `__atomic` (with -moutline-atomics, libgcc's
LSE helper): an inline `swpa` was no faster on the Orin and an
`ldaxr`/`stxr` loop 5 ns slower. Only on aarch64 glibc (its generic
protocol); everything else calls pthread_spin_lock: x86-64 glibc keeps its
own asm with the opposite protocol (pthread_spin_init stores 1 = free, lock
is `lock decl`, held at 0), and with the inline exchange there every map
operation spun forever on a lock pthread_spin_init had made (found on the
NUC; the test above hung).
The lock is not fair (glibc's protocol is not either): one thread updating a
stripe in a tight loop (about 4M updates/s, 35 ns under the lock) starves
another writer of that stripe for 10-100+ ms per update (pthread_spin_lock,
before 0ffe368b, was worse; review 2026-11-05). Probe rates (about 1 us per
Frida hit, 0.4 us per hooked system call) stay well below that; a ticket lock
would fix it at one more word per stripe if a workload ever reaches it.
The table takes it inline; `bpftime_lock_guard` calls the out-of-line
copies (`bpftime_spin_lock_outlined`): forced inline there, the per-CPU
hash helpers ran 30 more instructions per update and lookup (LTO kept the
guard's constructor out of line around it), and left to the compiler the
stripes lost 2 ns per hash update.

An update of an existing key does not write in place (review 3): as the
kernel's preallocated htab with its per-CPU `extra_elems`, it takes the
stripe's spare element (one per stripe, outside `max_entries`, on the lock's
line, under the lock), writes key and value there and links it in the old
element's place (one release store of the old element's link: the head or
its predecessor's `next`), then retires the old element (new generation) and
leaves it as the spare. A lookup on the predecessor loads the old element
(its value, whole) or the new one. A `lookup_read` copy holds one value
whole (the word re-check catches reuse) only if the reader reads with acquire
loads on 4-byte-key maps (the header says so): that path has no fence between
the reader and the re-check, which d16fcbf5 removed (4 ns per lookup), and a
memcpy reader there got torn copies (1 of 80M at 64 B, 575 of 39M at 256 B;
review 2026-11-05). The in-tree readers (the per-CPU hash's slot number, the
tests) use acquire loads; a fence for every non-empty reader would charge each
per-CPU lookup for nothing. The kernel links the new element at
the head and then unlinks the old one, so a lookup past the head, on the old
element's predecessor, reaches the end and misses a key present throughout
(review of 3cb3b630..7670cee5, R1). Measured on the NUC (x86, results
`uprobe/x86-nuc-r1-miss-20261104` on the x86-nuc branch), two keys of one
bucket updated at once from two threads, looked up from three: the kernel's
htab (BPF_PROG_TEST_RUN, bpf_loop) missed 0-0.63% of lookups per 2 s round
depending on the CPUs, this map linked at the head (d5279469) 0.001-0.31%;
on the Orin 4-8 in 61 million. Tests "hash map lookups of keys updated at
once never miss" (two updaters, three readers; misses and torn copies must
be 0; d5279469's code: 2-7 misses per run on the Orin) and "hash map updates
keep the chain's order" (next_key order unchanged across updates; d5279469:
the tail key moved to the head); "hash map lookups never return a value
reused for another key" stands a lookup on an element while its key is
updated and the spare reused for another key (mutation: no retire, the
lookup takes the other key's value). In place, 16 B values
`{x, x}` with two updaters and three readers mixed halves in 995,658 copies
and 391,877 of 364 million pointer reads in 5 s; now 0 of 55 million copies
and 75 pointer reads in 1.5 s (the old element reused by a later
update while the reader holds it; the kernel has the same window). Test
"hash map copies of a value being updated are whole" (mutation: in place,
torn copies); "hash map updates of existing keys replace their element" (a
key alone in its chain stays found, mutation: the old head kept as next,
lookups never return; a full map still takes updates; spares are not
capacity). Cost: suite hash update (existing keys) 25.0 -> 34.6 ns, lookup
and delete within 3%, kernel 95.8 ns; spares are up to 1/8 more elements
(heads / 16, at most 4096). One spare per free list taken by an exchange
cost 47.2 ns (the LSE helper and its barriers, half the added samples).
Changes against the in-place table: a value pointer follows the element,
not the key, so it is valid until the key is updated or deleted (a
BPF `*v += 1` racing an update of that key goes to the old element, lost;
kernel the same). An updated key keeps its place in its chain (the kernel
moves it to the head, so there next_key during updates returns keys again
and a tool that updates each key it visits can cycle between two keys of a
bucket). A value pointer kept
longer writes into a free or reused element, as in the kernel.

A process killed inside a writer leaves its stripe locked
(writers of that stripe and `next_key` calls reaching it hang, lookups do
not); a tool killed inside `next_key` is such a holder too. Lookup-and-delete
copies the value out after unlocking (a tool's bad buffer, the kernel's
EFAULT, faulted under the lock and left the stripe locked until 11-05; test
"bpftime_hash_map lookup-and-delete copies out after unlocking", the
traced process's writer hung without it). One killed holding a free list's lock hangs that list's deletes and
every insert that runs out of its own list, and with it that insert's
stripe (reproduced: the inserter and another writer of its stripe stopped,
a lookup returned); the kernel waits there too, but its holders cannot die.
One killed between taking and linking an element, or between unlinking and
giving it back, loses that element (E2BIG one entry early). Tests:
"bpftime_hash_map replaces long keys in place without misses" (8- and 16-byte
keys: the memcmp path under replacements; removing that path's two acquire
fences does not fail it, its readers' acquire loads cover them on this core),
`test_hash_map_chains.cpp` (writers lock only the key's stripe, lookups no
lock; lookups of keys present throughout never miss while elements around
them move through the free lists into other chains, mutation: any
terminator taken as the end; inserts take elements from every list up to
exactly `max_entries`, also with 2 entries and 6 lists, mutation: no
stealing; `lookup_read` with 8 and 16 B keys), `test_hash_map_value_access.cpp`
(a lookup stalled on an element freed and reused by another key misses,
mutation: no re-check after the read), `test_hash_map_lockfree_lookup.cpp`
(torn keys; values read while no delete runs), `test_hash_map_striped_writers.cpp`
(threads against a reference, exact capacity, two chains churning apart,
processes mapping the segment at different addresses), "bpftime_hash_map
churn near capacity locks only the keys' stripes".

Element layout: word at 0, next at 4, key at 8, value at `round_up(8 +
key_size, A)`, element size a multiple of A, where A is 8 for values of 8
bytes or more and 4 otherwise; the elements start 16-aligned. A misaligned
value used to kill a BPF atomic add (`ldaddal`) with SIGBUS on aarch64 (an
8-byte key and value crossing a 16-byte boundary in the old layout). Arrays,
per-CPU arrays and per-CPU hash values keep a `value_size` stride: a
naturally aligned C struct with an 8-byte member has a size that is a
multiple of 8, so only packed structs could misalign there. Test:
`[alignment]` (key sizes 1-64, value sizes 1-8, 12, 16, 20, 24, an atomic add
on every value of 4 bytes or more, every value written to its last byte
without reaching a neighbour).

`bpftime_hasher::hash_func` (4 bytes: 29791, 961, 31, 1 per byte; others
byte-wise times 31) stays for the GPU shared hash map; the table no longer
uses it.

### Stack Trace Map

`stack_trace_map_impl::fill_stack_trace` follows the kernel `__bpf_get_stackid`:
frames beyond `value_size / 8` are dropped, stored traces are zero-padded to the
whole value (lookups copy `value_size` bytes; a shorter stored vector was read
out of bounds and showed heap garbage as frames), the same trace returns its id,
a different trace in an occupied bucket returns `-EEXIST` unless
`BPF_F_REUSE_STACKID` replaces it, and `BPF_F_FAST_STACK_CMP` compares the full
hash. `bpf_get_stackid` returns errors negative in its 64-bit result (it used
to cast them to a valid-looking `uint32_t` id; `ret < 0 ? ret : (uint32_t)ret`
still did, both branches being unsigned int: -EEXIST came back as 0xffffffef).
No frame left after the skip is `-EFAULT`, as the kernel (it stored an empty
trace).

A stored trace is found without the map lock (`find_stack_trace`), as the
kernel's buckets: the map was a boost `unordered_map` of shared-memory vectors
filled through one shared `key_buf`, so every call took the map's spin lock,
and memleak on six threads allocating from one stack spent 42% of its cycles
spinning on it (0.78x bpf; `uprobe/vs-pre-mt-20261104`). Now each id has a
slot holding the offset of its record (hash, frame count, frames), allocated
under the lock on the slot's first fill and kept until the map is destroyed (a
delete clears the count), so a reader never follows a freed record. Records
are not preallocated: bpftrace's `ustack` map is 131,072 x 1,016 bytes, more
than the default 128 MB segment. A writer clears the count, writes the frames
and the hash, then stores the count (release); a reader loads the count
(acquire), then compares the hash before the frames. The hash is what keeps a
torn read from matching: a mix of two traces read during a replacement can
have a third trace's frames, never its hash (the test "never take a mix of two
traces for a third" fails within 2 s without the hash comparison). Anything
but a match takes the lock and `fill_stack_trace` decides, so `-EEXIST` on an
occupied slot still takes the lock every time (the kernel returns it without
one). With `BPF_F_FAST_STACK_CMP` a reader may match a trace that is being
replaced, as in the kernel. Userspace lookups and deletes keep the lock; a
lookup returns a pointer that the caller copies after the lock is released,
so a concurrent `BPF_F_REUSE_STACKID` replacement can still tear that copy
(as before).

### Per-CPU Hash Maps

`per_cpu_hash_map_impl` keeps its keys in a `bpftime_hash_map` (lookups
take no lock, writers lock stripes) whose four-byte value is the number of the
key's value slot; a slot holds every CPU's value, `value_size` bytes each in CPU
order. Nothing takes the handler's map lock (`should_lock = false`; the typed
helper entry points, the diagnostic direct paths and lookup-and-delete lock only
`if constexpr (should_lock)`). The slots are in chunks allocated as they are first
used (a fixed table of chunk offsets from the map object, the same in every
process) with a free list under one spinlock (`pool_lock`, its own cache line):
taken only to insert a new key or to delete one. `BPF_NOEXIST` looks the key up
(lock-free) before taking a slot: without that (a73f6753 to 11-05) every
`BPF_NOEXIST` on an existing key, the losing side of each `lookup_or_try_init`
race, took the pool lock twice and cleared `value_size * ncpu` bytes, and with
the spare slots held by in-flight inserts of a full map it returned E2BIG where
the kernel returns EEXIST (review 2026-11-05; tests in `[percpu-locks]`). A
key inserted between that lookup and the insert still costs a slot taken and
given back. A delete returns the slot and
frees nothing, so a stale value pointer writes into a slot (as with the kernel's
preallocated htab: possibly another key's value once the slot is reused). Keys
other than 4 bytes used to own a separately allocated value that a delete freed
at once, and the program's next write landed in memory the segment allocator had
handed out again. Capacity is `max_entries + ncpu` slots: an insert that loses a
race to insert the same key holds one for a moment (the kernel's percpu htab has
extra elements too); a nearly full map can still report E2BIG while many inserts
are in flight. The pool lock is one more lock a process killed inside it leaves
held (see the dead-holder note above), and a process killed between taking a
slot and inserting its key (it waits for a stripe lock meanwhile) loses that
slot: after more than `ncpu` such deaths inserts fail with E2BIG below
`max_entries` keys (the hash map's dead holders lose elements the same way). Memory: the key table is preallocated as
the hash map's (a 16-byte element and a 4-byte chain head per entry for 4-byte
keys, plus a 4-byte slot free-list entry), about 24 MB for a million entries
(29 MB on the open-addressing table); the old index grew with the keys. The
values still grow with use.

From 10-28 (cdc05f67) to 11-02 the map was a Boost `unordered_map` index (it
rehashes on insert) with shared slot and node free lists and key scratch buffers,
so every operation ran under the handler's map lock; before 10-28 it took none,
and two threads inserting new keys crashed or hung the traced process. The lock
made the per-CPU hash the only map whose lookups serialized threads: shared
counters at 6 threads paid 0.25-0.56 us per call (kernel ~0), and the suite's
lookup was 1.14x the kernel's.

- Lookup: `lookup_read` reads the slot number inside the table's lookup check
  (after the key compare, before the bucket word is read again), so a delete and
  another key's insert into the same bucket cannot hand out that key's values.
- Update of an existing key: `with_existing_value` writes under the key's stripe
  locks, so a concurrent delete cannot give the slot to another key meanwhile. A
  new key: take a slot, zero it, write this CPU's value (the kernel's
  `pcpu_init_value`), insert with `no_exist`; if another thread inserted the key
  meanwhile, give the slot back and update (BPF_NOEXIST: EEXIST).
- `bpf()` lookups copy the values under the stripe locks (always into the
  per-thread buffer); delete and lookup-and-delete take the slot number out with
  the table's delete and give the slot back afterwards.

The program path follows the kernel percpu htab like the syscall path:
`BPF_NOEXIST` on an existing key fails with `EEXIST`, `BPF_EXIST` on a missing key
with `ENOENT`, a new key in a full map with `E2BIG`. Tests: `[percpu-locks]`
(lookups and existing-key updates complete while the pool lock is held, existing-
key updates wait for the key's stripe lock, no operation waits for the handler's
map lock), `[value-access]` (the table operations), "Per-CPU hash values outlive a
delete without freeing memory", "per-cpu hash stays consistent under concurrent
inserts and deletes".

Per-CPU maps (hash and array) hold `bpftime_cpu_index_limit()` values per
key: the highest number in `/sys/devices/system/cpu/possible` plus one, the
bound of `sched_getcpu()`. It used to be `_SC_NPROCESSORS_ONLN` at creation, and nothing
checked `sched_getcpu()` against it: a CPU numbered at or above the online
count (a core a power mode had offlined, back online) read and wrote past the
values, and a failed `sched_getcpu()` (-1) before them. Every path indexing
by the current CPU now checks it (lookup: ENOENT, update/delete: EINVAL), like
the JIT binding `lookup_bound` already did. Test: `[cpu-bounds]` (maps made for
one CPU, the thread pinned to CPU 1).

Through `bpf()` (the syscall server, `elem_*_userspace`, `lookup_and_delete`)
per-CPU values use libbpf's and the kernel's layout: one slot per possible CPU,
in CPU order, each value rounded up to 8 bytes (`get_userspace_value_size`,
`percpu_values_to_userspace`/`from_userspace` in `map_common_def.hpp`). The
number of slots is `bpftime_num_possible_cpus()`, the CPUs in the mask, as
`libbpf_num_possible_cpus` counts them; with holes ("0,2-3") that is less than
the index limit and slot i holds CPU `bpftime_possible_cpu_ids()[i]`. Counting
highest + 1 there (as 6f1e73d9 did) copied 4 slots into libbpf's 3-slot
buffer, a heap overflow in the tool. The maps keep their values packed at
`value_size` and indexed by CPU number (the JIT paths depend on it) and
convert; a per-CPU array lookup returns a per-thread buffer unless the storage
already is the syscall layout (`value_size` a multiple of 8, no holes), a per-CPU
hash lookup always copies (under the key's stripe locks). They used to copy `value_size` times the online CPUs packed: a
tool reading 4-byte per-CPU counters took CPU 1's value from CPU 0's padding.
`KERNEL_USER_PERCPU_ARRAY` already used the kernel layout. Tests:
`[percpu-layout]` (with an injected "0,2-3" mask), "Possible CPUs are counted
as libbpf does" (the parser on masks with holes).

`BPF_MAP_LOOKUP_AND_DELETE_ELEM` (`bpftime_map_lookup_and_delete_elem`) used
to ignore the key and pop: hash maps returned ENOTSUP, so libbpf's
`bpf_map_lookup_and_delete_elem` failed on them. It now pops queues and
stacks and removes the key's element of hash, per-CPU hash and LRU hash maps
in one step (the striped hash and the per-CPU hash take the value out under
the stripe lock, LRU hash under the handler lock); other types return ENOTSUPP (524) like the
kernel. A null key (hashes) or value is EFAULT and removes nothing (a null
key crashed the hash paths, a null value deleted the key without returning
it), and any flag is EINVAL in the syscall server (the kernel takes only
BPF_F_LOCK, for values with a spin lock, which bpftime's maps lack).
Test: "bpf() lookup and delete takes the key of hash maps".

The per-CPU hash's `bpf()` update compares the low 32 bits of the flags with
`BPF_NOEXIST`/`BPF_EXIST`, as its program path does (bpftime's own
operations use the high bits); it compared the whole value, so a flag with
a high bit set skipped the checks there. Test: "Per-CPU hash update flags
mean the same through bpf()".

Map creation (`bpf_map_handler::map_init`) checks sizes as Linux 6.8's
`htab_map_alloc_check`, `array_map_alloc_check` and
`queue_stack_map_alloc_check` do (checked against v6.8 sources; bf1af650 had
an older kernel's 512-byte key limit and value limits): hashes (plain,
per-CPU, LRU) EINVAL for 0 entries or a 0-byte key or value, E2BIG for key +
value >= 4 MiB - sizeof(htab_elem) (48); arrays and per-CPU arrays EINVAL
for 0 entries, a key other than 4 bytes or a 0-byte value, E2BIG for a value
over INT_MAX; queues and stacks EINVAL for 0 entries, a key or a 0-byte
value, E2BIG for a value over 4 MiB; a per-CPU value over 32 KiB rounded to
8 is ENOMEM (the kernel's percpu allocation fails); a size that overflows
is E2BIG. A lower bound of the size (keys once, values per CPU for per-CPU
maps; the key times the CPUs refused per-CPU hashes with large keys) above
the segment, and an allocation that throws, are ENOMEM (the syscall
server's exhaustion contract, "Syscall server reports map allocation
failure instead of using the kernel"): Boost's container length_error is
not a std::length_error, and escaped map_init leaving a handler without a
map (a lookup on it crashed the tool); other constructor refusals are
EINVAL. The handler is removed whatever map_init throws, creation returns
-1 with errno (EINVAL when an implementation set none: unsupported types
returned errno 0, which libbpf takes as fd 0), and a descriptor the shm
opened for the map is closed (`set_handler` used to ignore `map_init`'s
result and keep an empty handler). Other types (ringbuf, stack trace,
perf event array, map-in-map, LPM trie, bloom filter...) keep their own
checks, which may accept what the kernel refuses. Before, a
size that wrapped allocated a small buffer that accesses overran (a hash of
4294922064 entries of 2 GiB values got 97 MiB and its first lookup SIGSEGV;
the per-CPU array computed `max_entries * ncpu * value_size` in 32 bits),
and a 0-byte hash key matched every key. Tests: `[map-create]`.

### Cgroup Array And bpf_current_task_under_cgroup

`BPF_MAP_TYPE_CGROUP_ARRAY` (`cgroup_array_map_impl`) stores, per slot, the
cgroup v2 path of the directory fd the loader wrote (resolved at update via
`/proc/self/fd` and the cgroup2 entry of `/proc/self/mountinfo`), because the
fd means nothing in the traced process. Kernel rules: `BPF_ANY` only (`EINVAL`),
`E2BIG` out of range, `EBADF` for anything but a cgroup v2 directory, `ENOENT`
deleting an empty slot, `EOPNOTSUPP` for lookups. Helper 37 returns 1 when the
calling thread's cgroup (`/proc/thread-self/cgroup`, the `0::` line) is the
slot's path or below it on a component boundary, else 0; `-E2BIG`/`-EAGAIN` as
the kernel. The slot path is copied under the map spinlock and compared outside
it; never do file I/O under the map lock. Each thread keeps its proc fd and
re-reads it with `pread` at offset 0 (fresh content, one system call: 327k
filtered calls/s vs 85k with open/read/close; kernel 469k); `/proc/thread-self`
is bound at open, so the atfork child handler bumps a generation and inherited
fds are reopened. Loader and traced process must share the cgroup namespace;
cgroup v1 is not supported. `bpf_get_current_cgroup_id` (helper 80) returns
the inode number of the calling thread's cgroup v2 directory (the kernel's
cgroup id on 64-bit), from the same per-thread proc read plus the process's
cgroup2 mount (parsed once) and a `stat`; 0 when unavailable.

### Kernel-User Proxy Maps

In daemon mode, maps that userspace programs share with kernel programs are
proxies (`runtime/src/bpf_map/shared/*_kernel_user*`, type `1000 + kernel
type`) whose operations are syscalls on the kernel map. The proxy objects live
in shared memory and serve every attached process, so descriptors and value
buffers must not be stored in them: `kernel_map_of_this_process` opens each
kernel map once per process (cached per thread), and lookups return a copy in
`kernel_map_thread_buffer`, valid until that thread's next lookup of the map.
(The percpu proxy never opened its fd; the hash proxy kept one value buffer in
shared memory that concurrent lookups overwrote: 105k of 160k reads torn with
8 threads, as on Go programs whose uprobes run on many threads.) The percpu
array proxy gives a program the calling CPU's value and its update rewrites
that CPU's value only (read all, replace, write back: not atomic against other
writers); syscall access uses the kernel layout, each possible CPU's value
rounded up to 8 bytes. The daemon proxies a kernel `LRU_HASH` as a hash map
(the kernel evicts). The array proxy still keeps its fd and mmap in shared
memory. `[kernel_user]` tests need root.

### Map Usage Counters

`BPFTIME_ENABLE_MAP_USAGE_STATS` (CMake, off by default) counts map
operations per map for surveying how real tools use maps; with it off the
hooks compile to nothing. With it on, counting also needs
`BPFTIME_MAP_USAGE_STATS_FILE`: each process appends one JSON line per map at
exit (lookups hit/miss, inserts, updates of existing keys, failed updates,
deletes hit/miss, distinct threads, first/last time), separately for programs
and for the loader's `bpf()` calls. The hooks sit in the `bpf_map_handler`
entry points (generic, typed and array); the generic implementations are
renamed `*_uncounted` in such builds and wrapped. Updates of hash-like maps
look the key up first to tell inserts from updates (diagnostic cost). The
array lookup JIT is disabled in counting builds (`bind_array_maps`), since
inlined accesses bypass the handlers. Metadata is copied at the first
operation, because the exit dump may run after the shared segment is
unmapped; a fork child drops the parent's counts. Do not measure performance
with a counting build.
