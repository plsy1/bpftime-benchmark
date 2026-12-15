// libgpu_maps_stream_c.so (gpu_maps_c.h): a record stream in a host's own
// process. The area is formatted as bpftime's map object formats it
// (runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp), then the device
// block and the delivery come from gpu_maps/deliver.
#include "gpu_maps_c.h"
#include "gpu_maps_host.h"
#include "gpu_maps_log.hpp"
#include "recstream_deliver.hpp"
#include <cstdlib>
#include <cstring>
#include <random>
#include <unistd.h>

using namespace bpftime_recstream;
using namespace bpftime_gpu_maps::recstream;

struct gpu_maps_c_stream {
	void *area;
	uint64_t e, s, slot, qe;
	area_view view() const
	{
		return area_view(area, e, s, slot, qe);
	}
};

extern "C" struct gpu_maps_c_stream *
gpu_maps_c_stream_open(uint64_t record_bytes, uint64_t min_entries,
		       uint64_t max_mb, uint64_t *base, uint64_t *packed)
{
	try {
		if (min_entries == 0)
			min_entries = DEFAULT_MIN_ENTRIES;
		if (max_mb == 0 || max_mb > (uint64_t(1) << 20))
			max_mb = DEFAULT_MAX_MB;
		const geometry g = geometry_for(4, record_bytes, 1, min_entries,
						max_mb << 20);
		if (g.err != GEO_OK) {
			GPU_MAPS_ERROR("GPU record stream: a declaration the geometry refuses (record {} bytes)",
				       record_bytes);
			return nullptr;
		}
		const uint64_t bytes = shared_bytes(g.e, g.s);
		void *area = std::aligned_alloc(4096, (bytes + 4095) / 4096 * 4096);
		if (!area)
			return nullptr;
		std::memset(area, 0, bytes);
		uint64_t *w = (uint64_t *)area;
		w[MH_MAGIC] = AREA_MAGIC;
		w[MH_GEOMETRY] = geometry_word(g.e, g.s);
		w[MH_E] = g.e;
		w[MH_S] = g.s;
		w[MH_QE] = g.qe;
		w[MH_LOWERED] = g.lowered ? 1 : 0;
		{
			std::random_device rd;
			w[MH_GENERATION] = ((uint64_t)rd() << 32 | rd()) | 1;
		}
		auto *st = new gpu_maps_c_stream{ area, g.e, g.s, g.slot, g.qe };
		st->view().status_store(SW_GEOMETRY, geometry_word(g.e, g.s));
		GPU_MAPS_INFO(
			"GPU record stream (host's own): record {} bytes, E={}{}, queue {} entries, {} bytes",
			record_bytes, g.e,
			g.lowered ? " (floor lowered to the byte cap)" : "", g.qe,
			bytes);
		const CUdeviceptr block = make_block(st->view());
		uint64_t pk = 0;
		find_block((const uint64_t *)area, w[MH_GENERATION], &pk);
		if (block == 0)
			return nullptr; // the area stays (the delivery may hold it)
		if (base)
			*base = (uint64_t)block;
		if (packed)
			*packed = pk;
		return st;
	} catch (...) {
		return nullptr;
	}
}

extern "C" void gpu_maps_c_set_host(const struct gpu_maps_host *host)
{
	gpu_maps_set_host(host);
}

extern "C" int64_t
gpu_maps_c_stream_poll(struct gpu_maps_c_stream *s,
		       int (*fn)(void *, const struct gpu_maps_c_batch *),
		       void *ctx, uint64_t max_records)
{
	struct thunk {
		int (*fn)(void *, const struct gpu_maps_c_batch *);
		void *ctx;
	} t{ fn, ctx };
	return s->view().poll_batches(
		(uint64_t)getpid(),
		[](void *p, const record_batch *b) -> int {
			auto *t = (thunk *)p;
			gpu_maps_c_batch c{ b->epoch,	 b->first_idx, b->count,
					    b->rec_bytes, b->flags,	b->data };
			return t->fn(t->ctx, &c);
		},
		&t, max_records);
}

extern "C" uint64_t gpu_maps_c_stream_slot_bytes(struct gpu_maps_c_stream *s)
{
	return s->slot;
}

extern "C" uint64_t gpu_maps_c_stream_entries(struct gpu_maps_c_stream *s)
{
	return s->e;
}

extern "C" uint64_t gpu_maps_c_stream_status(struct gpu_maps_c_stream *s,
					     uint32_t w)
{
	if (w == GPU_MAPS_C_DROPS)
		return s->view().drops_and_losses();
	(void)__atomic_load_n(s->view().area_words() + PH_STATUS + SW_DELIVERIES,
			      __ATOMIC_ACQUIRE);
	return s->view().status_load(w);
}
