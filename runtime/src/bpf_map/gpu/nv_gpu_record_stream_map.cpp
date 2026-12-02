#include "nv_gpu_record_stream_map.hpp"
#include "spdlog/spdlog.h"
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <stdexcept>
#include <sys/types.h>

using namespace bpftime_recstream;

namespace bpftime
{
namespace
{
uint64_t env_u64(const char *name, uint64_t fallback)
{
	const char *v = std::getenv(name);
	if (v == nullptr || *v == 0)
		return fallback;
	char *end = nullptr;
	errno = 0;
	const unsigned long long x = std::strtoull(v, &end, 10);
	if (errno != 0 || end == v || *end != 0)
		return fallback;
	return x;
}

// kill(pid, 0) finds the process (EPERM: it exists, under another user).
// Pid reuse can make a dead owner look alive, and a pid of another pid
// namespace means nothing (STAGE1 section 7: stated, not handled).
bool pid_alive(uint64_t pid)
{
	if (pid == 0 || pid > (uint64_t)INT32_MAX)
		return false;
	return kill((pid_t)pid, 0) == 0 || errno == EPERM;
}
} // namespace

geometry recstream_geometry(uint64_t key_size, uint64_t value_size,
			    uint64_t max_entries)
{
	const uint64_t min_entries =
		env_u64("BPFTIME_GPU_REC_MIN_ENTRIES", DEFAULT_MIN_ENTRIES);
	uint64_t mb = env_u64("BPFTIME_GPU_REC_MAX_MB", DEFAULT_MAX_MB);
	if (mb == 0 || mb > (uint64_t(1) << 20))
		mb = DEFAULT_MAX_MB;
	return geometry_for(key_size, value_size, max_entries, min_entries,
			    mb << 20);
}

nv_gpu_record_stream_map_impl::nv_gpu_record_stream_map_impl(
	boost::interprocess::managed_shared_memory &memory, uint64_t key_size,
	uint64_t value_size, uint64_t max_entries)
	: area_buffer(memory.get_segment_manager()), pad(0),
	  value_size(value_size), max_entries(max_entries)
{
	const geometry g =
		recstream_geometry(key_size, value_size, max_entries);
	if (g.err != GEO_OK)
		throw std::invalid_argument(
			"GPU record stream: a declaration the geometry refuses");
	e = g.e;
	s = g.s;
	slot = g.slot;
	qe = g.qe;
	const uint64_t line = LINE_WORDS * 8;
	area_buffer.resize(shared_bytes(e, s) + line);
	// The segment is mapped page aligned in every process, so the same
	// offset aligns the area to a line everywhere.
	const uint64_t at = (uint64_t)(uintptr_t)area_buffer.data();
	pad = (line - at % line) % line;
	std::memset(words(), 0, shared_bytes(e, s));
	*word(MH_MAGIC) = AREA_MAGIC;
	*word(MH_GEOMETRY) = bpftime_recstream::geometry_word(e, s);
	*word(MH_E) = e;
	*word(MH_S) = s;
	*word(MH_QE) = qe;
	*word(MH_LOWERED) = g.lowered ? 1 : 0;
	{
		std::random_device rd;
		*word(MH_GENERATION) = ((uint64_t)rd() << 32 | rd()) | 1;
	}
	status_store(SW_GEOMETRY, bpftime_recstream::geometry_word(e, s));
	SPDLOG_INFO(
		"GPU record stream map (1534): value_size={}, max_entries={}, E={}{}, queue {} entries, {} bytes shared",
		value_size, max_entries, e,
		g.lowered ? " (floor lowered to the byte cap)" : "", qe,
		shared_bytes(e, s));
}

void *nv_gpu_record_stream_map_impl::elem_lookup(const void *key)
{
	const uint32_t k = *(const uint32_t *)key;
	if (k < STATUS_KEY_BASE || k - STATUS_KEY_BASE >= NUM_STATUS_WORDS) {
		errno = ENOENT;
		return nullptr;
	}
	const uint32_t w = k - STATUS_KEY_BASE;
	// pairs with the agent's release increment after a pass's words
	(void)__atomic_load_n(word(PH_STATUS + SW_DELIVERIES),
			      __ATOMIC_ACQUIRE);
	const uint64_t v = w == SW_STATE ? state_word() : status_load(w);
	uint8_t *out = percpu_userspace_buffer(value_size);
	std::memset(out, 0, value_size);
	std::memcpy(out, &v, sizeof(v));
	return out;
}

long nv_gpu_record_stream_map_impl::elem_update(const void *, const void *,
						uint64_t)
{
	// the GPU writes the stream; the status words are the agent's
	errno = EPERM;
	return -1;
}

long nv_gpu_record_stream_map_impl::elem_delete(const void *)
{
	errno = EPERM;
	return -1;
}

int nv_gpu_record_stream_map_impl::map_get_next_key(const void *, void *)
{
	errno = ENOTSUP;
	return -1;
}

uint64_t nv_gpu_record_stream_map_impl::state_word()
{
	const uint64_t st =
		__atomic_load_n(word(PH_STATUS + SW_STATE), __ATOMIC_ACQUIRE);
	const uint64_t pid = __atomic_load_n(word(PH_STATUS + SW_OWNER_PID),
					     __ATOMIC_ACQUIRE);
	if (pid == 0 || st != ST_LIVE || pid_alive(pid))
		return st;
	// gone: only if the owner did not exit cleanly meanwhile
	const uint64_t st2 =
		__atomic_load_n(word(PH_STATUS + SW_STATE), __ATOMIC_ACQUIRE);
	const uint64_t pid2 = __atomic_load_n(
		word(PH_STATUS + SW_OWNER_PID), __ATOMIC_ACQUIRE);
	if (st2 == ST_LIVE && pid2 == pid)
		return ST_DIED;
	return st2;
}

void nv_gpu_record_stream_map_impl::status_max(uint32_t w, uint64_t v)
{
	uint64_t *p = word(PH_STATUS + w);
	uint64_t cur = __atomic_load_n(p, __ATOMIC_RELAXED);
	while (cur < v && !__atomic_compare_exchange_n(p, &cur, v, false,
							__ATOMIC_RELAXED,
							__ATOMIC_RELAXED)) {
	}
}

void nv_gpu_record_stream_map_impl::publish_status()
{
	__atomic_fetch_add(word(PH_STATUS + SW_DELIVERIES), 1,
			   __ATOMIC_RELEASE);
}

bool nv_gpu_record_stream_map_impl::claim_producer(uint64_t pid,
						   uint64_t *seed_epoch)
{
	uint64_t expected = 0;
	if (pid == 0 ||
	    !__atomic_compare_exchange_n(word(PH_STATUS + SW_OWNER_PID),
					 &expected, pid, false,
					 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return false;
	if (seed_epoch)
		*seed_epoch = __atomic_load_n(word(PH_LAST_EPOCH),
					      __ATOMIC_ACQUIRE) +
			      1;
	status_store(SW_OPEN, 0);
	status_store(SW_PENDING, 0);
	status_store(SW_READER_STATE, RD_RUNNING);
	status_store(SW_EXIT_DELIVERY, 0);
	__atomic_store_n(word(PH_STATUS + SW_STATE), (uint64_t)ST_LIVE,
			 __ATOMIC_RELEASE);
	publish_status();
	return true;
}

bool nv_gpu_record_stream_map_impl::release_producer(uint64_t pid,
						     uint64_t last_epoch)
{
	if (pid == 0 || __atomic_load_n(word(PH_STATUS + SW_OWNER_PID),
					__ATOMIC_ACQUIRE) != pid)
		return false;
	__atomic_store_n(word(PH_STATUS + SW_STATE), (uint64_t)ST_EXITED,
			 __ATOMIC_RELEASE);
	__atomic_store_n(word(PH_LAST_EPOCH), last_epoch, __ATOMIC_RELEASE);
	publish_status();
	uint64_t expected = pid;
	return __atomic_compare_exchange_n(word(PH_STATUS + SW_OWNER_PID),
					   &expected, 0, false,
					   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void nv_gpu_record_stream_map_impl::write_entry(uint64_t pos, uint64_t header,
						const void *record,
						uint64_t record_words)
{
	uint8_t *p = entry_at(pos);
	const uint64_t bytes = record_words * 8 <= s ? record_words * 8 : s;
	std::memcpy(p, &header, 8);
	std::memcpy(p + 8, record, bytes);
	std::memset(p + 8 + bytes, 0, s - bytes);
}

int nv_gpu_record_stream_map_impl::claim_consumer(uint64_t pid)
{
	uint64_t *c = word(MH_CONSUMER);
	uint64_t cur = __atomic_load_n(c, __ATOMIC_ACQUIRE);
	for (;;) {
		if (cur == pid)
			return 0;
		if (cur != 0 && pid_alive(cur))
			return EBUSY;
		// free, or its holder is gone: take it
		if (__atomic_compare_exchange_n(c, &cur, pid, false,
						__ATOMIC_ACQ_REL,
						__ATOMIC_ACQUIRE)) {
			if (cur != 0)
				SPDLOG_INFO(
					"GPU record stream: consumer {} took the claim of {}, which is gone",
					pid, cur);
			return 0;
		}
	}
}

void nv_gpu_record_stream_map_impl::release_consumer(uint64_t pid)
{
	uint64_t expected = pid;
	__atomic_compare_exchange_n(word(MH_CONSUMER), &expected, 0, false,
				    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

int64_t nv_gpu_record_stream_map_impl::poll_batches(uint64_t pid,
						    batch_fn fn, void *ctx,
						    uint64_t max_records)
{
	if (const int err = claim_consumer(pid); err != 0) {
		errno = err;
		return -1;
	}
	// the claim is the process's: its threads take turns (two walks from
	// the same cons_pos would hand the same entries over twice). A
	// callback must not poll.
	static std::mutex consumers;
	std::lock_guard<std::mutex> one_at_a_time(consumers);
	const uint64_t prod =
		__atomic_load_n(word(PH_PROD_POS), __ATOMIC_ACQUIRE);
	uint64_t cons = __atomic_load_n(word(PH_CONS_POS), __ATOMIC_ACQUIRE);
	if (max_records == 0)
		max_records = UINT64_MAX;
	uint64_t handed = 0;
	while (cons < prod && handed < max_records) {
		const uint64_t h0 = *(const uint64_t *)entry_at(cons);
		uint64_t limit = prod - cons;
		if (limit > max_records - handed)
			limit = max_records - handed;
		if (limit > qe - cons % qe)
			limit = qe - cons % qe; // no batch wraps the end
		uint64_t n = 1;
		const uint64_t key = h0 & ~QH_INDEX_MASK; // epoch, LATE, words
		while (n < limit &&
		       (*(const uint64_t *)entry_at(cons + n) & ~QH_INDEX_MASK) ==
			       key)
			n++;
		bpftime_gpu_stream_batch b{};
		b.epoch = entry_epoch(h0);
		b.first_idx = (uint32_t)entry_index(h0);
		b.count = (uint32_t)n;
		b.rec_bytes = (uint32_t)(entry_words(h0) * 8);
		b.flags = entry_late(h0) ? BPFTIME_GPU_STREAM_LATE : 0;
		b.data = entry_at(cons);
		const int rc = fn(ctx, &b);
		cons += n;
		__atomic_store_n(word(PH_CONS_POS), cons, __ATOMIC_RELEASE);
		status_add(SW_CONSUMED, n);
		handed += n;
		if (rc != 0)
			break;
	}
	return (int64_t)handed;
}

uint64_t nv_gpu_record_stream_map_impl::drops_and_losses()
{
	static const uint32_t ws[] = { SW_DROP_FULL,
				       SW_DROP_CLOSED,
				       SW_DROP_SIZE,
				       SW_DROP_ALIGN,
				       SW_DROP_UNROUTED,
				       SW_DROP_NO_ROOM,
				       SW_DROP_EXIT_QUEUE_FULL,
				       SW_LOST_PENDING_AT_EXIT,
				       SW_DROP_NORING,
				       SW_NORING_SIZE,
				       SW_NORING_ALIGN,
				       SW_NORING_UNROUTED };
	uint64_t sum = 0;
	for (uint32_t w : ws)
		sum += status_load(w);
	return sum;
}

int64_t nv_gpu_record_stream_map_impl::poll_records(
	uint64_t pid, void (*fn)(const void *, uint64_t, void *), void *ctx)
{
	struct adapter {
		void (*fn)(const void *, uint64_t, void *);
		void *ctx;
		uint64_t slot;
	} a{ fn, ctx, slot };
	const int64_t n = poll_batches(
		pid,
		[](void *p, const bpftime_gpu_stream_batch *b) -> int {
			auto *a = (adapter *)p;
			for (uint32_t i = 0; i < b->count; i++)
				a->fn((const uint8_t *)b->data + i * a->slot +
					      8,
				      b->rec_bytes, a->ctx);
			return 0;
		},
		&a, 0);
	if (n < 0)
		return n;
	// What the callback cannot carry, as today's 1527 poll does: a line
	// when drops grew, and one when the owner died.
	(void)__atomic_load_n(word(PH_STATUS + SW_DELIVERIES),
			      __ATOMIC_ACQUIRE);
	const uint64_t drops = drops_and_losses();
	const uint64_t seen = *word(MH_SHIM_DROPS_SEEN);
	if (drops != seen) {
		*word(MH_SHIM_DROPS_SEEN) = drops;
		if (drops > seen)
			SPDLOG_WARN(
				"GPU record stream: {} records dropped or lost since the last poll (status words: DROP_FULL {}, DROP_CLOSED {}, LOST_PENDING_AT_EXIT {}, ...)",
				drops - seen, status_load(SW_DROP_FULL),
				status_load(SW_DROP_CLOSED),
				status_load(SW_LOST_PENDING_AT_EXIT));
	}
	const uint64_t st = state_word();
	if (st != *word(MH_SHIM_STATE_SEEN)) {
		*word(MH_SHIM_STATE_SEEN) = st;
		if (st == ST_DIED)
			SPDLOG_WARN(
				"GPU record stream: the producer process {} is gone without a clean exit",
				status_load(SW_OWNER_PID));
	}
	return n;
}
} // namespace bpftime
