#ifndef _NV_GPU_RECORD_STREAM_MAP_HPP
#define _NV_GPU_RECORD_STREAM_MAP_HPP
// The record stream (1534, BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP; stage one,
// results gpu/rec-design-20261129, STAGE1.md sections 2, 5, 7, 8). GPU
// probes write records with bpf_perf_event_output into device buffers
// (gpu_maps/layout/gpu_recstream_layout.h); the agent of the one process that
// owns the map moves them into this object's queue; one consumer takes them
// with the batch poll or the old per-record symbol. This object is the
// shared side, made by the syscall server at creation from the declaration
// alone (no CUDA call):
//
//   map header (4,096 B)       magic, geometry, the consumer's claim, the
//                              per-record shim's last-seen counts
//   producer header (4,096 B)  prod_pos and cons_pos (positions in entries,
//                              each alone on its line), the last epoch of a
//                              clean exit, the status words
//   queue                      QE = 2 E entries of SLOT = 8 + S bytes: one
//                              header word (make_entry_header), the record,
//                              zeros to S
//
// The status words are 8-byte words (SPEC 7.2): a lookup of key
// STATUS_KEY_BASE + w copies word w into a per-thread buffer of value_size
// bytes, zero-filled, after an acquire load of DELIVERIES, which the agent
// release-increments after storing a pass's words. STATE's lookup probes
// the owner (STAGE1 section 7). Update and delete are EPERM, get_next_key
// ENOTSUP, other keys ENOENT.
//
// One producer (the owner, OWNER_PID: a compare-and-swap 0 -> pid, given
// back only by the owner's own compare-and-swap at a clean exit; no
// takeover of a dead owner), single producer and single consumer queue: the
// owner writes entries, then one release store of prod_pos per pass; the
// consumer acquires prod_pos, hands entries over, then release-stores
// cons_pos after each callback. One consumer (a compare-and-swap of its
// pid; a holder kill(pid, 0) reports gone is taken over).
#include "bpf_map/map_common_def.hpp"
#include "bpftime_shm.hpp"
#include "gpu_recstream_layout.h"
#include "recstream_store.hpp"
#include <cstdint>

namespace bpftime
{
static_assert((int)bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP ==
		      (int)bpftime_recstream::TYPE_ID,
	      "the type number of the layout");

namespace recstream_agent
{
// Sets bpftime as the layer's host, once per process
// (nv_gpu_record_stream_agent.cpp).
void install_host();
} // namespace recstream_agent

// The geometry of a declaration as the syscall server computes it: the
// floor BPFTIME_GPU_REC_MIN_ENTRIES (default 32,768) and the byte cap
// BPFTIME_GPU_REC_MAX_MB (default 64) from this process's environment.
bpftime_recstream::geometry recstream_geometry(uint64_t key_size,
					       uint64_t value_size,
					       uint64_t max_entries);

// The bpftime side of a record stream map: the area in the shared segment
// (the layer's layout, gpu_maps/store/recstream_store.hpp), the bpf()
// semantics (status words through lookups; update and delete EPERM), the
// per-record shim and its warnings. Every operation on the area is the
// layer's (view()); the methods below forward to it.
class nv_gpu_record_stream_map_impl {
    public:
	static constexpr uint64_t LINE_WORDS =
		bpftime_gpu_maps::recstream::LINE_WORDS;
	static constexpr uint64_t AREA_MAGIC =
		bpftime_gpu_maps::recstream::AREA_MAGIC;

	// What the producer side of a batch poll hands over (bpftime_shm.hpp).
	using batch_fn = int (*)(void *ctx,
				 const bpftime_gpu_stream_batch *batch);

    private:
	bytes_vec area_buffer; // the area, plus up to a line to align it
	uint64_t pad; // the area's offset in area_buffer (a line boundary)
	uint64_t value_size;
	uint64_t max_entries;
	uint64_t e, s, slot, qe;

	uint64_t *words()
	{
		return (uint64_t *)(area_buffer.data() + pad);
	}
	const uint64_t *words() const
	{
		return (const uint64_t *)(area_buffer.data() + pad);
	}
	uint64_t *word(uint64_t i)
	{
		return words() + i;
	}

    public:
	const static bool should_lock = false;
	// Map flag of the wait-when-full mode (gpu_maps: gpu_recwait_layout.h):
	// a record the stream has no room for goes to an overflow channel that
	// waits for the consumer instead of dropping.
	static constexpr uint64_t F_WAIT = uint64_t(1) << 30;
	// its status words: lookups of STATUS_KEY_BASE + WAIT_STATUS_KEYS + w
	static constexpr uint32_t WAIT_STATUS_KEYS = 0x100;
	// Throws std::invalid_argument for a declaration recstream_geometry
	// refuses (check_map_attr refused it first).
	nv_gpu_record_stream_map_impl(
		boost::interprocess::managed_shared_memory &memory,
		uint64_t key_size, uint64_t value_size, uint64_t max_entries,
		uint64_t map_flags = 0);

	void *elem_lookup(const void *key);
	long elem_update(const void *key, const void *value, uint64_t flags);
	long elem_delete(const void *key);
	int map_get_next_key(const void *key, void *next_key);

	uint64_t get_value_size() const
	{
		return value_size;
	}
	uint64_t get_max_entries() const
	{
		return max_entries;
	}
	uint64_t entries() const
	{
		return e;
	}
	uint64_t record_size() const
	{
		return s;
	}
	uint64_t slot_bytes() const
	{
		return slot;
	}
	uint64_t queue_entries() const
	{
		return qe;
	}
	uint64_t generation() const
	{
		return words()[bpftime_gpu_maps::recstream::MH_GENERATION];
	}
	// the geometry word (STAGE1 section 8, GEOMETRY)
	uint64_t geometry_word() const
	{
		return bpftime_recstream::geometry_word(e, s);
	}
	// The area's start (tests: its alignment).
	const uint8_t *area_for_test() const
	{
		return (const uint8_t *)words();
	}
	// The layer's view of the area at this process's address.
	bpftime_gpu_maps::recstream::area_view view()
	{
		return bpftime_gpu_maps::recstream::area_view(words(), e, s,
							      slot, qe);
	}

	// ---- the layer's operations (recstream_store.hpp says what each does)
	uint64_t state_word()
	{
		return view().state_word();
	}
	uint64_t status_load(uint32_t w)
	{
		return view().status_load(w);
	}
	void status_store(uint32_t w, uint64_t v)
	{
		view().status_store(w, v);
	}
	void status_add(uint32_t w, uint64_t d)
	{
		view().status_add(w, d);
	}
	void status_max(uint32_t w, uint64_t v)
	{
		view().status_max(w, v);
	}
	void publish_status()
	{
		view().publish_status();
	}
	bool claim_producer(uint64_t pid, uint64_t *seed_epoch)
	{
		return view().claim_producer(pid, seed_epoch);
	}
	bool release_producer(uint64_t pid, uint64_t last_epoch)
	{
		return view().release_producer(pid, last_epoch);
	}
	uint64_t producer_position()
	{
		return view().producer_position();
	}
	uint64_t consumer_position()
	{
		return view().consumer_position();
	}
	uint8_t *entry_at(uint64_t pos)
	{
		return view().entry_at(pos);
	}
	void write_entry(uint64_t pos, uint64_t header, const void *record,
			 uint64_t record_words)
	{
		view().write_entry(pos, header, record, record_words);
	}
	void publish_entries(uint64_t pos)
	{
		view().publish_entries(pos);
	}
	int claim_consumer(uint64_t pid)
	{
		// a reader process may never have made the map or a block: the
		// store's diagnostics need the host here too
		recstream_agent::install_host();
		return view().claim_consumer(pid);
	}
	void release_consumer(uint64_t pid)
	{
		view().release_consumer(pid);
	}
	uint64_t consumer_pid()
	{
		return view().consumer_pid();
	}
	bool has_entries()
	{
		return view().has_entries();
	}
	int64_t poll_batches(uint64_t pid, batch_fn fn, void *ctx,
			     uint64_t max_records);
	// The old symbol's shim: fn(record, record bytes, ctx) once per
	// record, all entries; one warning per call when a drop or loss word
	// advanced since the shim's last call, and one when the owner died.
	int64_t poll_records(uint64_t pid,
			     void (*fn)(const void *, uint64_t, void *),
			     void *ctx);
	uint64_t drops_and_losses()
	{
		return view().drops_and_losses();
	}
};
} // namespace bpftime

#endif
