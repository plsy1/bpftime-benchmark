#ifndef _NV_GPU_MODEL_MAPS_HPP
#define _NV_GPU_MODEL_MAPS_HPP
// Maps of the per-thread map model (prototype, branch proto/map-model).
//
// 1530 thread-local array: each GPU thread's own copy lives in its local
// memory (a kernel-scope .local the agent's routing adds to every probed
// kernel, zeroed when the kernel starts). Nothing is stored here: the object
// only describes the map, and the CPU sees no values (lookups: ENOENT).
//
// 1531 sum array and 1532 device per-thread array: u64 words in device
// memory, which GPU programs may change with 64-bit atomic adds only (XADD).
// The agent copies them into this object's shared values (delivery):
//   1531: max_entries values, each word summed over the (SM, lane) shards
//         the GPU spread its adds over;
//   1532: a value per key and thread ([key][thread]), as 1502/1512, but
//         the thread numbered warp-adjacent since plan step S1 (12-09): the
//         block's linear number x the block size + the thread's linear
//         number in its block, x fastest (for one-dimensional launches
//         blockIdx.x x blockDim.x + threadIdx.x, as before).
// A lookup of key max_entries + i returns status word i (below).
#include "bpf_map/map_common_def.hpp"
#include "cuda.h"
#include <cstdint>

namespace bpftime
{
class nv_gpu_thread_local_map_impl {
	uint64_t value_size;
	uint64_t max_entries;

    public:
	const static bool should_lock = false;
	nv_gpu_thread_local_map_impl(
		boost::interprocess::managed_shared_memory &memory,
		uint64_t value_size, uint64_t max_entries);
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
};

// Status words of 1531/1532 (key max_entries + i returns word i, then zeros
// up to a value):
//   DELIVERIES     deliveries made
//   EXIT_DELIVERY  1 when the exit delivery (atexit) ran; best effort: CUDA
//                  calls after main are undefined by the programming guide
//   OWNER_PID      the process whose agent owns the device copy
//   SYNCS_COVERED  application synchronizations the latest in-process
//                  delivery covered: the values contain every add of the
//                  kernels those synchronizations waited for
//   SYNCS_AT_EXIT  application synchronizations counted when the exit
//                  handler started; SYNCS_COVERED == SYNCS_AT_EXIT means a
//                  delivery covered the last one
//   LAUNCHES_AFTER_LAST_SYNC  probed launches the hooks noted after the
//                  application's last synchronization (at exit; graph
//                  launches are not noted): with 0 and the two above equal,
//                  the values hold every add of the noted launches
enum : uint64_t {
	GPU_MODEL_STATUS_DELIVERIES = 0,
	GPU_MODEL_STATUS_EXIT_DELIVERY = 1,
	GPU_MODEL_STATUS_OWNER_PID = 2,
	GPU_MODEL_STATUS_SYNCS_COVERED = 3,
	GPU_MODEL_STATUS_SYNCS_AT_EXIT = 4,
	GPU_MODEL_STATUS_LAUNCHES_AFTER_LAST_SYNC = 5,
	GPU_MODEL_STATUS_WORDS = 8,
};

class nv_gpu_device_array_map_impl {
	// delivered values: 1531 [key][value], 1532 [key][tid][value]
	bytes_vec data_buffer;
	// GPU_MODEL_STATUS_WORDS u64 words, plus a zeroed tail up to value_size
	bytes_vec status_buffer;
	uint64_t value_size;
	uint64_t max_entries;
	// 1532: thread indices per key; 1531: 1
	uint64_t thread_count;
	bool per_thread;
	// 1531: shards per key, set by the agent that allocated the device
	// copy (one GPU process per segment; 0 until then)
	uint64_t shards = 0;

    public:
	const static bool should_lock = false;
	nv_gpu_device_array_map_impl(
		boost::interprocess::managed_shared_memory &memory,
		uint64_t value_size, uint64_t max_entries,
		uint64_t thread_count, bool per_thread);
	void *elem_lookup(const void *key);
	long elem_update(const void *key, const void *value, uint64_t flags);
	long elem_delete(const void *key);
	int map_get_next_key(const void *key, void *next_key);

	// Agent side: the device copy (allocated and registered for delivery
	// at the first call in this process); 0 when it cannot be made.
	CUdeviceptr get_gpu_mem_buffer();
	// 1531: shards; 1532: thread indices per key
	uint64_t get_max_thread_count() const
	{
		return per_thread ? thread_count : shards;
	}
	bool is_per_thread() const
	{
		return per_thread;
	}
	uint64_t get_value_size() const
	{
		return value_size;
	}
	uint64_t get_max_entries() const
	{
		return max_entries;
	}
	// bytes of the CPU's copy (all keys)
	uint64_t host_bytes() const
	{
		return data_buffer.size();
	}
	uint64_t *host_words()
	{
		return (uint64_t *)data_buffer.data();
	}
	uint64_t status_slot_bytes() const
	{
		return thread_count * value_size;
	}
	uint64_t *status_word(uint64_t i)
	{
		return (uint64_t *)(status_buffer.data() +
				    i * status_slot_bytes());
	}
	void set_shards(uint64_t s)
	{
		shards = s;
	}
};

class nv_gpu_device_hash_map_impl;

namespace gpu_model
{
// Delivery (agent): copies every registered device array into its shared
// values, from a thread of its own (relaxed capture mode, own non-blocking
// stream): a snapshot kernel reads each word with ld.relaxed.gpu (morally
// strong with the programs' gpu-scope atomic adds: no data race, PTX ISA
// 8.7) and sums the shards into pinned staging memory that only it writes;
// after a successful query of its stream the thread copies the staging
// buffer into the shared values. Deliveries follow the application's
// synchronizations (agent hooks), so the latest one covers every kernel
// they waited for (status SYNCS_COVERED). An exit delivery (atexit) is
// best effort (status EXIT_DELIVERY).
void register_device_array(nv_gpu_device_array_map_impl *map,
			   CUdeviceptr device, uint64_t entries,
			   uint64_t shards, uint64_t words_per_entry);
// One delivery of every registered map now, on the calling thread; final
// marks the maps' status. Returns the number of maps delivered.
int deliver_now(bool final);
// Delivery of a device hash map (1533; plan S5): every snapshot runs while
// this process still holds the map's claim, then writes the mirror
// (apply_delivery), the status words and the companion's values (D12;
// companion null: none). False when it cannot be registered (no staging).
bool register_device_hash(nv_gpu_device_hash_map_impl *map,
			  CUdeviceptr block, uint64_t max_entries,
			  uint64_t shards, uint64_t *companion);
// The device copy of a 1533 map (plan S5, D11a, D15): the claim, then the
// seal and the image (or the takeover's image), the block allocated and
// uploaded, the mirror seeded, the map registered for delivery, PHASE 2,
// cached; 0 when this process makes none (another owner, a seal that
// timed out, a failure: rolled back). Run outside map_binding_mutex.
CUdeviceptr make_device_hash_copy(nv_gpu_device_hash_map_impl *map,
				  uint64_t *companion);
// This process's copy of a 1533 map (0: none) and its shard count.
CUdeviceptr find_device_hash_copy(const nv_gpu_device_hash_map_impl *map,
				  uint64_t *shards);
// Tests: fail the copy's allocation; a function the copy calls once the
// image is made (claimed and sealed or taken over); the hash maps
// registered for delivery.
void set_devhash_copy_failure_for_test(bool fail);
void set_devhash_copy_hook_for_test(void (*hook)(nv_gpu_device_hash_map_impl *));
size_t registered_hash_count_for_test();
// Tests: fail the hash snapshot module's load, or a hash registration.
void set_devhash_delivery_failures_for_test(bool module, bool registration);
// Plan step S7, tests: the control (the count recorded at a full delivery
// read after its directory read), and the deliveries that skipped the
// directory, over the registered hash maps.
void set_devhash_count_after_snapshot_for_test(bool on);
uint64_t devhash_skipped_deliveries_for_test();
// The device hash map's snapshot (plan S4; the delivery uses it from S5):
// its PTX, and one launch of it in the current context over a block
// (device address) into staging (a device-visible address), synchronized;
// false on a CUDA error. Tests.
const char *hash_snapshot_ptx_for_test();
bool hash_snapshot_for_test(uint64_t block, uint64_t max_entries,
			    uint64_t shards, uint64_t staging);
} // namespace gpu_model
} // namespace bpftime

#endif
