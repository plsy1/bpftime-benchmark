#ifndef _NV_GPU_RECORD_STREAM_MAP_HPP
#define _NV_GPU_RECORD_STREAM_MAP_HPP
// The record stream (1534, BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP; stage one,
// results gpu/rec-design-20261129, STAGE1.md sections 2, 5, 7, 8). GPU
// probes write records with bpf_perf_event_output into device buffers
// (trampoline/gpu_recstream_layout.h); the agent of the one process that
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
#include "trampoline/gpu_recstream_layout.h"
#include <cstdint>

namespace bpftime
{
static_assert((int)bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP ==
		      (int)bpftime_recstream::TYPE_ID,
	      "the type number of the layout");

// The geometry of a declaration as the syscall server computes it: the
// floor BPFTIME_GPU_REC_MIN_ENTRIES (default 32,768) and the byte cap
// BPFTIME_GPU_REC_MAX_MB (default 64) from this process's environment.
bpftime_recstream::geometry recstream_geometry(uint64_t key_size,
					       uint64_t value_size,
					       uint64_t max_entries);

class nv_gpu_record_stream_map_impl {
    public:
	// Words of the two headers (u64 indices from the area's start).
	static constexpr uint64_t LINE_WORDS = 16; // 128 B
	enum : uint64_t {
		MH_MAGIC = 0,
		MH_GEOMETRY = 1,
		MH_E = 2,
		MH_S = 3,
		MH_QE = 4,
		MH_LOWERED = 5, // the floor did not fit the byte cap
		// random per map: an agent's block cache keys on (object,
		// generation), a new map at an old object's address is another
		MH_GENERATION = 6,
		MH_CONSUMER = LINE_WORDS, // the consumer's pid (0: none)
		// the per-record shim's last-seen counts (the claim's holder
		// writes them)
		MH_SHIM_DROPS_SEEN = LINE_WORDS + 1,
		MH_SHIM_STATE_SEEN = LINE_WORDS + 2,
		PH = bpftime_recstream::MAP_HEADER_BYTES / 8,
		PH_PROD_POS = PH,
		PH_CONS_POS = PH + LINE_WORDS,
		PH_LAST_EPOCH = PH + 2 * LINE_WORDS,
		PH_STATUS = PH + 3 * LINE_WORDS,
		QUEUE_WORD = PH + bpftime_recstream::PRODUCER_HEADER_BYTES / 8
	};
	static_assert(PH_STATUS + bpftime_recstream::NUM_STATUS_WORDS <=
			      QUEUE_WORD,
		      "the status words fit the producer header");
	static constexpr uint64_t AREA_MAGIC = 0x6d73724334353331ull;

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
	// Throws std::invalid_argument for a declaration recstream_geometry
	// refuses (check_map_attr refused it first).
	nv_gpu_record_stream_map_impl(
		boost::interprocess::managed_shared_memory &memory,
		uint64_t key_size, uint64_t value_size, uint64_t max_entries);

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
		return words()[MH_GENERATION];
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

	// ---- status words
	// STATE as a lookup reports it: DIED for a LIVE owner kill(pid, 0)
	// reports gone, when STATE and OWNER_PID still hold the same values
	// after the probe (nothing is stored)
	uint64_t state_word();
	uint64_t status_load(uint32_t w)
	{
		return __atomic_load_n(word(PH_STATUS + w), __ATOMIC_RELAXED);
	}
	// The owner's agent (or, for the map-level words, any producer
	// process) at a consumed pass: relaxed stores and adds, then
	// publish_status.
	void status_store(uint32_t w, uint64_t v)
	{
		__atomic_store_n(word(PH_STATUS + w), v, __ATOMIC_RELAXED);
	}
	void status_add(uint32_t w, uint64_t d)
	{
		__atomic_fetch_add(word(PH_STATUS + w), d, __ATOMIC_RELAXED);
	}
	void status_max(uint32_t w, uint64_t v);
	// DELIVERIES + 1 (release): the words stored before it are seen by a
	// lookup that sees the new count
	void publish_status();

	// ---- the producer (the owning process's agent)
	// The claim: OWNER_PID 0 -> pid. On success: the gauges (OPEN,
	// PENDING), READER_STATE and EXIT_DELIVERY start at 0, STATE = LIVE,
	// and *seed_epoch = the last clean exit's epoch + 1 (1 for the first
	// owner), from which the agent's device epoch starts. The cumulative
	// words are kept: a new owner adds to them.
	bool claim_producer(uint64_t pid, uint64_t *seed_epoch);
	// A clean exit of the owner: STATE = EXITED, the last epoch, then
	// OWNER_PID pid -> 0. False (nothing changed) when pid is not the
	// owner.
	bool release_producer(uint64_t pid, uint64_t last_epoch);
	// The owner's position (the next entry it writes) and the consumer's.
	uint64_t producer_position()
	{
		return __atomic_load_n(word(PH_PROD_POS), __ATOMIC_RELAXED);
	}
	uint64_t consumer_position()
	{
		return __atomic_load_n(word(PH_CONS_POS), __ATOMIC_ACQUIRE);
	}
	uint8_t *entry_at(uint64_t pos)
	{
		return (uint8_t *)word(QUEUE_WORD) + (pos % qe) * slot;
	}
	// Writes entry pos: the header word, the record's words, zeros to S.
	void write_entry(uint64_t pos, uint64_t header, const void *record,
			 uint64_t record_words);
	// prod_pos = pos (release): entries before pos are the consumer's.
	void publish_entries(uint64_t pos)
	{
		__atomic_store_n(word(PH_PROD_POS), pos, __ATOMIC_RELEASE);
	}

	// ---- the consumer
	// The consumer claim for pid: 0, or EBUSY (another live consumer).
	int claim_consumer(uint64_t pid);
	// Gives pid's consumer claim back (no effect for another pid).
	void release_consumer(uint64_t pid);
	uint64_t consumer_pid()
	{
		return __atomic_load_n(word(MH_CONSUMER), __ATOMIC_ACQUIRE);
	}
	// Whether entries wait to be handed over.
	bool has_entries()
	{
		return __atomic_load_n(word(PH_PROD_POS), __ATOMIC_ACQUIRE) !=
		       __atomic_load_n(word(PH_CONS_POS), __ATOMIC_ACQUIRE);
	}
	// One walk of the queue for pid (claimed first): batches of
	// consecutive entries of one epoch, one size and one LATE flag, not
	// wrapping the queue's end, up to max_records records (0: no limit);
	// cons_pos is released and CONSUMED added after each callback. A
	// callback that returns non-zero ends the walk after its batch. The
	// process's threads walk one at a time; a callback must not poll.
	// Returns the records handed over, or -1 with errno EBUSY.
	int64_t poll_batches(uint64_t pid, batch_fn fn, void *ctx,
			     uint64_t max_records);
	// The old symbol's shim: fn(record, record bytes, ctx) once per
	// record, all entries; one warning per call when a drop or loss word
	// advanced since the shim's last call, and one when the owner died.
	int64_t poll_records(uint64_t pid,
			     void (*fn)(const void *, uint64_t, void *),
			     void *ctx);
	// The drop and loss words the shim watches, summed.
	uint64_t drops_and_losses();
};
} // namespace bpftime

#endif
