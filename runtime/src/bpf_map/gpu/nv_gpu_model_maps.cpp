#include "nv_gpu_model_maps.hpp"
#include "nv_gpu_device_hash_map.hpp"
#include "nv_gpu_record_stream_map.hpp"
#include "model_deliver.hpp"
#include "base_attach_impl.hpp"
#include "bpftime_shm.hpp"
#include "bpftime_shm_internal.hpp"
#include "spdlog/spdlog.h"
#include "probed_launch_activity.hpp"
#include "gpu_devhash_layout.h"
#include <algorithm>
#include <signal.h>
#include <time.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <linux/bpf.h>
#include <mutex>
#include <thread>
#include <memory>
#include <utility>
#include <vector>
#include <unistd.h>
#include <vector>

using namespace bpftime;

// ---------------------------------------------------------------- 1530

nv_gpu_thread_local_map_impl::nv_gpu_thread_local_map_impl(
	boost::interprocess::managed_shared_memory &, uint64_t value_size,
	uint64_t max_entries)
	: value_size(value_size), max_entries(max_entries)
{
}

void *nv_gpu_thread_local_map_impl::elem_lookup(const void *)
{
	// the values live in GPU threads' local memory only
	errno = ENOENT;
	return nullptr;
}

long nv_gpu_thread_local_map_impl::elem_update(const void *, const void *,
					       uint64_t)
{
	errno = EINVAL;
	return -1;
}

long nv_gpu_thread_local_map_impl::elem_delete(const void *)
{
	errno = EINVAL;
	return -1;
}

static int array_next_key(const void *key, void *next_key, uint64_t entries)
{
	auto &next = *(uint32_t *)next_key;
	if (key == nullptr || *(const uint32_t *)key >= entries) {
		next = 0;
		return 0;
	}
	auto k = *(const uint32_t *)key;
	if (k + 1 >= entries) {
		errno = ENOENT;
		return -1;
	}
	next = k + 1;
	return 0;
}

int nv_gpu_thread_local_map_impl::map_get_next_key(const void *key,
						   void *next_key)
{
	return array_next_key(key, next_key, max_entries);
}

// ---------------------------------------------------------- 1531, 1532

nv_gpu_device_array_map_impl::nv_gpu_device_array_map_impl(
	boost::interprocess::managed_shared_memory &memory, uint64_t value_size,
	uint64_t max_entries, uint64_t thread_count, bool per_thread)
	: data_buffer(memory.get_segment_manager()),
	  status_buffer(memory.get_segment_manager()), value_size(value_size),
	  max_entries(max_entries),
	  thread_count(per_thread ? thread_count : 1), per_thread(per_thread)
{
	if (value_size == 0 || value_size % 8 != 0)
		throw std::runtime_error(
			"GPU device array maps take u64 words: value size must be a multiple of 8");
	data_buffer.resize(max_entries * this->thread_count * value_size);
	std::memset(data_buffer.data(), 0, data_buffer.size());
	// one slot per status word, each a whole value as bpf() returns it
	status_buffer.resize(GPU_MODEL_STATUS_WORDS * status_slot_bytes());
	std::memset(status_buffer.data(), 0, status_buffer.size());
	SPDLOG_INFO(
		"GPU device array map ({}): value_size={}, max_entries={}, threads per key={}, host copy {} bytes",
		per_thread ? "1532 per-thread" : "1531 sum", value_size,
		max_entries, this->thread_count, data_buffer.size());
}

void *nv_gpu_device_array_map_impl::elem_lookup(const void *key)
{
	auto k = *(const uint32_t *)key;
	// pairs with the delivery's release increment of the status
	(void)__atomic_load_n(status_word(GPU_MODEL_STATUS_DELIVERIES),
			      __ATOMIC_ACQUIRE);
	if (k >= max_entries && k < max_entries + GPU_MODEL_STATUS_WORDS)
		// status word k - max_entries, then zeros up to a value
		return status_buffer.data() +
		       (k - max_entries) * status_slot_bytes();
	if (k >= max_entries) {
		errno = ENOENT;
		return nullptr;
	}
	return data_buffer.data() + (uint64_t)k * thread_count * value_size;
}

long nv_gpu_device_array_map_impl::elem_update(const void *, const void *,
					       uint64_t)
{
	// the device copy is the map; the CPU's is a delivered copy
	errno = EPERM;
	return -1;
}

long nv_gpu_device_array_map_impl::elem_delete(const void *)
{
	errno = EINVAL;
	return -1;
}

int nv_gpu_device_array_map_impl::map_get_next_key(const void *key,
						   void *next_key)
{
	return array_next_key(key, next_key, max_entries);
}

namespace bpftime::gpu_model
{
namespace
{
// bpftime's 1533 object as the layer's hash target (step X4; step X5 moves
// the object): the calls the delivery loop makes on it.
class bpftime_hash_target final : public bpftime_gpu_maps::model::hash_target {
	nv_gpu_device_hash_map_impl *m;

    public:
	explicit bpftime_hash_target(nv_gpu_device_hash_map_impl *m) : m(m)
	{
	}
	bool still_holds_claim() override
	{
		// it takes a process-local mutex and makes system calls: no
		// probe of this thread may run inside
		attach::attach_callback_suppression_scope quiet;
		return m->still_holds_claim();
	}
	void delivery_count_read_hook(uint64_t count) override
	{
		m->delivery_count_read_hook(count);
	}
	void apply_rows(const std::vector<std::pair<uint64_t, uint64_t>> &live,
			const uint64_t *rows, uint64_t n,
			const uint64_t *tail) override
	{
		m->apply_rows(live, rows, n, tail);
	}
	void apply_delivery(const uint8_t *staging) override
	{
		m->apply_delivery(staging);
	}
	bool mirror_live_rows(
		std::vector<std::pair<uint64_t, uint64_t>> &out) override
	{
		return m->mirror_live_rows(out);
	}
	uint64_t *status_word(uint64_t i) override
	{
		return m->status_word(i);
	}
	void finish_delivery() override
	{
		m->finish_delivery();
	}
};
} // namespace

bool register_device_hash(nv_gpu_device_hash_map_impl *map,
			  CUdeviceptr block, uint64_t max_entries,
			  uint64_t shards, uint64_t *companion)
{
	recstream_agent::install_host();
	// registered for the process's life (the delivery keeps it)
	auto *t = new bpftime_hash_target(map);
	try {
		if (!bpftime_gpu_maps::model::register_device_hash(
			    t, block, max_entries, shards, companion)) {
			delete t;
			return false;
		}
	} catch (...) {
		delete t;
		throw;
	}
	return true;
}

namespace
{
// This process's device copies of 1533 maps (D11a): keyed by the object
// and its generation (a new map at an old object's address is another
// map). The mutex is held from the claim to the cache insert.
struct devhash_copy {
	const nv_gpu_device_hash_map_impl *map;
	uint64_t generation;
	CUdeviceptr block;
	uint64_t shards;
};
std::mutex devhash_copies_mutex;
std::vector<devhash_copy> devhash_copies;
std::atomic<bool> fail_devhash_copy_for_test{ false };
std::atomic<void (*)(nv_gpu_device_hash_map_impl *)> devhash_copy_hook{
	nullptr
};

// as 1531's: (SM slots, a power of two) x 32 lanes
uint64_t device_shards()
{
	CUdevice dev = 0;
	int sms = 0;
	if (cuCtxGetDevice(&dev) != CUDA_SUCCESS ||
	    cuDeviceGetAttribute(&sms, CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT,
				 dev) != CUDA_SUCCESS ||
	    sms <= 0)
		sms = 1;
	uint64_t pow2 = 1;
	while (pow2 < (uint64_t)sms)
		pow2 <<= 1;
	return pow2 * 32;
}

// The block a device copy starts from: the image's headers in the
// directory, each live slot's value in shard 0 of its row (or its single
// word), the count, the counters' totals in shard 0.
std::vector<uint64_t> block_of(const bpftime_devhash::layout &l,
			       const devhash_image &img)
{
	std::vector<uint64_t> b(l.total / 8, 0);
	for (uint64_t s = 0; s < l.slots; s++) {
		const uint64_t h = img.headers[s];
		b[bpftime_devhash::slot_offset(l, s) / 8] = h;
		if (bpftime_devhash::state_of(h) == bpftime_devhash::ST_LIVE &&
		    bpftime_devhash::row_of(h) < l.max_entries)
			b[bpftime_devhash::value_offset(
				  l, bpftime_devhash::row_of(h), 0) /
			  8] = img.values[s];
	}
	// the geometry for anyone reading a dump (the device code takes it
	// as arguments)
	b[bpftime_devhash::ctl_offset(bpftime_devhash::CTL_MAGIC) / 8] =
		bpftime_devhash::MAGIC;
	b[bpftime_devhash::ctl_offset(bpftime_devhash::CTL_MAX_ENTRIES) / 8] =
		l.max_entries;
	b[bpftime_devhash::ctl_offset(bpftime_devhash::CTL_SLOTS) / 8] = l.slots;
	b[bpftime_devhash::ctl_offset(bpftime_devhash::CTL_R) / 8] = l.r;
	b[bpftime_devhash::ctl_offset(bpftime_devhash::CTL_SHARDS) / 8] =
		l.shards;
	b[bpftime_devhash::ctl_offset(bpftime_devhash::CTL_COUNT) / 8] =
		img.count;
	for (uint32_t c = 0; c < bpftime_devhash::NUM_COUNTERS; c++)
		b[bpftime_devhash::counter_offset(l, c, 0) / 8] = img.counters[c];
	return b;
}
} // namespace

CUdeviceptr find_device_hash_copy(const nv_gpu_device_hash_map_impl *map,
				  uint64_t *shards)
{
	std::lock_guard<std::mutex> g(devhash_copies_mutex);
	for (auto &c : devhash_copies)
		if (c.map == map && c.generation == map->get_generation()) {
			if (shards)
				*shards = c.shards;
			return c.block;
		}
	return 0;
}

CUdeviceptr make_device_hash_copy(nv_gpu_device_hash_map_impl *map,
				  uint64_t *companion)
{
	std::lock_guard<std::mutex> g(devhash_copies_mutex);
	for (auto &c : devhash_copies)
		if (c.map == map && c.generation == map->get_generation())
			return c.block;
	devhash_image img;
	devhash_path path = devhash_path::not_owner;
	try {
		// claim, then the seal and the CPU table's image, a dead
		// sealer's recovery, or the takeover's image (D11e); it gives
		// the claim back whenever it returns false
		if (!map->make_image(false, img, path))
			return 0;
	} catch (const std::exception &e) {
		SPDLOG_ERROR("device hash map: no image ({})", e.what());
		return 0;
	}
	const bool first = path != devhash_path::takeover;
	const uint64_t max = map->get_max_entries();
	CUdeviceptr block = 0;
	CUstream st = nullptr;
	bool mirror_seeded = false;
	// D15: any failure after the seal rolls back
	auto roll_back = [&](const char *why) -> CUdeviceptr {
		SPDLOG_ERROR("device hash map: no device copy ({}); rolled back",
			     why);
		if (block)
			cuMemFree(block);
		if (st)
			cuStreamDestroy(st);
		if (first) {
			if (mirror_seeded)
				map->reset_mirror();
			map->unseal(); // PHASE 0: CPU writes work again
		}
		// a takeover keeps PHASE 2 and the mirror
		map->release_claim();
		return 0;
	};
	uint64_t shards = 0;
	bpftime_devhash::layout l{};
	// Everything up to PHASE 2 may throw (allocations, a thread, a test's
	// hook): rolled back here, never out of the agent's init.
	try {
		if (auto hook = devhash_copy_hook.load())
			hook(map); // tests: after the claim and the seal
		shards = device_shards();
		if (!bpftime_devhash::geometry_valid(max, shards))
			return roll_back("geometry");
		l = bpftime_devhash::layout_for(max, shards);
		const std::vector<uint64_t> host = block_of(l, img);
		// on a stream of our own, waited for before the base is
		// published (relaxed capture mode: this may run on an
		// application thread)
		CUstreamCaptureMode mode = CU_STREAM_CAPTURE_MODE_RELAXED;
		cuThreadExchangeStreamCaptureMode(&mode);
		CUresult r = fail_devhash_copy_for_test.load() ?
				     CUDA_ERROR_OUT_OF_MEMORY :
				     cuMemAlloc(&block, l.total);
		if (r == CUDA_SUCCESS)
			r = cuStreamCreate(&st, CU_STREAM_NON_BLOCKING);
		if (r == CUDA_SUCCESS)
			r = cuMemcpyHtoDAsync(block, host.data(), l.total, st);
		if (r == CUDA_SUCCESS) {
			// the agent's own synchronization, not the
			// application's
			attach::probed_launch_activity::agent_sync_scope
				agent_call;
			r = cuStreamSynchronize(st);
		}
		cuThreadExchangeStreamCaptureMode(&mode);
		if (r != CUDA_SUCCESS)
			return roll_back("the copy failed");
		cuStreamDestroy(st);
		st = nullptr;
		// the cache's room before PHASE 2: its insert cannot throw
		devhash_copies.reserve(devhash_copies.size() + 1);
		if (first) {
			// the mirror before any delivery writes it
			map->seed_mirror(img);
			mirror_seeded = true;
		}
		if (!register_device_hash(map, block, max, shards, companion))
			return roll_back("registration failed");
	} catch (const std::exception &e) {
		return roll_back(e.what());
	} catch (...) {
		return roll_back("an exception");
	}
	if (first)
		map->publish_device_phase(); // PHASE 2
	devhash_copies.push_back({ map, map->get_generation(), block, shards });
	try {
		SPDLOG_INFO(
			"device hash map: device copy of {} entries ({} slots, {} shards, {} bytes) at {:x}, {}",
			max, l.slots, shards, l.total, (uint64_t)block,
			first ? "first copy" : "taken over");
	} catch (...) {
	}
	return block;
}

void set_devhash_copy_failure_for_test(bool fail)
{
	fail_devhash_copy_for_test.store(fail);
}

void set_devhash_copy_hook_for_test(void (*hook)(nv_gpu_device_hash_map_impl *))
{
	devhash_copy_hook.store(hook);
}

} // namespace bpftime::gpu_model

CUdeviceptr nv_gpu_device_array_map_impl::get_gpu_mem_buffer()
{
	if (shm_holder.global_shared_memory.get_open_type() !=
	    shm_open_type::SHM_OPEN_ONLY)
		return 0; // the server never runs GPU code
	// one device copy per map per process; the handler holds a reference
	// on the map for this process (bpf_map_handler::
	// get_gpu_map_extra_buffer), so the object is never freed under the
	// delivery and its address is never reused meanwhile (step X4: the
	// copy and its delivery are the layer's, gpu_maps/deliver)
	recstream_agent::install_host();
	return bpftime_gpu_maps::model::device_array_copy(view());
}
