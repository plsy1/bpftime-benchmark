#ifndef _BPFTIME_KERNEL_VIEW_HPP
#define _BPFTIME_KERNEL_VIEW_HPP
#include <cstddef>
#include <cstdint>
#include <cstring>
#if __linux__
#include <linux/types.h>
#endif
#include "bpftime_view_abi.h"

// Dview (P5a): a per-thread view of {tid, tgid, kuid, kgid, comm} kept by
// kernel eBPF programs (tools/view, loaded by a privileged tern_viewd) in a
// BPF_F_MMAPABLE array, which the runtime maps read-only. With the view,
// bpf_get_current_uid_gid and bpf_get_current_comm answer what the kernel
// helpers answer for the calling thread, including after changes the
// careful interposers do not see (raw setresuid in one thread, writes to
// /proc/<pid>/task/<tid>/comm), without a system call.
//
// Switch: BPFTIME_VIEW=1, read once at load (nginx clears its workers'
// environment, which inherit this). The agent calls bpftime_view_setup()
// once; only when it validated a live view are bpftime_view_slots and
// bpftime_view_mask published. Off, or not mapped, each helper pays one load
// of bpftime_view_slots and a branch.
//
// The view is keyed by the thread key the runtime already has (the careful
// identity cache): uid/gid/comm are exact given a correct (tid, tgid). A
// slot whose key differs, that is being written, that is STALE or that lacks
// the requested valid bits is a miss, and the helper falls back to the exact
// system call (never to a process-wide cache).

static_assert(sizeof(struct tern_view_slot) == 64,
	      "tern_view_slot is one cache line (ABI)");
static_assert(sizeof(struct tern_view_hdr) == 64,
	      "tern_view_hdr takes slot 0 (ABI)");
static_assert(offsetof(struct tern_view_slot, comm) % 8 == 0,
	      "comm is read as two 64-bit words");

extern "C" {
// BPFTIME_VIEW=1 at load. Default visibility, like bpftime_careful_mode.
extern bool bpftime_view_mode;

// Hidden: the runtime is linked into the agent (a shared object) and the
// helpers read these on every call; a hidden global is one RIP-relative
// load, a default-visibility one would add a GOT load. Each shared object
// that links the runtime has its own copy.
//
// Slot array of the mapped view, already advanced past the header (slot
// index 0), so that a thread's slot is bpftime_view_slots[tid & mask].
// nullptr: no view in this process. Published once (mask first) and never
// withdrawn while probes may run: the mapping stays until exec or exit.
__attribute__((visibility("hidden"))) extern const struct tern_view_slot
	*bpftime_view_slots;
// nslots - 1 (nslots is a power of two). A reader that saw the slots but
// an older mask (0) still indexes inside the array, and the key check
// turns a wrong slot into a miss, so the two need no common lock.
__attribute__((visibility("hidden"))) extern uint32_t bpftime_view_mask;
// BPFTIME_VIEW_COUNT=1 at load: also count reads (a second read-modify-write
// on the hot path, so off by default; misses are always counted).
__attribute__((visibility("hidden"))) extern bool bpftime_view_count_reads;
// Per process (cleared in fork children); reported at exit on stderr as
// "View: reads <n|off> misses <m> pid <p>".
__attribute__((visibility("hidden"))) extern uint64_t bpftime_view_reads;
__attribute__((visibility("hidden"))) extern uint64_t bpftime_view_misses;

// Called once by the agent (agent.cpp, after the careful setup). Off
// (BPFTIME_VIEW unset): returns false and does nothing. On: gets a
// read-only fd of the view (BPF_OBJ_GET of BPFTIME_VIEW_PIN, default
// /sys/fs/bpf/tern_view/view; else BPF_MAP_GET_FD_BY_ID of the id in
// BPFTIME_VIEW_ID_FILE), validates the map and its header, maps it with
// PROT_READ and publishes it. Any failure logs a warning and leaves the view
// off in this process; the helpers keep their paths. Raw bpf(2) only (no
// libbpf), so that the build configuration of the runtime is unchanged.
bool bpftime_view_setup(void);
// One line for the agent's log: "off", "mapped <n> slots via pin|id, self
// hit|miss", or "not mapped: <reason>". Valid after bpftime_view_setup.
const char *bpftime_view_status(void);

// Unit tests: publish a view at `base` (the header, followed by `nslots`
// slots, nslots a power of two) after the same header checks as
// bpftime_view_setup (magic, abi, nslots, state LIVE, pid namespace). No
// kernel involved; the caller owns the memory. Returns whether published.
bool bpftime_view_attach_for_test(void *base, uint32_t nslots);
// Unit tests: withdraw the view (no reader may still use it).
void bpftime_view_detach_for_test(void);
}

#if defined(__x86_64__) || defined(__i386__)
#define BPFTIME_VIEW_CPU_RELAX() __builtin_ia32_pause()
#elif defined(__aarch64__)
#define BPFTIME_VIEW_CPU_RELAX() __asm__ __volatile__("yield" ::: "memory")
#else
#define BPFTIME_VIEW_CPU_RELAX() __asm__ __volatile__("" ::: "memory")
#endif

// comm is read as two 64-bit words through this type: char storage read
// through a uint64_t lvalue would break strict aliasing.
typedef uint64_t __attribute__((may_alias)) bpftime_view_u64_alias;

// Reads the calling thread's slot (tid, tgid: init pid namespace ids).
// `need`: valid bits required (TV_F_IDS | TV_F_CREDS for uid/gid,
// TV_F_IDS | TV_F_COMM for comm). On a hit, fills uid/gid (if uid) and the
// 16 bytes of comm (if comm) from one consistent snapshot and returns true.
// Async-signal-safe: no lock, no system call, no allocation.
//
// Seqlock reader against the BPF writers (tools/view/view.bpf.c: cmpxchg
// seq to odd, write, fetch_add to even): an even seq read with acquire, the
// fields read with relaxed atomics, an acquire fence, then seq again. Equal
// and even: the fields are one writer's complete update. A writer holding
// the slot (odd seq) for four tries, or one that raced each try, is a miss:
// writers hold a slot for a few dozen instructions, so waiting longer would
// only add latency to a probe for a case the fallback answers exactly.
static inline bool bpftime_view_read(uint32_t tid, uint32_t tgid,
				     uint32_t need, uint32_t *uid,
				     uint32_t *gid, char *comm)
{
	const tern_view_slot *v =
		__atomic_load_n(&bpftime_view_slots, __ATOMIC_RELAXED);
	if (v == nullptr)
		return false;
	const tern_view_slot *s =
		&v[tid & __atomic_load_n(&bpftime_view_mask, __ATOMIC_RELAXED)];
	for (int r = 0; r < 4; r++) {
		const uint32_t q = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (q & 1) {
			BPFTIME_VIEW_CPU_RELAX();
			continue;
		}
		const uint32_t t = __atomic_load_n(&s->tid, __ATOMIC_RELAXED);
		const uint32_t g = __atomic_load_n(&s->tgid, __ATOMIC_RELAXED);
		const uint32_t f = __atomic_load_n(&s->flags, __ATOMIC_RELAXED);
		const uint32_t u = __atomic_load_n(&s->uid, __ATOMIC_RELAXED);
		const uint32_t gg = __atomic_load_n(&s->gid, __ATOMIC_RELAXED);
		const bpftime_view_u64_alias *cw =
			(const bpftime_view_u64_alias *)s->comm;
		const uint64_t c0 = __atomic_load_n(&cw[0], __ATOMIC_RELAXED);
		const uint64_t c1 = __atomic_load_n(&cw[1], __ATOMIC_RELAXED);
		// Orders the field loads before the second seq load (a plain
		// acquire load of seq would not keep earlier loads above it).
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_RELAXED) != q)
			continue;
		// Another thread's slot (collision, a reused tid not yet
		// rewritten), a slot the loader made STALE, or a slot without
		// what was asked for: the exact path answers.
		if (t != tid || g != tgid || (f & TV_F_STALE) ||
		    (f & need) != need)
			return false;
		if (uid) {
			*uid = u;
			*gid = gg;
		}
		if (comm) {
			memcpy(comm, &c0, 8);
			memcpy(comm + 8, &c1, 8);
		}
		return true;
	}
	return false;
}

// Relaxed RMWs: per-process statistics, async-signal-safe.
static inline void bpftime_view_count_read(void)
{
	if (__builtin_expect(bpftime_view_count_reads, 0))
		__atomic_fetch_add(&bpftime_view_reads, 1, __ATOMIC_RELAXED);
}

static inline void bpftime_view_count_miss(void)
{
	__atomic_fetch_add(&bpftime_view_misses, 1, __ATOMIC_RELAXED);
}

#endif
