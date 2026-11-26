/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2022, eunomia-bpf org
 * All rights reserved.
 */
#if __linux__
#include "linux/perf_event.h"
#elif __APPLE__
#include "bpftime_epoll.h"
#endif
#include "fork_handlers.hpp"
#include "producer_identity.hpp"
#include "spdlog/spdlog.h"
#include <boost/interprocess/detail/segment_manager_helper.hpp>
#include <boost/interprocess/smart_ptr/shared_ptr.hpp>
#include <cstring>
#include <ctime>
#include <handler/perf_event_handler.hpp>
#include <boost/interprocess/managed_shared_memory.hpp>
#include <boost/interprocess/allocators/allocator.hpp>
#include <unistd.h>
#include <sys/stat.h>
#include <spdlog/fmt/bin_to_hex.h>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <exception>
#include <limits>
#include <type_traits>
#include <variant>
#if __linux__
#include <pthread.h>
#include <sys/syscall.h>
#elif __APPLE__
#include <pthread.h>
#endif

#pragma GCC diagnostic ignored "-Wstrict-aliasing"

#define READ_ONCE_U64(x) (*(volatile uint64_t *)&x)
#define WRITE_ONCE_U64(x, v) (*(volatile uint64_t *)&x) = (v)

#if defined(__x86_64__)
#define barrier() asm volatile("" ::: "memory")
#define smp_store_release_u64(p, v)                                            \
	do {                                                                   \
		barrier();                                                     \
		WRITE_ONCE_U64(*p, v);                                         \
	} while (0)

#define smp_load_acquire_u64(p)                                                \
	({                                                                     \
		uint64_t ___p = READ_ONCE_U64(*p);                             \
		barrier();                                                     \
		___p;                                                          \
	})
#elif defined(__aarch64__)
// https://github.com/torvalds/linux/blob/master/tools/arch/arm64/include/asm/barrier.h
#define smp_store_release_u64(p, v)                                            \
	do {                                                                   \
		asm volatile("stlr %1, %0" : "=Q"(*p) : "r"(v) : "memory");    \
	} while (0)
#define smp_load_acquire_u64(p)                                                \
	({                                                                     \
		uint64_t ___p;                                                 \
		asm volatile("ldar %0, %1" : "=r"(___p) : "Q"(*p) : "memory"); \
		___p;                                                          \
	})
#elif defined(__riscv)
#define smp_store_release_u64(p, v)                                            \
	do {                                                                   \
		asm volatile("fence rw,w" ::: "memory");                       \
		WRITE_ONCE_U64(*p, v);                                         \
	} while (0)
#define smp_load_acquire_u64(p)                                                \
	({                                                                     \
		uint64_t ___p = READ_ONCE_U64(*p);                             \
		asm volatile("fence r,rw" ::: "memory");                       \
		___p;                                                          \
	})
#else
#error Unsupported architecture
#endif

namespace bpftime
{
namespace
{
struct spin_lock_guard {
	pthread_spinlock_t &lock;
	explicit spin_lock_guard(pthread_spinlock_t &lock) : lock(lock)
	{
		pthread_spin_lock(&lock);
	}
	~spin_lock_guard()
	{
		pthread_spin_unlock(&lock);
	}
	spin_lock_guard(const spin_lock_guard &) = delete;
	spin_lock_guard &operator=(const spin_lock_guard &) = delete;
};

uint64_t next_software_perf_event_generation()
{
	static std::atomic<uint64_t> next_generation{ 1 };
	uint64_t generation =
		next_generation.fetch_add(1, std::memory_order_relaxed);
	return ((uint64_t)(uint32_t)getpid() << 32) ^ generation;
}

struct software_perf_event_shard_cache_entry {
	uint64_t event_generation;
	uint64_t buffer_generation;
	// The shard's generation. With no shard (nullptr: the thread got
	// none and writes to the overflow shard), the coarse monotonic time
	// in ns at which it tries again for one of its own.
	uint64_t shard_generation;
	// nullptr: the thread got no shard; it writes to the overflow shard
	// until the time in shard_generation, then tries again.
	software_perf_event_shard *shard;
	const software_perf_event_data *owner;
};

// Six entries keep the per-thread initial-exec footprint at 240 bytes. A
// larger table exhausted the static TLS surplus when this runtime is
// dlopen()ed after startup: the Nginx attach example failed with
// "cannot allocate memory in static TLS block". The cache stays
// allocation-free; exceeding the capacity reuses the bounded eviction path.
constexpr size_t max_software_perf_event_shard_cache_entries = 6;
static_assert(
	sizeof(software_perf_event_shard_cache_entry) *
			max_software_perf_event_shard_cache_entries <=
		256,
	"initial-exec shard cache must fit the late-dlopen static TLS budget");

// How long a thread that got no shard writes to the overflow shard before
// trying to allocate one again.
constexpr uint64_t software_perf_event_shard_retry_ns = 10'000'000;
// At most this often per event, a producer that finds shared memory full
// looks for dead threads' shards at once.
constexpr uint64_t software_perf_event_full_reclaim_period_ns = 10'000'000;

// Shards of dead threads are looked for at most this often per event (one
// tgkill per idle shard). From 64 shards on, every drain and every new
// producer swept them all: an idle tool with 493 shards made about a million
// tgkill calls a second, 36% of a core (uprobe/more-dims-20261106,
// n5-footprint).
constexpr uint64_t software_perf_event_reclaim_period_ns = 100'000'000;

uint64_t coarse_monotonic_ns()
{
	timespec ts{};
	clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
	return (uint64_t)ts.tv_sec * 1'000'000'000 + (uint64_t)ts.tv_nsec;
}

// Output can be called while libc holds a malloc arena lock. Keep this cache
// trivial: a TLS container's destructor registration itself calls calloc.
static_assert(
	std::is_trivially_destructible_v<
		software_perf_event_shard_cache_entry>);
thread_local software_perf_event_shard_cache_entry
	software_perf_event_shard_cache[
		max_software_perf_event_shard_cache_entries]
#if defined(__linux__)
	__attribute__((tls_model("initial-exec")))
#endif
	= {};
thread_local size_t next_victim_slot
#if defined(__linux__)
	__attribute__((tls_model("initial-exec")))
#endif
	= 0;

void cache_software_perf_event_shard(
	software_perf_event_shard_cache_entry value)
{
	for (auto &entry : software_perf_event_shard_cache) {
		if (entry.owner == nullptr || entry.owner == value.owner) {
			entry = value;
			return;
		}
	}
	// Every slot holds a different owner. Replace one slot round-robin rather
	// than clearing the table: with more live events than slots, clearing all
	// of them evicts every entry on each miss and sends the whole rotation back
	// to the shard lock.
	software_perf_event_shard_cache[next_victim_slot++ %
					 max_software_perf_event_shard_cache_entries] =
		value;
}

// Cleared in fork children (a trivial array: no allocation there): the
// forking thread's entries name its parent's shards. A child usually has
// another pid, but a pid 1 that forks after unshare(CLONE_NEWPID) has a
// pid 1 child: the inherited entry matched, and both wrote one
// single-producer ring.
void clear_software_perf_event_shard_cache()
{
	for (auto &entry : software_perf_event_shard_cache)
		entry.owner = nullptr;
	next_victim_slot = 0;
}
const int shard_cache_atfork_status = register_fork_handlers(
	nullptr, nullptr, clear_software_perf_event_shard_cache);
} // namespace

// Dnext careful mode: the child of a raw _Fork, which runs no fork handlers.
extern "C" void bpftime_perf_after_raw_fork_child(void)
{
	clear_software_perf_event_shard_cache();
}

#if defined(BPFTIME_UNIT_TESTING)
size_t cached_software_perf_event_shard_count()
{
	size_t cached = 0;
	for (const auto &entry : software_perf_event_shard_cache)
		if (entry.owner != nullptr)
			++cached;
	return cached;
}
#endif

void software_perf_event_fork_child_for_test()
{
	(void)shard_cache_atfork_status;
	clear_software_perf_event_shard_cache();
}

bpf_perf_event_handler::bpf_perf_event_handler(
	int type, const char *attach_arg,
	boost::interprocess::managed_shared_memory &mem)
	: type(type),
	  data(custom_perf_event_data{
		  .attach_argument = boost_shm_string(
			  char_allocator(mem.get_segment_manager())) })
{
	std::get<custom_perf_event_data>(data).attach_argument = attach_arg;
}

// attach to replace or filter self define types
bpf_perf_event_handler::bpf_perf_event_handler(
	bpf_event_type type, uint64_t offset, int pid, const char *module_name,
	boost::interprocess::managed_shared_memory &mem, bool default_enabled)
	: type((int)type), enabled(default_enabled),
	  data(uprobe_perf_event_data{
		  .offset = offset,
		  .pid = pid,
		  ._module_name = boost_shm_string(
			  char_allocator(mem.get_segment_manager())) })
{
	std::get<uprobe_perf_event_data>(data)._module_name = module_name;
}

// create uprobe/uretprobe with new perf event attr
bpf_perf_event_handler::bpf_perf_event_handler(
	bool is_retprobe, uint64_t offset, int pid, const char *module_name,
	size_t ref_ctr_off, boost::interprocess::managed_shared_memory &mem)
	: data(uprobe_perf_event_data{
		  .offset = offset,
		  .pid = pid,
		  .ref_ctr_off = ref_ctr_off,
		  ._module_name = boost_shm_string(
			  char_allocator(mem.get_segment_manager())) })
{
	if (is_retprobe) {
		type = (int)bpf_event_type::BPF_TYPE_URETPROBE;
	} else {
		type = (int)bpf_event_type::BPF_TYPE_UPROBE;
	}
	std::get<uprobe_perf_event_data>(data)._module_name = module_name;
	SPDLOG_INFO(
		"Created uprobe/uretprobe perf event handler, module name {}, offset {:x}",
		module_name, offset);
}

bpf_perf_event_handler::bpf_perf_event_handler(
	bool is_retprobe, uint64_t addr, const char *func_name,
	size_t ref_ctr_off, boost::interprocess::managed_shared_memory &mem)
	: data(kprobe_perf_event_data{
		  .func_name = boost_shm_string(
			  char_allocator(mem.get_segment_manager())),
		  .addr = addr,
		  .ref_ctr_off = ref_ctr_off })
{
	std::get<kprobe_perf_event_data>(data).func_name = func_name;
	if (is_retprobe) {
		type = (int)bpf_event_type::BPF_TYPE_KRETPROBE;
	} else {
		type = (int)bpf_event_type::BPF_TYPE_KPROBE;
	}
	SPDLOG_INFO(
		"Created kprobe/kretprobe perf event handler, func_name {}, addr {:x}",
		func_name, addr);
}
// create tracepoint
bpf_perf_event_handler::bpf_perf_event_handler(
	int pid, int32_t tracepoint_id,
	boost::interprocess::managed_shared_memory &mem)
	: type((int)bpf_event_type::PERF_TYPE_TRACEPOINT),
	  data(tracepoint_perf_event_data{ .pid = pid,
					   .tracepoint_id = tracepoint_id })
{
}

bpf_perf_event_handler::bpf_perf_event_handler(
	int cpu, int32_t sample_type, int64_t config,
	boost::interprocess::managed_shared_memory &mem,
	software_perf_event_wakeup wakeup)
	: type((int)bpf_event_type::PERF_TYPE_SOFTWARE),
	  data(boost::interprocess::make_managed_shared_ptr(
		  mem.construct<software_perf_event_data>(
			  boost::interprocess::anonymous_instance)(
			  cpu, config, sample_type, mem, wakeup),
		  mem))

{
}

[[maybe_unused]] static inline int popcnt(uint64_t x)
{
	int ret = 0;
	while (x) {
		ret += (x & 1);
		x >>= 1;
	}
	return ret;
}

software_perf_event_buffer::software_perf_event_buffer(int pagesize,
						       segment_manager *manager)
	: pagesize(pagesize), mmap_buffer(pagesize, manager),
	  copy_buffer(manager)
{
	perf_event_mmap_page &perf_header = get_header_ref();
	perf_header.data_offset = pagesize;
	perf_header.data_head = perf_header.data_tail = 0;
	perf_header.data_size = 0;
}

const perf_event_mmap_page &
software_perf_event_buffer::get_header_ref_const() const
{
	return *(perf_event_mmap_page *)(uintptr_t)(mmap_buffer.data());
}

perf_event_mmap_page &software_perf_event_buffer::get_header_ref()
{
	return *(perf_event_mmap_page *)(uintptr_t)(mmap_buffer.data());
}

bool software_perf_event_buffer::has_data() const
{
	auto &ref = get_header_ref_const();
	return smp_load_acquire_u64(&ref.data_tail) !=
	       smp_load_acquire_u64(&ref.data_head);
}

void *software_perf_event_buffer::ensure_mmap_buffer(size_t buffer_size)
{
	const size_t page_size = static_cast<size_t>(pagesize);
	if (buffer_size > mmap_buffer.size()) {
		if (buffer_size < page_size ||
		    popcnt(buffer_size - page_size) != 1) {
			SPDLOG_ERROR(
				"Data size of a perf event buffer must be power of 2");
			errno = EINVAL;
			return nullptr;
		}
		SPDLOG_DEBUG("Expanding mmap buffer size to {}", buffer_size);
		auto report_allocation_failure = [&](const std::exception
							     &error) {
			SPDLOG_ERROR(
				"Unable to allocate {}-byte perf buffer: {}",
				buffer_size, error.what());
			errno = ENOMEM;
			return nullptr;
		};
		try {
			mmap_buffer.resize(buffer_size);
		} catch (const std::exception &e) {
			return report_allocation_failure(e);
		}
		// Update data size in the mmap header
		get_header_ref().data_size = buffer_size - page_size;
	}
	return mmap_buffer.data();
}

size_t software_perf_event_buffer::mmap_size() const
{
	return mmap_buffer.size() - pagesize;
}

bool software_perf_event_buffer::append_record(const void *record,
					       size_t record_size)
{
	return append_record_parts({ { record, record_size } });
}

bool software_perf_event_buffer::append_record_parts(
	std::initializer_list<record_part> parts, size_t padding_size,
	uint64_t *used_after)
{
	size_t record_size = padding_size;
	for (const auto &part : parts) {
		if (part.size > std::numeric_limits<size_t>::max() - record_size)
			return false;
		record_size += part.size;
	}
	if (mmap_size() == 0 || record_size > mmap_size()) {
		return false;
	}
	auto &header = get_header_ref();
	uint64_t data_head = smp_load_acquire_u64(&header.data_head);
	uint64_t data_tail = smp_load_acquire_u64(&header.data_tail);
	const uint64_t used_size = data_head - data_tail;
	if (data_head < data_tail || used_size >= mmap_size()) {
		SPDLOG_DEBUG(
			"Dropping perf record with invalid ring state: head {}, tail {}, ring size {}",
			data_head, data_tail, mmap_size());
		return false;
	}
	const size_t available_size = mmap_size() - used_size;
	// Keep one byte empty so head == tail only represents an empty buffer.
	if (available_size <= record_size) {
		SPDLOG_DEBUG(
			"Dropping perf record with size {}, available_size {}",
			record_size, available_size);
		return false;
	}

	uint64_t offset = data_head;
	for (const auto &part : parts) {
		if (part.size > 0) {
			write_wrapped(offset, part.data, part.size);
		}
		offset += part.size;
	}
	uint64_t new_head = data_head + record_size;
	smp_store_release_u64(&header.data_head, new_head);
	if (used_after)
		*used_after = used_size + record_size;
	SPDLOG_DEBUG(
		"Perf record of size {} outputed at head {}; new_head={} addr={:x}; available_size={}",
		record_size, data_head, new_head,
		(uintptr_t)((uint8_t *)mmap_buffer.data() + pagesize +
			    (data_head & (mmap_size() - 1))),
		available_size);
	return true;
}

int software_perf_event_buffer::output_data(
	const void *buf, size_t size, bool *wakeup_consumer,
	const software_perf_event_wakeup *rule, bool *urgent)
{
	SPDLOG_DEBUG("Handling perf event output data with size {}", size);
	if (wakeup_consumer)
		*wakeup_consumer = false;
	constexpr size_t alignment = sizeof(uint64_t);
	if (size > std::numeric_limits<uint16_t>::max() -
			   sizeof(perf_sample_raw) - (alignment - 1)) {
		errno = E2BIG;
		return -1;
	}
	// Like the kernel without a mapped ring buffer: nothing to drop into.
	if (mmap_size() == 0) {
		errno = ENOSPC;
		return -1;
	}
	const size_t record_size =
		(sizeof(perf_sample_raw) + size + alignment - 1) &
		~(alignment - 1);
	perf_sample_raw header;
	header.header.type = PERF_RECORD_SAMPLE;
	header.header.size = record_size;
	header.header.misc = 0;
	header.size = record_size - sizeof(header);

	bool written;
	// Measured from the tail seen before publishing, so a concurrent
	// drain cannot hide a burst from the watermark check.
	uint64_t used_after = 0;
	if (lost_samples == 0) {
		written = append_record_parts(
			{ { &header, sizeof(header) }, { buf, size } },
			header.size - size, &used_after);
	} else {
		// As in the kernel's perf_output_begin(), earlier drops are
		// reported by a PERF_RECORD_LOST that is published together
		// with the next sample that fits, so the consumer sees the
		// loss in order. sample_id_all is not supported, so the
		// record ends after the lost count.
		perf_sample_lost lost;
		lost.header.type = PERF_RECORD_LOST;
		lost.header.misc = 0;
		lost.header.size = offsetof(perf_sample_lost, sample_id);
		lost.id = 0;
		lost.lost = lost_samples;
		written = append_record_parts({ { &lost, lost.header.size },
						{ &header, sizeof(header) },
						{ buf, size } },
					      header.size - size, &used_after);
		if (written)
			lost_samples = 0;
	}
	if (wakeup_consumer) {
		// The kernel's rule (perf_output_begin, perf_output_sample):
		// the watermark always, the count unless `watermark` is set.
		// Only half a ring (db3d475f) left libbpf's tools, which ask
		// for every sample, a 0.5 ms delay on average up to the 1 ms
		// timeout (gethostlatency; uprobe/output-dims-20261106,
		// findings 6 and 15).
		const bool by_bytes = rule && rule->watermark && rule->wakeup;
		const uint64_t mark =
			by_bytes ? std::min<uint64_t>(rule->wakeup, mmap_size()) :
				   mmap_size() / 2;
		bool wake = !written || used_after >= mark;
		if (urgent)
			*urgent = wake;
		if (written && rule && !rule->watermark && rule->wakeup &&
		    ++samples_since_wakeup >= rule->wakeup) {
			samples_since_wakeup = 0;
			wake = true;
		}
		*wakeup_consumer = wake;
	}
	if (!written) {
		lost_samples++;
		errno = ENOSPC;
		return -1;
	}
	return 0;
}

void software_perf_event_buffer::write_wrapped(uint64_t offset, const void *src,
					       size_t size)
{
	uint8_t *base_addr = (uint8_t *)mmap_buffer.data() + pagesize;
	uint8_t *copy_start = base_addr + (offset & (mmap_size() - 1));
	if (size + copy_start <= base_addr + mmap_size()) {
		memcpy(copy_start, src, size);
	} else {
		size_t len_first = base_addr + mmap_size() - copy_start;
		size_t len_second = size - len_first;
		memcpy(copy_start, src, len_first);
		memcpy(base_addr, (const uint8_t *)src + len_first, len_second);
	}
}

void software_perf_event_buffer::read_wrapped(uint64_t offset, void *dst,
					      size_t size) const
{
	const uint8_t *base_addr =
		(const uint8_t *)mmap_buffer.data() + pagesize;
	const uint8_t *copy_start = base_addr + (offset & (mmap_size() - 1));
	if (size + copy_start <= base_addr + mmap_size()) {
		memcpy(dst, copy_start, size);
	} else {
		size_t len_first = base_addr + mmap_size() - copy_start;
		size_t len_second = size - len_first;
		memcpy(dst, copy_start, len_first);
		memcpy((uint8_t *)dst + len_first, base_addr, len_second);
	}
}

bool software_perf_event_buffer::copy_next_record_to(
	software_perf_event_buffer &dst)
{
	if (mmap_size() == 0) {
		return false;
	}
	auto &header = get_header_ref();
	uint64_t data_tail = smp_load_acquire_u64(&header.data_tail);
	uint64_t data_head = smp_load_acquire_u64(&header.data_head);
	if (data_tail == data_head) {
		return false;
	}
	if (data_head < data_tail) {
		SPDLOG_ERROR("Invalid perf buffer state: head {} < tail {}",
			     data_head, data_tail);
		smp_store_release_u64(&header.data_tail, data_head);
		return false;
	}

	perf_event_header record_header;
	read_wrapped(data_tail, &record_header, sizeof(record_header));
	if (record_header.size < sizeof(record_header) ||
	    record_header.size > mmap_size()) {
		SPDLOG_ERROR("Invalid perf record size {}, dropping shard data",
			     record_header.size);
		smp_store_release_u64(&header.data_tail, data_head);
		return false;
	}
	if (record_header.size > data_head - data_tail) {
		return false;
	}

	if (copy_buffer.size() != record_header.size)
		copy_buffer.resize(record_header.size);
	read_wrapped(data_tail, copy_buffer.data(), record_header.size);
	if (!dst.append_record(copy_buffer.data(), record_header.size)) {
		return false;
	}
	smp_store_release_u64(&header.data_tail,
			      data_tail + record_header.size);
	return true;
}

software_perf_event_shard::software_perf_event_shard(
	int pid, int64_t tid, uint64_t generation, uint64_t buffer_generation,
	int pagesize, software_perf_event_buffer::segment_manager *manager,
	size_t buffer_size)
	: pid(pid), tid(tid), generation(generation),
	  buffer_generation(buffer_generation), buffer(pagesize, manager)
{
	buffer.ensure_mmap_buffer(buffer_size);
}

software_perf_event_data::software_perf_event_data(
	int cpu, int64_t config, int32_t sample_type,
	boost::interprocess::managed_shared_memory &memory,
	software_perf_event_wakeup wakeup)
	: cpu(cpu), config(config), sample_type(sample_type), wakeup(wakeup),
	  pagesize(getpagesize()),
	  event_generation(next_software_perf_event_generation()),
	  consumer_buffer(pagesize, memory.get_segment_manager()),
	  producer_shards(memory.get_segment_manager())
{
	pthread_spin_init(&shard_lock, PTHREAD_PROCESS_SHARED);
	pthread_spin_init(&overflow_lock, PTHREAD_PROCESS_SHARED);
}

software_perf_event_data::~software_perf_event_data()
{
	if (overflow) {
		producer_shards.get_allocator().get_segment_manager()->destroy_ptr(
			overflow.get());
		overflow = nullptr;
	}
	pthread_spin_destroy(&overflow_lock);
	pthread_spin_destroy(&shard_lock);
}

software_perf_event_shard *software_perf_event_data::get_current_thread_shard()
{
	int pid;
	int64_t tid;
	current_producer_identity(pid, tid);
	uint64_t current_buffer_generation =
		READ_ONCE_U64(producer_buffer_generation);
	for (auto &entry : software_perf_event_shard_cache) {
		if (entry.owner != this)
			continue;
		if (entry.event_generation != event_generation ||
		    entry.buffer_generation != current_buffer_generation) {
			entry.owner = nullptr;
		} else if (entry.shard == nullptr) {
			// shard_generation holds the retry time here.
			if (coarse_monotonic_ns() < entry.shard_generation)
				return nullptr; // the overflow shard
			entry.owner = nullptr;
		} else if (entry.shard->pid == pid && entry.shard->tid == tid &&
			   entry.shard->generation == entry.shard_generation &&
			   entry.shard->buffer_generation ==
				   current_buffer_generation) {
			// The entry was made by this thread for its own
			// namespace, and the generation changes on reuse.
			return entry.shard;
		} else {
			entry.owner = nullptr;
		}
		break;
	}

	spin_lock_guard guard(shard_lock);
	current_buffer_generation = READ_ONCE_U64(producer_buffer_generation);
	maybe_reclaim_inactive_producer_shards_locked();
	// (pid, tid) mean something only within a pid namespace: two
	// containers' pid 1 must not share one single-producer ring.
	const uint64_t pid_namespace = producer_pid_namespace();
	for (auto &shard : producer_shards) {
		if (shard.pid == pid && shard.tid == tid &&
		    shard.pid_namespace == pid_namespace &&
		    shard.buffer_generation == current_buffer_generation) {
			cache_software_perf_event_shard({
				event_generation, current_buffer_generation,
				shard.generation, &shard, this
			});
			return &shard;
		}
	}

	auto *manager = producer_shards.get_allocator().get_segment_manager();
	const size_t wanted = consumer_buffer.mmap_buffer.size();
	// Allocates a shard; false if shared memory is full. The data area is
	// allocated (and its failure caught) inside the shard; a shard without
	// it was kept and cached, and the thread got ENOSPC on every output
	// from then on, memory freed or not.
	auto allocate = [&]() {
		try {
			producer_shards.emplace_back(
				pid, tid, next_shard_generation++,
				current_buffer_generation, pagesize, manager,
				wanted);
		} catch (const boost::interprocess::bad_alloc &) {
			// The exception must not reach the traced process.
			return false;
		}
		if (wanted > (size_t)pagesize &&
		    producer_shards.back().buffer.mmap_buffer.size() < wanted) {
			producer_shards.pop_back();
			return false;
		}
		return true;
	};
	// Out of memory, the shards of dead threads are looked for at once,
	// not at the next period.
	bool allocated = allocate();
	if (!allocated &&
	    coarse_monotonic_ns() - last_reclaim_ns >=
		    software_perf_event_full_reclaim_period_ns) {
		reclaim_inactive_producer_shards_locked();
		allocated = allocate();
	}
	if (!allocated) {
		// Shards of other pid namespaces, and of live threads, are
		// never reclaimed here: the thread writes to the overflow
		// shard for a while.
		cache_software_perf_event_shard({
			event_generation, current_buffer_generation,
			coarse_monotonic_ns() + software_perf_event_shard_retry_ns,
			nullptr, this });
		errno = ENOSPC;
		return nullptr;
	}
	auto &shard = producer_shards.back();
	shard.pid_namespace = pid_namespace;
	cache_software_perf_event_shard({ event_generation,
						  current_buffer_generation,
						  shard.generation, &shard, this });
	return &shard;
}

void software_perf_event_data::drain_producer_shards()
{
	spin_lock_guard guard(shard_lock);
	// Start one shard further each time: when the consumer ring fills up,
	// the shards drained last drop their samples, and that must not be
	// the same threads every time.
	const size_t count = producer_shards.size();
	if (count != 0) {
		auto first = producer_shards.begin();
		std::advance(first, drain_start++ % count);
		auto itr = first;
		do {
			while (itr->buffer.copy_next_record_to(
				consumer_buffer)) {
			}
			if (++itr == producer_shards.end())
				itr = producer_shards.begin();
		} while (itr != first);
	}
	// Producers write it under overflow_lock, one at a time: to its ring
	// they are one producer.
	if (overflow) {
		while (overflow->buffer.copy_next_record_to(consumer_buffer)) {
		}
	}
	maybe_reclaim_inactive_producer_shards_locked();
}

void software_perf_event_data::maybe_reclaim_inactive_producer_shards_locked()
{
	if (producer_shards.empty())
		return;
	const uint64_t now = coarse_monotonic_ns();
	if (now - last_reclaim_ns < software_perf_event_reclaim_period_ns)
		return;
	reclaim_inactive_producer_shards_locked();
}

void software_perf_event_data::reclaim_inactive_producer_shards_locked()
{
	// A thread of another pid namespace cannot be probed by its pid from
	// here (tgkill fails with ESRCH or hits an unrelated thread): its shard
	// stays, with its lost-sample count, until a reclaimer of its namespace
	// finds it dead.
	const uint64_t pid_namespace = producer_pid_namespace();
	last_reclaim_ns = coarse_monotonic_ns();
	reclaim_sweeps++;
	for (auto itr = producer_shards.begin();
	     itr != producer_shards.end();) {
		auto &shard = *itr;
		if (!shard.buffer.has_data() &&
		    shard.pid_namespace == pid_namespace &&
		    !is_thread_alive(shard.pid, shard.tid)) {
			itr = producer_shards.erase(itr);
		} else {
			++itr;
		}
	}
}

bool software_perf_event_data::has_data()
{
	drain_producer_shards();
	return consumer_buffer.has_data();
}

const perf_event_mmap_page &
software_perf_event_data::get_header_ref_const() const
{
	return consumer_buffer.get_header_ref_const();
}

int software_perf_event_data::output_data(const void *buf, size_t size,
					  bool *wakeup_consumer, bool *urgent)
{
	auto *shard = get_current_thread_shard();
	if (shard != nullptr)
		return shard->buffer.output_data(buf, size, wakeup_consumer,
						 &wakeup, urgent);
	// No shard of its own: the overflow shard, one producer at a time.
	spin_lock_guard guard(overflow_lock);
	if (overflow == nullptr) {
		if (wakeup_consumer)
			*wakeup_consumer = false;
		errno = ENOSPC;
		return -1;
	}
	return overflow->buffer.output_data(buf, size, wakeup_consumer,
					    &wakeup, urgent);
}

perf_event_mmap_page &software_perf_event_data::get_header_ref()
{
	return consumer_buffer.get_header_ref();
}

void *software_perf_event_data::ensure_mmap_buffer(size_t buffer_size)
{
	spin_lock_guard guard(shard_lock);
	const size_t old_buffer_size = consumer_buffer.mmap_buffer.size();
	void *result = consumer_buffer.ensure_mmap_buffer(buffer_size);
	if (result == nullptr) {
		return nullptr;
	}
	if (consumer_buffer.mmap_buffer.size() != old_buffer_size) {
		WRITE_ONCE_U64(producer_buffer_generation,
			       producer_buffer_generation + 1);
	}
	if (overflow == nullptr ||
	    overflow->buffer_generation != producer_buffer_generation) {
		// Made with the consumer's buffer, when memory is there: it is
		// for when it is not.
		auto *manager =
			producer_shards.get_allocator().get_segment_manager();
		spin_lock_guard overflow_guard(overflow_lock);
		if (overflow) {
			manager->destroy_ptr(overflow.get());
			overflow = nullptr;
		}
		try {
			auto *made = manager->construct<software_perf_event_shard>(
				boost::interprocess::anonymous_instance)(
				-1, -1, 0, producer_buffer_generation, pagesize,
				manager, consumer_buffer.mmap_buffer.size());
			if (made->buffer.mmap_buffer.size() <
			    consumer_buffer.mmap_buffer.size())
				manager->destroy_ptr(made);
			else
				overflow = made;
		} catch (const boost::interprocess::bad_alloc &) {
		}
	}
	return result;
}

size_t software_perf_event_data::mmap_size() const
{
	return consumer_buffer.mmap_size();
}

std::optional<software_perf_event_weak_ptr>
bpf_perf_event_handler::try_get_software_perf_data_weak_ptr() const
{
	if (std::holds_alternative<software_perf_event_shared_ptr>(data)) {
		return software_perf_event_weak_ptr(
			std::get<software_perf_event_shared_ptr>(data));
	} else {
		return {};
	}
}

std::optional<void *>
bpf_perf_event_handler::try_get_software_perf_data_raw_buffer(
	size_t buffer_size) const
{
	if (std::holds_alternative<software_perf_event_shared_ptr>(data)) {
		return std::get<software_perf_event_shared_ptr>(data)
			->ensure_mmap_buffer(buffer_size);
	} else {
		return {};
	}
}

} // namespace bpftime
