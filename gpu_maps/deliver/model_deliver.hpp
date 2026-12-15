#ifndef BPFTIME_GPU_MAPS_MODEL_DELIVER_HPP
#define BPFTIME_GPU_MAPS_MODEL_DELIVER_HPP
// The delivery of the sum array (1531), the per-thread array (1532) and
// the device hash map (1533): one thread, one stream, one schedule (plan
// gpu/extract-plan-20261214, step X4; moved from
// runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp, whose comments describe
// it). A snapshot kernel reads each word with ld.relaxed.gpu (morally
// strong with the programs' gpu-scope atomic adds) and sums the shards into
// pinned staging that only it writes; after a successful query of its
// stream the thread copies staging into the host's values. Deliveries
// follow the application's synchronizations (the host's listener) and an
// exit delivery (at exit) is best effort.
#include "model_store.hpp"
#include "cuda.h"
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace bpftime_gpu_maps::model
{
// The device hash map as the delivery sees it (step X4; the map itself
// stays with its host until step X5): the calls the delivery loop makes on
// it. bpftime: an adapter over nv_gpu_device_hash_map_impl.
class hash_target {
    public:
	virtual ~hash_target() = default;
	// false when this process lost the map's claim (no more deliveries)
	virtual bool still_holds_claim() = 0;
	// the test hook between the count read and the directory read
	virtual void delivery_count_read_hook(uint64_t count) = 0;
	virtual void
	apply_rows(const std::vector<std::pair<uint64_t, uint64_t>> &live,
		   const uint64_t *rows, uint64_t n, const uint64_t *tail) = 0;
	virtual void apply_delivery(const uint8_t *staging) = 0;
	virtual bool
	mirror_live_rows(std::vector<std::pair<uint64_t, uint64_t>> &out) = 0;
	virtual uint64_t *status_word(uint64_t i) = 0;
	virtual void finish_delivery() = 0;
};

// This process's device copy of a 1531/1532 map (made, zeroed and
// registered for delivery at the first call; 0 when it cannot be made or
// another live process owns the map). The map's buffers must stay at
// these addresses while the process uses the copy (bpftime: the handler's
// reference).
CUdeviceptr device_array_copy(const array_view &map);
// Registers a device hash map's block for delivery (the target must live
// as long as the process). False when it cannot be registered.
bool register_device_hash(hash_target *map, CUdeviceptr block,
			  uint64_t max_entries, uint64_t shards,
			  uint64_t *companion);
// One delivery of every registered map now, on the calling thread; final
// marks the maps' status. Returns the number of maps delivered.
int deliver_now(bool final);
// Tests (as before the move).
size_t registered_hash_count_for_test();
void set_devhash_count_after_snapshot_for_test(bool on);
uint64_t devhash_skipped_deliveries_for_test();
void set_devhash_delivery_failures_for_test(bool module, bool registration);
const char *hash_snapshot_ptx_for_test();
bool hash_snapshot_for_test(uint64_t block, uint64_t max_entries,
			    uint64_t shards, uint64_t staging);
} // namespace bpftime_gpu_maps::model
#endif
