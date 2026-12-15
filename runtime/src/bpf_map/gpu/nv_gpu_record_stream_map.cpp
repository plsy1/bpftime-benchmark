#include "nv_gpu_record_stream_map.hpp"
#include "nv_gpu_record_stream_agent.hpp"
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
using namespace bpftime_gpu_maps::recstream;

static_assert(sizeof(bpftime_gpu_stream_batch) ==
			      sizeof(bpftime_gpu_maps::recstream::record_batch) &&
		      BPFTIME_GPU_STREAM_LATE ==
			      bpftime_gpu_maps::recstream::RECORD_BATCH_LATE,
	      "bpftime's batch is the layer's");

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
	recstream_agent::install_host();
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

int64_t nv_gpu_record_stream_map_impl::poll_batches(uint64_t pid,
						    batch_fn fn, void *ctx,
						    uint64_t max_records)
{
	recstream_agent::install_host(); // as claim_consumer
	// the layer's batch, handed over as bpftime's (same layout)
	struct thunk {
		batch_fn fn;
		void *ctx;
	} t{ fn, ctx };
	return view().poll_batches(
		pid,
		[](void *p, const bpftime_gpu_maps::recstream::record_batch *b)
			-> int {
			auto *t = (thunk *)p;
			bpftime_gpu_stream_batch out;
			out.epoch = b->epoch;
			out.first_idx = b->first_idx;
			out.count = b->count;
			out.rec_bytes = b->rec_bytes;
			out.flags = b->flags;
			out.data = b->data;
			return t->fn(t->ctx, &out);
		},
		&t, max_records);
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
