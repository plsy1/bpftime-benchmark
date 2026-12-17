/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2022, eunomia-bpf org
 * All rights reserved.
 */

#include <stdexcept>
#include <boost/container/throw_exception.hpp>
#include <boost/interprocess/exceptions.hpp>
#include <cstring>
#include "bpf_map/userspace/lru_var_hash_map.hpp"
#include "bpftime_ratelimited_log.hpp"
#include "bpf_map/userspace/per_cpu_array_map.hpp"
#include "bpf_map/userspace/per_cpu_hash_map.hpp"
#include "bpf_map/userspace/stack_trace_map.hpp"
#include "bpftime_shm_internal.hpp"
#include <algorithm>
#include <mutex>
#include <cstdlib>
#include <string>
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
#include "cuda.h"
#include "bpf_map/gpu/nv_gpu_per_thread_array_map.hpp"
#include "bpf_map/gpu/nv_gpu_shared_array_map.hpp"
#include "bpf_map/gpu/nv_gpu_ringbuf_map.hpp"
#include "bpf_map/gpu_kernel_shared/array_map_kernel_gpu.hpp"
#include "bpf_map/gpu/nv_gpu_shared_hash_map.hpp"
#include "bpf_map/gpu/nv_gpu_array_host_map.hpp"
#include "bpf_map/gpu/nv_gpu_shared_array_host_map.hpp"
#include "bpf_map/gpu/nv_gpu_model_maps.hpp"
#include "bpf_map/gpu/nv_gpu_device_hash_map.hpp"
#include "bpf_map/gpu/nv_gpu_record_stream_map.hpp"
#include "bpf_map/gpu/nv_gpu_record_stream_agent.hpp"
#endif
#include "bpf_map/userspace/lpm_trie_map.hpp"
#include <bpf_map/userspace/perf_event_array_map.hpp>
#include <bpf_map/userspace/queue.hpp>
#include <bpf_map/userspace/stack.hpp>
#include <bpf_map/userspace/bloom_filter.hpp>
#include <bpf_map/userspace/cgroup_array_map.hpp>
#include "spdlog/spdlog.h"
#include <cassert>
#include <handler/map_handler.hpp>
#include <bpf_map/userspace/array_map.hpp>
#include <bpf_map/userspace/fix_hash_map.hpp>
#include <bpf_map/userspace/var_hash_map.hpp>
#include <bpf_map/userspace/ringbuf_map.hpp>
#ifdef BPFTIME_BUILD_WITH_LIBBPF
#include <bpf/libbpf.h>
#include <bpf_map/shared/array_map_kernel_user.hpp>
#include <bpf_map/shared/hash_map_kernel_user.hpp>
#include <bpf_map/shared/percpu_array_map_kernel_user.hpp>
#include <bpf_map/shared/perf_event_array_kernel_user.hpp>
#endif
#include <bpf_map/userspace/prog_array.hpp>
#include <bpf_map/userspace/map_in_maps.hpp>
#include <unistd.h>

using boost::interprocess::interprocess_sharable_mutex;
using boost::interprocess::scoped_lock;
using boost::interprocess::sharable_lock;

namespace bpftime
{

using hash_map_impl = fix_size_hash_map_impl;

namespace {
// Stable per-thread slot for the syscall map-in-map inner fd. The 4-byte value
// is copied here while map_lock is held, so the caller's subsequent memcpy
// cannot read a hash node freed by a concurrent delete.
thread_local int tl_map_in_map_fd_snapshot;
} // namespace

bpftime_map_ops global_map_ops_table[(int)bpf_map_type::BPF_MAP_TYPE_MAX] = {
	{ 0 }
};

uint32_t bpf_map_handler::get_value_size() const
{
	return value_size;
}

uint32_t bpf_map_handler::get_userspace_value_size() const
{
	auto result = value_size;
	if ((type == bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY) ||
	    (type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH)) {
		// libbpf's layout: a value per possible CPU, each rounded up to
		// 8 bytes (the maps convert from their packed values).
		result = percpu_userspace_stride(value_size) *
			 bpftime_num_possible_cpus();
	}
#ifdef BPFTIME_BUILD_WITH_LIBBPF
	if (type == bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY) {
		// The kernel's layout: each possible CPU's value rounded up to
		// 8 bytes.
		int cpus = libbpf_num_possible_cpus();
		result = ((value_size + 7) & ~7u) * (cpus > 0 ? cpus : 1);
	}
#endif
	if (type == bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP ||
	    type == bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP ||
	    type == bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP) {
		result *= this->attr.gpu_thread_count;
		SPDLOG_DEBUG(
			"Value size of BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP/HOST is {}",
			result);
	}
	return result;
}

std::optional<ringbuf_map_impl *>
bpf_map_handler::try_get_ringbuf_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_RINGBUF)
		return {};
	return static_cast<ringbuf_map_impl *>(map_impl_ptr.get());
}

std::optional<array_map_impl *> bpf_map_handler::try_get_array_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_ARRAY)
		return {};
	return static_cast<array_map_impl *>(map_impl_ptr.get());
}
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
std::optional<nv_gpu_ringbuf_map_impl *>
bpf_map_handler::try_get_nv_gpu_ringbuf_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP)
		return {};
	return static_cast<nv_gpu_ringbuf_map_impl *>(map_impl_ptr.get());
}
#endif
// Usage-counting builds rename the generic implementations; the counted
// entry points at the end of this file wrap them.
#if BPFTIME_ENABLE_MAP_USAGE_STATS
#define BPFTIME_UNCOUNTED(name) name##_uncounted
#else
#define BPFTIME_UNCOUNTED(name) name
#endif

const void *bpf_map_handler::BPFTIME_UNCOUNTED(map_lookup_elem)(
	const void *key, bool from_syscall) const
{
	const auto do_lookup = [&](auto *impl) -> const void * {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_lookup(key);
		} else {
			return impl->elem_lookup(key);
		}
	};
	const auto do_lookup_userspace = [&](auto *impl) -> const void * {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_lookup_userspace(key);
		} else {
			return impl->elem_lookup_userspace(key);
		}
	};
	// Var-size/LRU hash backends enforce BPF_F_RDONLY/BPF_F_WRONLY only
	// for fd-based syscall access; BPF helpers call with from_syscall=false.
	const auto do_lookup_with_origin = [&](auto *impl) -> const void * {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_lookup(key, from_syscall);
		} else {
			return impl->elem_lookup(key, from_syscall);
		}
	};
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH: {
		auto impl = static_cast<hash_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_ARRAY: {
		auto impl = static_cast<array_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF: {
		auto impl = static_cast<ringbuf_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY: {
		auto impl = static_cast<per_cpu_array_map_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_lookup_userspace(impl) :
				      do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH: {
		auto impl = static_cast<per_cpu_hash_map_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_lookup_userspace(impl) :
				      do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE: {
		auto impl =
			static_cast<stack_trace_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		auto impl = static_cast<bloom_filter_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY: {
		auto impl = static_cast<cgroup_array_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH: {
		auto impl = static_cast<lru_var_hash_map_impl *>(
			map_impl_ptr.get());
		return do_lookup_with_origin(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_LPM_TRIE: {
		auto impl =
			static_cast<lpm_trie_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
#ifdef BPFTIME_BUILD_WITH_LIBBPF
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY: {
		auto impl = static_cast<array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_HASH: {
		auto impl = static_cast<hash_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY: {
		auto impl = static_cast<percpu_array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_lookup_userspace(impl) :
				      do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY: {
		auto impl =
			static_cast<prog_array_map_impl *>(map_impl_ptr.get());
		return do_lookup(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_ARRAY_OF_MAPS: {
		auto impl = static_cast<array_map_of_maps_impl *>(
			map_impl_ptr.get());
		if (!from_syscall)
			return do_lookup(impl);
		bpftime_lock_guard guard(map_lock);
		const int *stored =
			static_cast<const int *>(impl->elem_lookup_userspace(key));
		if (stored == nullptr)
			return nullptr;
		// Copy inside the lock; return thread-local stable storage so the
		// caller's memcpy cannot touch a concurrently freed map node.
		tl_map_in_map_fd_snapshot = *stored;
		return &tl_map_in_map_fd_snapshot;
	}
	case bpf_map_type::BPF_MAP_TYPE_HASH_OF_MAPS: {
		auto impl = static_cast<hash_map_of_maps_impl *>(
			map_impl_ptr.get());
		if (!from_syscall)
			return do_lookup(impl);
		bpftime_lock_guard guard(map_lock);
		const int *stored =
			static_cast<const int *>(impl->elem_lookup_userspace(key));
		if (stored == nullptr)
			return nullptr;
		tl_map_in_map_fd_snapshot = *stored;
		return &tl_map_in_map_fd_snapshot;
	}
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP: {
		auto impl = static_cast<nv_gpu_shared_hash_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_per_thread_array_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP: {
		auto impl = static_cast<nv_gpu_ringbuf_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP: {
		auto impl = static_cast<array_map_kernel_gpu_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}

	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_thread_local_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP:
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_device_array_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP: {
		auto impl = static_cast<nv_gpu_device_hash_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP: {
		auto impl = static_cast<nv_gpu_record_stream_map_impl *>(
			map_impl_ptr.get());
		return do_lookup(impl);
	}
#endif
	default:
		auto func_ptr = global_map_ops_table[(int)type].elem_lookup;
		if (func_ptr) {
			return func_ptr(id, key, from_syscall);
		} else {
			BPFTIME_LOG_ERROR_RATELIMITED("[elem_lookup] Unsupported map type: {}",
				     (int)type);
			return nullptr;
		}
	}
	return 0;
}

const void *bpf_map_handler::map_lookup_hash(const void *key) const
{
	// fix_size_hash_map_impl locks its own writers; lookups take no lock.
	std::optional<bpftime_lock_guard> guard;
	if constexpr (hash_map_impl::should_lock)
		guard.emplace(map_lock);
#if BPFTIME_ENABLE_MAP_USAGE_STATS
	const void *result =
		static_cast<hash_map_impl *>(map_impl_ptr.get())->elem_lookup(key);
	map_usage::record_lookup(*this, result, false);
	return result;
#else
	return static_cast<hash_map_impl *>(map_impl_ptr.get())->elem_lookup(key);
#endif
}

const void *bpf_map_handler::map_lookup_percpu_hash(const void *key) const
{
	// Locks itself (lookups take no lock).
	std::optional<bpftime_lock_guard> guard;
	if constexpr (per_cpu_hash_map_impl::should_lock)
		guard.emplace(map_lock);
#if BPFTIME_ENABLE_MAP_USAGE_STATS
	const void *result =
		static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get())
			->elem_lookup(key);
	map_usage::record_lookup(*this, result, false);
	return result;
#else
	return static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get())
		->elem_lookup(key);
#endif
}

long bpf_map_handler::map_update_hash(const void *key, const void *value,
				      uint64_t flags) const
{
	std::optional<bpftime_lock_guard> guard;
	if constexpr (hash_map_impl::should_lock)
		guard.emplace(map_lock);
#if BPFTIME_ENABLE_MAP_USAGE_STATS
	auto *impl = static_cast<hash_map_impl *>(map_impl_ptr.get());
	const bool existed =
		map_usage::enabled() && impl->elem_lookup(key) != nullptr;
	long result = impl->elem_update(key, value, flags);
	map_usage::record_update(*this, result, existed, false);
	return result;
#else
	return static_cast<hash_map_impl *>(map_impl_ptr.get())
		->elem_update(key, value, flags);
#endif
}

long bpf_map_handler::map_delete_hash(const void *key) const
{
	std::optional<bpftime_lock_guard> guard;
	if constexpr (hash_map_impl::should_lock)
		guard.emplace(map_lock);
#if BPFTIME_ENABLE_MAP_USAGE_STATS
	long result =
		static_cast<hash_map_impl *>(map_impl_ptr.get())->elem_delete(key);
	map_usage::record_delete(*this, result, false);
	return result;
#else
	return static_cast<hash_map_impl *>(map_impl_ptr.get())->elem_delete(key);
#endif
}

long bpf_map_handler::map_update_percpu_hash(const void *key,
					     const void *value,
					     uint64_t flags) const
{
	// Locks itself (lookups take no lock).
	std::optional<bpftime_lock_guard> guard;
	if constexpr (per_cpu_hash_map_impl::should_lock)
		guard.emplace(map_lock);
#if BPFTIME_ENABLE_MAP_USAGE_STATS
	auto *impl = static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get());
	const bool existed =
		map_usage::enabled() && impl->elem_lookup(key) != nullptr;
	long result = impl->elem_update(key, value, flags);
	map_usage::record_update(*this, result, existed, false);
	return result;
#else
	return static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get())
		->elem_update(key, value, flags);
#endif
}

const void *bpf_map_handler::diagnostic_direct_lookup(const void *key) const
{
	if (type == bpf_map_type::BPF_MAP_TYPE_ARRAY)
		return static_cast<array_map_impl *>(map_impl_ptr.get())
			->elem_lookup(key);
	if (type == bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY)
		return static_cast<per_cpu_array_map_impl *>(map_impl_ptr.get())
			->elem_lookup(key);
	if (type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH) {
		std::optional<bpftime_lock_guard> guard;
		if constexpr (per_cpu_hash_map_impl::should_lock)
			guard.emplace(map_lock);
		return static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get())
			->elem_lookup(key);
	}
	return map_lookup_elem(key, false);
}

long bpf_map_handler::diagnostic_direct_update(const void *key,
					       const void *value,
					       uint64_t flags) const
{
	if (type == bpf_map_type::BPF_MAP_TYPE_ARRAY)
		return static_cast<array_map_impl *>(map_impl_ptr.get())
			->elem_update(key, value, flags);
	if (type == bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY)
		return static_cast<per_cpu_array_map_impl *>(map_impl_ptr.get())
			->elem_update(key, value, flags);
	if (type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH) {
		std::optional<bpftime_lock_guard> guard;
		if constexpr (per_cpu_hash_map_impl::should_lock)
			guard.emplace(map_lock);
		return static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get())
			->elem_update(key, value, flags);
	}
	return map_update_elem(key, value, flags, false);
}

long bpf_map_handler::diagnostic_direct_delete(const void *key) const
{
	if (type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH) {
		std::optional<bpftime_lock_guard> guard;
		if constexpr (per_cpu_hash_map_impl::should_lock)
			guard.emplace(map_lock);
		return static_cast<per_cpu_hash_map_impl *>(map_impl_ptr.get())
			->elem_delete(key);
	}
	return map_delete_elem(key, false);
}

long bpf_map_handler::BPFTIME_UNCOUNTED(map_update_elem)(
	const void *key, const void *value, uint64_t flags,
	bool from_syscall) const
{
	if (from_syscall && is_frozen()) {
		errno = EPERM;
		return -1;
	}
	const auto do_update = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_update(key, value, flags);
		} else {
			return impl->elem_update(key, value, flags);
		}
	};

	const auto do_update_userspace = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_update_userspace(key, value, flags);
		} else {
			return impl->elem_update_userspace(key, value, flags);
		}
	};
	// Var-size/LRU hash backends enforce BPF_F_RDONLY only for fd-based
	// syscall access; BPF helpers call with from_syscall=false.
	const auto do_update_with_origin = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_update(key, value, flags,
						 from_syscall);
		} else {
			return impl->elem_update(key, value, flags,
						 from_syscall);
		}
	};
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH: {
		auto impl = static_cast<hash_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_ARRAY: {
		auto impl = static_cast<array_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF: {
		auto impl = static_cast<ringbuf_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY: {
		auto impl = static_cast<per_cpu_array_map_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_update_userspace(impl) :
				      do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH: {
		auto impl = static_cast<per_cpu_hash_map_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_update_userspace(impl) :
				      do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE: {
		auto impl =
			static_cast<stack_trace_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		auto impl = static_cast<bloom_filter_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY: {
		auto impl = static_cast<cgroup_array_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
#ifdef BPFTIME_BUILD_WITH_LIBBPF
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY: {
		auto impl = static_cast<array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_HASH: {
		auto impl = static_cast<hash_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY: {
		auto impl = static_cast<percpu_array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_update_userspace(impl) :
				      do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY: {
		auto impl =
			static_cast<prog_array_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_ARRAY_OF_MAPS: {
		if (!from_syscall) {
			// Map in maps only support update from syscall
			return -EINVAL;
		}
		auto impl = static_cast<array_map_of_maps_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_HASH_OF_MAPS: {
		if (!from_syscall) {
			// Map in maps only support update from syscall
			return -EINVAL;
		}
		auto impl = static_cast<hash_map_of_maps_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH: {
		auto impl = static_cast<lru_var_hash_map_impl *>(
			map_impl_ptr.get());
		return do_update_with_origin(impl);
	}
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP: {
		auto impl = static_cast<nv_gpu_shared_hash_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_per_thread_array_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP: {
		auto impl = static_cast<nv_gpu_ringbuf_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP: {
		auto impl = static_cast<array_map_kernel_gpu_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_thread_local_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP:
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_device_array_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP: {
		auto impl = static_cast<nv_gpu_device_hash_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP: {
		auto impl = static_cast<nv_gpu_record_stream_map_impl *>(
			map_impl_ptr.get());
		return do_update(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_LPM_TRIE: {
		auto impl =
			static_cast<lpm_trie_map_impl *>(map_impl_ptr.get());
		return do_update(impl);
	}
	default:
		auto func_ptr = global_map_ops_table[(int)type].elem_update;
		if (func_ptr) {
			return func_ptr(id, key, value, flags, from_syscall);
		} else {
			BPFTIME_LOG_ERROR_RATELIMITED(
				"[map_update_elem] Unsupported map type: {}",
				(int)type);
			return -1;
		}
	}
	return 0;
}

int bpf_map_handler::bpf_map_get_next_key(const void *key, void *next_key,
					  bool from_syscall) const
{
	const auto do_get_next_key = [&](auto *impl) -> int {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->map_get_next_key(key, next_key);
		} else {
			return impl->map_get_next_key(key, next_key);
		}
	};
	// Var-size/LRU hash backends enforce BPF_F_WRONLY only for fd-based
	// syscall access; BPF helpers call with from_syscall=false.
	const auto do_get_next_key_with_origin = [&](auto *impl) -> int {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->map_get_next_key(key, next_key,
						      from_syscall);
		} else {
			return impl->map_get_next_key(key, next_key,
						      from_syscall);
		}
	};
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH: {
		auto impl = static_cast<hash_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_ARRAY: {
		auto impl = static_cast<array_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF: {
		auto impl = static_cast<ringbuf_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY: {
		auto impl = static_cast<per_cpu_array_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH: {
		auto impl = static_cast<per_cpu_hash_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE: {
		auto impl =
			static_cast<stack_trace_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		auto impl = static_cast<bloom_filter_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY: {
		auto impl = static_cast<cgroup_array_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
#if __linux__ && defined(BPFTIME_BUILD_WITH_LIBBPF)
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY: {
		auto impl = static_cast<array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_HASH: {
		auto impl = static_cast<hash_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY: {
		auto impl = static_cast<percpu_array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY: {
		auto impl =
			static_cast<prog_array_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_ARRAY_OF_MAPS: {
		auto impl = static_cast<array_map_of_maps_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_HASH_OF_MAPS: {
		auto impl = static_cast<hash_map_of_maps_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH: {
		auto impl = static_cast<lru_var_hash_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key_with_origin(impl);
	}
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP: {
		auto impl = static_cast<nv_gpu_shared_hash_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_per_thread_array_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP: {
		auto impl = static_cast<nv_gpu_ringbuf_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP: {
		auto impl = static_cast<array_map_kernel_gpu_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_thread_local_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP:
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_device_array_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP: {
		auto impl = static_cast<nv_gpu_device_hash_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP: {
		auto impl = static_cast<nv_gpu_record_stream_map_impl *>(
			map_impl_ptr.get());
		return do_get_next_key(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_LPM_TRIE: {
		auto impl =
			static_cast<lpm_trie_map_impl *>(map_impl_ptr.get());
		return do_get_next_key(impl);
	}
	default:
		auto func_ptr =
			global_map_ops_table[(int)type].map_get_next_key;
		if (func_ptr) {
			return func_ptr(id, key, next_key, from_syscall);
		} else {
			BPFTIME_LOG_ERROR_RATELIMITED(
				"[bpf_map_get_next_key] Unsupported map type: {}",
				(int)type);
			return -1;
		}
	}
	return 0;
}

long bpf_map_handler::BPFTIME_UNCOUNTED(map_delete_elem)(
	const void *key, bool from_syscall) const
{
	if (from_syscall && is_frozen()) {
		errno = EPERM;
		return -1;
	}
	const auto do_delete = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_delete(key);
		} else {
			return impl->elem_delete(key);
		}
	};
	const auto do_delete_userspace = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_delete_userspace(key);
		} else {
			return impl->elem_delete_userspace(key);
		}
	};
	// Var-size/LRU hash backends enforce BPF_F_RDONLY only for fd-based
	// syscall access; BPF helpers call with from_syscall=false.
	const auto do_delete_with_origin = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->elem_delete(key, from_syscall);
		} else {
			return impl->elem_delete(key, from_syscall);
		}
	};

	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH: {
		auto impl = static_cast<hash_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_ARRAY: {
		auto impl = static_cast<array_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF: {
		auto impl = static_cast<ringbuf_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY: {
		auto impl = static_cast<per_cpu_array_map_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_delete_userspace(impl) :
				      do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH: {
		auto impl = static_cast<per_cpu_hash_map_impl *>(
			map_impl_ptr.get());
		return from_syscall ? do_delete_userspace(impl) :
				      do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE: {
		auto impl =
			static_cast<stack_trace_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		auto impl = static_cast<bloom_filter_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY: {
		auto impl = static_cast<cgroup_array_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
#ifdef BPFTIME_BUILD_WITH_LIBBPF
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY: {
		auto impl = static_cast<array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_HASH: {
		auto impl = static_cast<hash_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY: {
		auto impl = static_cast<percpu_array_map_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY: {
		auto impl = static_cast<perf_event_array_kernel_user_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY: {
		auto impl =
			static_cast<prog_array_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_ARRAY_OF_MAPS: {
		if (!from_syscall) {
			// Map in maps only support update from syscall
			return -EINVAL;
		}
		auto impl = static_cast<array_map_of_maps_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_HASH_OF_MAPS: {
		if (!from_syscall) {
			// Map in maps only support update from syscall
			return -EINVAL;
		}
		auto impl = static_cast<hash_map_of_maps_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH: {
		auto impl = static_cast<lru_var_hash_map_impl *>(
			map_impl_ptr.get());
		return do_delete_with_origin(impl);
	}
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP: {
		auto impl = static_cast<nv_gpu_shared_hash_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_per_thread_array_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP: {
		auto impl = static_cast<nv_gpu_ringbuf_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP: {
		auto impl = static_cast<array_map_kernel_gpu_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP: {
		auto impl = static_cast<nv_gpu_shared_array_host_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_thread_local_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP:
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP: {
		auto impl = static_cast<nv_gpu_device_array_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP: {
		auto impl = static_cast<nv_gpu_device_hash_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP: {
		auto impl = static_cast<nv_gpu_record_stream_map_impl *>(
			map_impl_ptr.get());
		return do_delete(impl);
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_LPM_TRIE: {
		auto impl =
			static_cast<lpm_trie_map_impl *>(map_impl_ptr.get());
		return do_delete(impl);
	}
	default:
		auto func_ptr = global_map_ops_table[(int)type].elem_delete;
		if (func_ptr) {
			return func_ptr(id, key, from_syscall);
		} else {
			BPFTIME_LOG_ERROR_RATELIMITED(
				"[bpf_map_delete_elem] Unsupported map type: {}",
				(int)type);
			return -1;
		}
	}
	return 0;
}

static uint64_t get_thread_count(const bpf_map_attr &attr)
{
	auto gpu_thread_count_env = std::getenv("BPFTIME_MAP_GPU_THREAD_COUNT");
	uint64_t thread_count;
	if (gpu_thread_count_env) {
		thread_count = std::stoull(gpu_thread_count_env);
	} else {
		thread_count = attr.gpu_thread_count;
	}
	return thread_count;
}

// The creation checks of Linux 6.8 (htab_map_alloc_check,
// array_map_alloc_check, queue_stack_map_alloc_check) for the common types,
// and a lower bound of the size, so that a size computation cannot wrap into
// a small allocation that accesses then overrun. A per-CPU value over 32 KiB
// (PCPU_MIN_UNIT_SIZE) fails the kernel's percpu allocation: ENOMEM. A map
// larger than the segment is ENOMEM, as when the segment runs out.
int bpf_map_handler::check_map_attr(const managed_shared_memory &memory) const
{
	constexpr uint64_t kmalloc_max_size = 4ull << 20;
	constexpr uint64_t htab_elem_size = 48; // sizeof(struct htab_elem)
	constexpr uint64_t pcpu_min_unit_size = 32768;
	uint64_t copies = 1, key_bytes = 0;
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH:
		copies = bpftime_cpu_index_limit();
		[[fallthrough]];
	case bpf_map_type::BPF_MAP_TYPE_HASH:
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH:
		if (max_entries == 0 || key_size == 0 || value_size == 0)
			return EINVAL;
		if ((uint64_t)key_size + value_size >=
		    kmalloc_max_size - htab_elem_size)
			return E2BIG;
		key_bytes = key_size;
		break;
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY:
		copies = bpftime_cpu_index_limit();
		[[fallthrough]];
	case bpf_map_type::BPF_MAP_TYPE_ARRAY:
		if (max_entries == 0 || key_size != 4 || value_size == 0)
			return EINVAL;
		if (value_size > INT32_MAX)
			return E2BIG;
		break;
	case bpf_map_type::BPF_MAP_TYPE_QUEUE:
	case bpf_map_type::BPF_MAP_TYPE_STACK:
		if (max_entries == 0 || key_size != 0 || value_size == 0)
			return EINVAL;
		if (value_size > kmalloc_max_size)
			return E2BIG;
		break;
	// the per-thread map model's types (prototype): arrays of 4-byte keys
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP:
		if (max_entries == 0 || key_size != 4 || value_size == 0)
			return EINVAL;
		// every thread-local map of the process lives in every probed
		// kernel's frame (the routing's area, at most 1 KiB)
		if ((uint64_t)value_size * max_entries > 1024)
			return E2BIG;
		return 0;
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP:
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP:
		if (max_entries == 0 || key_size != 4 || value_size == 0 ||
		    value_size % 8 != 0)
			return EINVAL;
		if (max_entries > (1u << 30))
			return E2BIG;
		break;
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	// u32 keys, u64 values (stage one: adds only); without CUDA attach
	// the type is not built and its creation is EINVAL (map_init)
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP:
		if (max_entries == 0 || key_size != 4 || value_size != 8)
			return EINVAL;
		if (max_entries > bpftime_devhash::MAX_ENTRIES_LIMIT)
			return E2BIG;
		key_bytes = key_size;
		break;
	// u32 keys (the status keys), records of value_size bytes; the
	// geometry of STAGE1 section 2 (floor, byte cap), and the queue and its
	// headers in the segment
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP: {
		const auto g = recstream_geometry(key_size, value_size,
						  max_entries);
		if (g.err == bpftime_recstream::GEO_EINVAL)
			return EINVAL;
		if (g.err != bpftime_recstream::GEO_OK)
			return E2BIG;
		if (bpftime_recstream::shared_bytes(g.e, g.s) + 128 >
		    memory.get_size())
			return ENOMEM;
		return 0;
	}
#endif
	default:
		return 0;
	}
	if (copies > 1 && (((uint64_t)value_size + 7) & ~7ull) >
				  pcpu_min_unit_size)
		return ENOMEM;
	// One key per entry (hashes only), a value per CPU for per-CPU maps.
	uint64_t values, bytes;
	if (__builtin_mul_overflow((uint64_t)value_size, copies, &values) ||
	    __builtin_mul_overflow(key_bytes + values, (uint64_t)max_entries,
				   &bytes))
		return E2BIG;
	if (bytes > memory.get_size())
		return ENOMEM;
	return 0;
}

// Hash and per-CPU hash maps draw a random seed, as the kernel's; without
// one when created with BPF_F_ZERO_SEED (the kernel's flag, for tests, there
// for CAP_SYS_ADMIN only) or when BPFTIME_HASH_ZERO_SEED is set to anything
// but 0 in the creating process (bpftime's: for trusted keys, which then
// keep the unseeded multiply's spread of addresses and ids).
static bool hash_zero_seed(uint64_t flags)
{
	constexpr uint64_t zero_seed_flag = 1u << 6; // BPF_F_ZERO_SEED
	if (flags & zero_seed_flag)
		return true;
	const char *env = std::getenv("BPFTIME_HASH_ZERO_SEED");
	return env != nullptr && *env != '\0' && std::strcmp(env, "0") != 0;
}

int bpf_map_handler::map_init(managed_shared_memory &memory)
{
	if (map_impl_ptr.get() != nullptr)
		return 0;
	if (int err = check_map_attr(memory)) {
		SPDLOG_ERROR("Unable to create map {}: key size {}, value size "
			     "{}, max entries {}: {}",
			     (int)type, key_size, value_size, max_entries,
			     strerror(err));
		errno = err;
		return -1;
	}
	try {
		return map_init_checked(memory);
	} catch (const std::exception &e) {
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
		// GPU map cases turn the syscall server's mock off around their
		// constructor (the driver's own system calls must reach the
		// kernel); a constructor that threw left it off, and every later
		// bpf() of the tool went to the kernel.
		shm_holder.global_shared_memory.set_enable_mock(true);
#endif
		// Sizes that overflow were refused above: what remains is the
		// segment running out. Boost's container length_error
		// ("allocator's max size reached") is not a std::length_error
		// unless BOOST_CONTAINER_USE_STD_EXCEPTIONS; it escaped here and
		// left a handler without a map in the table. Other refusals of
		// an implementation's constructor are EINVAL.
		const bool out_of_memory =
			dynamic_cast<const boost::interprocess::bad_alloc *>(
				&e) != nullptr ||
			dynamic_cast<const std::bad_alloc *>(&e) != nullptr ||
			dynamic_cast<const std::length_error *>(&e) != nullptr ||
			dynamic_cast<const boost::container::length_error_t *>(
				&e) != nullptr;
		errno = out_of_memory ? ENOMEM : EINVAL;
	}
	SPDLOG_ERROR("Unable to allocate map {} ({})", (int)type,
		     strerror(errno));
	return -1;
}

int bpf_map_handler::map_init_checked(managed_shared_memory &memory)
{
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	static CUcontext context;
	static CUdevice device;
#endif

	if (map_impl_ptr.get() != nullptr) {
		return 0;
	}

	const auto init_refcnt = [&]() {
		if (map_refcnt_ptr.get() == nullptr) {
			map_refcnt_ptr =
				memory.construct<map_refcount_t>(
					boost::interprocess::anonymous_instance)(
					1);
		} else {
			map_refcnt_ptr->store(1, std::memory_order_relaxed);
		}
	};

	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH: {
		map_impl_ptr = memory.construct<hash_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, max_entries, key_size, value_size,
			hash_zero_seed(flags));
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_ARRAY: {
		map_impl_ptr = memory.construct<array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF: {
		auto max_ent = max_entries;
		int pop_cnt = 0;
		while (max_ent) {
			pop_cnt += (max_ent & 1);
			max_ent >>= 1;
		}
		if (pop_cnt != 1) {
			SPDLOG_ERROR(
				"Failed to create ringbuf map, max_entries must be a power of 2, current: {}",
				max_entries);
			errno = EINVAL;
			return -1;
		}
		map_impl_ptr = memory.construct<ringbuf_map_impl>(
			boost::interprocess::anonymous_instance)(max_entries,
								 memory);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY: {
		map_impl_ptr = memory.construct<perf_event_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY: {
		map_impl_ptr = memory.construct<per_cpu_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH: {
		map_impl_ptr = memory.construct<per_cpu_hash_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries,
			hash_zero_seed(flags));
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		map_impl_ptr = memory.construct<queue_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		map_impl_ptr = memory.construct<stack_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY: {
		map_impl_ptr = memory.construct<cgroup_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		// For bloom filters, key_size must be 0
		if (key_size != 0) {
			SPDLOG_ERROR("Bloom filter key_size must be 0, got {}",
				     key_size);
			errno = EINVAL;
			return -1;
		}
		// Extract nr_hashes from map_extra (lower 4 bits)
		unsigned int nr_hashes =
			static_cast<unsigned int>(attr.map_extra & 0xF);
		if (nr_hashes == 0) {
			nr_hashes = 5; // Default value
		}

		// Use JHASH by default (Linux kernel compatible)
		// Could be made configurable via map_extra upper bits in the
		// future
		BloomHashAlgorithm hash_algo = BloomHashAlgorithm::JHASH;

		map_impl_ptr = memory.construct<bloom_filter_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries, nr_hashes, hash_algo);
		init_refcnt();
		return 0;
	}

#ifdef BPFTIME_BUILD_WITH_LIBBPF
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY: {
		map_impl_ptr = memory.construct<array_map_kernel_user_impl>(
			boost::interprocess::anonymous_instance)(
			memory, attr.kernel_bpf_map_id, value_size,
			max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_HASH: {
		map_impl_ptr = memory.construct<hash_map_kernel_user_impl>(
			boost::interprocess::anonymous_instance)(
			memory, attr.kernel_bpf_map_id);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY: {
		map_impl_ptr =
			memory.construct<percpu_array_map_kernel_user_impl>(
				boost::interprocess::anonymous_instance)(
				memory, attr.kernel_bpf_map_id);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY: {
		map_impl_ptr =
			memory.construct<perf_event_array_kernel_user_impl>(
				boost::interprocess::anonymous_instance)(
				memory, 4, 4, sysconf(_SC_NPROCESSORS_ONLN),
				attr.kernel_bpf_map_id);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY: {
		map_impl_ptr = memory.construct<prog_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE: {
		map_impl_ptr = memory.construct<stack_trace_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries);
		init_refcnt();
		return 0;
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_ARRAY_OF_MAPS: {
		// inner fd is stored as a uint32; reject mismatched value_size so
		// the syscall memcpy path can never over-read/truncate (M13 follow-up).
		if (value_size != sizeof(uint32_t)) {
			errno = EINVAL;
			return -1;
		}
		map_impl_ptr = memory.construct<array_map_of_maps_impl>(
			boost::interprocess::anonymous_instance)(memory,
								 max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_HASH_OF_MAPS: {
		if (value_size != sizeof(uint32_t)) {
			errno = EINVAL;
			return -1;
		}
		map_impl_ptr = memory.construct<hash_map_of_maps_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, max_entries,
			static_cast<uint32_t>(flags));
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH: {
		map_impl_ptr = memory.construct<lru_var_hash_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries,
			static_cast<uint32_t>(flags));
		init_refcnt();
		return 0;
	}

	// TODO: Move these CUDA sentences to a more appropriate position
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP: {
		shm_holder.global_shared_memory.set_enable_mock(false);
		if (!device) {
			cuDeviceGet(&device, 0);
#if CUDA_VERSION >= 13000
			// CUDA 13.0+ uses 4-parameter cuCtxCreate_v4
			cuCtxCreate(&context, nullptr, 0, device);
#else
			// CUDA 12.x and earlier use 3-parameter cuCtxCreate
			cuCtxCreate(&context, 0, device);
#endif
			SPDLOG_INFO(
				"CUDA context for thread {} has been set to {:x}",
				gettid(), (uintptr_t)context);
		}
		SPDLOG_INFO(
			"Map {} (nv_gpu_shared_hash_map_impl) shared hashmap",
			name.c_str());
		map_impl_ptr = memory.construct<nv_gpu_shared_hash_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, max_entries, key_size, value_size);
		init_refcnt();
		shm_holder.global_shared_memory.set_enable_mock(true);
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP: {
		shm_holder.global_shared_memory.set_enable_mock(false);
		if (!device) {
			cuDeviceGet(&device, 0);
#if CUDA_VERSION >= 13000
			// CUDA 13.0+ uses 4-parameter cuCtxCreate_v4
			cuCtxCreate(&context, nullptr, 0, device);
#else
			// CUDA 12.x and earlier use 3-parameter cuCtxCreate
			cuCtxCreate(&context, 0, device);
#endif
			SPDLOG_INFO(
				"CUDA context for thread {} has been set to {:x}",
				gettid(), (uintptr_t)context);
		}
		// Allow configuring thread count by environment variables
		auto thread_count = get_thread_count(attr);
		// get_userspace_value_size sizes bpf() values with it
		attr.gpu_thread_count = thread_count;
		SPDLOG_INFO(
			"Map {} (nv_gpu_per_thread_array_map_impl) has space for thread count {}",
			name.c_str(), thread_count);
		map_impl_ptr =
			memory.construct<nv_gpu_per_thread_array_map_impl>(
				boost::interprocess::anonymous_instance)(
				memory, value_size, max_entries, thread_count);
		init_refcnt();
		shm_holder.global_shared_memory.set_enable_mock(true);
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP: {
		shm_holder.global_shared_memory.set_enable_mock(false);
		if (!device) {
			cuDeviceGet(&device, 0);
#if CUDA_VERSION >= 13000
			cuCtxCreate(&context, nullptr, 0, device);
#else
			cuCtxCreate(&context, 0, device);
#endif
			SPDLOG_INFO(
				"CUDA context for thread {} has been set to {:x}",
				gettid(), (uintptr_t)context);
		}
		SPDLOG_INFO(
			"Map {} (nv_gpu_shared_array_map_impl) shared array",
			name.c_str());
		map_impl_ptr = memory.construct<nv_gpu_shared_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries);
		init_refcnt();
		shm_holder.global_shared_memory.set_enable_mock(true);
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP: {
		shm_holder.global_shared_memory.set_enable_mock(false);
		if (!device) {
			cuDeviceGet(&device, 0);
#if CUDA_VERSION >= 13000
			cuCtxCreate(&context, nullptr, 0, device);
#else
			cuCtxCreate(&context, 0, device);
#endif
			SPDLOG_INFO(
				"CUDA context for thread {} has been set to {:x}",
				gettid(), (uintptr_t)context);
		}
		SPDLOG_INFO("Map {} (array_map_kernel_gpu_impl) shared array",
			    name.c_str());
		map_impl_ptr = memory.construct<array_map_kernel_gpu_impl>(
			boost::interprocess::anonymous_instance)(
			memory, attr.kernel_bpf_map_id, value_size,
			max_entries);
		init_refcnt();
		shm_holder.global_shared_memory.set_enable_mock(true);
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP: {
		shm_holder.global_shared_memory.set_enable_mock(false);
		if (!device) {
			cuDeviceGet(&device, 0);
#if CUDA_VERSION >= 13000
			// CUDA 13.0+ uses 4-parameter cuCtxCreate_v4
			cuCtxCreate(&context, nullptr, 0, device);
#else
			// CUDA 12.x and earlier use 3-parameter cuCtxCreate
			cuCtxCreate(&context, 0, device);
#endif
			SPDLOG_INFO(
				"CUDA context for thread {} has been set to {:x}",
				gettid(), (uintptr_t)context);
		}
		auto thread_count = get_thread_count(attr);
		SPDLOG_INFO(
			"Map {} (nv_gpu_ringbuf_map_impl) has space for thread count {}",
			name.c_str(), thread_count);
		const uint64_t requested_thread_count = thread_count;
		while (thread_count > 0) {
			try {
				map_impl_ptr = memory.construct<
					nv_gpu_ringbuf_map_impl>(
					boost::interprocess::anonymous_instance)(
					memory, value_size, max_entries,
					thread_count);
				break;
			} catch (const boost::interprocess::bad_alloc &) {
				if (thread_count <= 1) {
					shm_holder.global_shared_memory
						.set_enable_mock(true);
					throw;
				}
				thread_count = std::max<uint64_t>(
					1, thread_count / 2);
			}
		}
		if (thread_count != requested_thread_count) {
			SPDLOG_WARN(
				"Clamped GPU ringbuf thread count from {} to {} due to shared memory pressure; override via BPFTIME_MAP_GPU_THREAD_COUNT",
				requested_thread_count, thread_count);
		}
		init_refcnt();
		shm_holder.global_shared_memory.set_enable_mock(true);
		return 0;
	}
	// HOST versions: use boost::interprocess + cudaHostRegister (for Tegra)
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP: {
		// BPFTIME_MAP_GPU_THREAD_COUNT as for 1502 (which integrated GPUs
		// create as this type); kept in attr, which sizes the values bpf()
		// returns (get_userspace_value_size).
		attr.gpu_thread_count = get_thread_count(attr);
		SPDLOG_INFO(
			"Map {} (nv_gpu_array_host_map_impl) has space for thread count {}",
			name.c_str(), attr.gpu_thread_count);
		map_impl_ptr = memory.construct<nv_gpu_array_host_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries, attr.gpu_thread_count);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP: {
		SPDLOG_INFO(
			"Map {} (nv_gpu_shared_array_host_map_impl) shared array",
			name.c_str());
		map_impl_ptr =
			memory.construct<nv_gpu_shared_array_host_map_impl>(
				boost::interprocess::anonymous_instance)(
				memory, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP: {
		map_impl_ptr = memory.construct<nv_gpu_thread_local_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP: {
		map_impl_ptr = memory.construct<nv_gpu_device_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries, 1, false);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP: {
		map_impl_ptr = memory.construct<nv_gpu_device_hash_map_impl>(
			boost::interprocess::anonymous_instance)(memory,
								 max_entries);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP: {
		// the geometry from the declaration alone: no CUDA call (the
		// device block is each producer's, made by its agent)
		map_impl_ptr = memory.construct<nv_gpu_record_stream_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries, flags);
		init_refcnt();
		return 0;
	}
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP: {
		// thread indices per key as 1502/1512, kept in attr (it sizes
		// the values bpf() returns)
		attr.gpu_thread_count = get_thread_count(attr);
		map_impl_ptr = memory.construct<nv_gpu_device_array_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, value_size, max_entries, attr.gpu_thread_count,
			true);
		init_refcnt();
		return 0;
	}
#endif
	case bpf_map_type::BPF_MAP_TYPE_LPM_TRIE: {
		map_impl_ptr = memory.construct<lpm_trie_map_impl>(
			boost::interprocess::anonymous_instance)(
			memory, key_size, value_size, max_entries);
		init_refcnt();
		return 0;
	}
	default:
		if (bpftime_get_runtime_config().allow_non_buildin_map_types) {
			SPDLOG_INFO("non-builtin map type: {}", (int)type);
			map_impl_ptr = nullptr;
			auto func_ptr =
				global_map_ops_table[(int)type].alloc_map;
			if (func_ptr) {
				return func_ptr(id, name.c_str(), attr);
			}
			return 0;
		} else {
			SPDLOG_ERROR("[map_init] Unsupported map type: {}",
				     (int)type);
			errno = EINVAL;
			return -1;
		}
	}
	return 0;
}

void bpf_map_handler::map_free(managed_shared_memory &memory) const
{
	if (map_impl_ptr.get() == nullptr) {
		return;
	}
	void *impl = map_impl_ptr.get();

	if (map_refcnt_ptr.get() != nullptr) {
		auto prev = map_refcnt_ptr->fetch_sub(1,
						      std::memory_order_acq_rel);
		if (prev > 1) {
			map_impl_ptr = nullptr;
			map_refcnt_ptr = nullptr;
			return;
		}
		memory.destroy_ptr(map_refcnt_ptr.get());
		map_refcnt_ptr = nullptr;
	}

	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH:
		memory.destroy_ptr(static_cast<hash_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_ARRAY:
		memory.destroy_ptr(static_cast<array_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_RINGBUF:
		memory.destroy_ptr(static_cast<ringbuf_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_PERF_EVENT_ARRAY:
		memory.destroy_ptr(
			static_cast<perf_event_array_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_ARRAY:
		memory.destroy_ptr(static_cast<per_cpu_array_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH:
		memory.destroy_ptr(static_cast<per_cpu_hash_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_QUEUE:
		memory.destroy_ptr(static_cast<queue_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_STACK:
		memory.destroy_ptr(static_cast<stack_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER:
		memory.destroy_ptr(static_cast<bloom_filter_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY:
		memory.destroy_ptr(static_cast<cgroup_array_map_impl *>(impl));
		break;
#ifdef BPFTIME_BUILD_WITH_LIBBPF
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE:
		memory.destroy_ptr(static_cast<stack_trace_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY:
		memory.destroy_ptr(
			static_cast<array_map_kernel_user_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_HASH:
		memory.destroy_ptr(
			static_cast<hash_map_kernel_user_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY:
		memory.destroy_ptr(
			static_cast<percpu_array_map_kernel_user_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY:
		memory.destroy_ptr(
			static_cast<perf_event_array_kernel_user_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY:
		memory.destroy_ptr(static_cast<prog_array_map_impl *>(impl));
		break;
#endif
	case bpf_map_type::BPF_MAP_TYPE_ARRAY_OF_MAPS:
		memory.destroy_ptr(static_cast<array_map_of_maps_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_HASH_OF_MAPS:
		memory.destroy_ptr(static_cast<hash_map_of_maps_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH:
		memory.destroy_ptr(static_cast<lru_var_hash_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_LPM_TRIE:
		memory.destroy_ptr(static_cast<lpm_trie_map_impl *>(impl));
		break;
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_shared_hash_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_per_thread_array_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_shared_array_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_ringbuf_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP: {
		memory.destroy_ptr(
			static_cast<array_map_kernel_gpu_impl *>(impl));
		break;
	}
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_array_host_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_shared_array_host_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_thread_local_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP:
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_device_array_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_device_hash_map_impl *>(impl));
		break;
	case bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP:
		memory.destroy_ptr(
			static_cast<nv_gpu_record_stream_map_impl *>(impl));
		break;
#endif
	default:
		auto func_ptr = global_map_ops_table[(int)type].map_free;
		if (func_ptr) {
			func_ptr(id);
		} else {
			SPDLOG_ERROR("[map_free] Unsupported map type: {}",
				     (int)type);
		}
	}
	map_impl_ptr = nullptr;
	map_refcnt_ptr = nullptr;
	return;
}
std::optional<stack_trace_map_impl *>
bpf_map_handler::try_get_stack_trace_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_STACK_TRACE)
		return {};
	return static_cast<stack_trace_map_impl *>(map_impl_ptr.get());
}
std::optional<cgroup_array_map_impl *>
bpf_map_handler::try_get_cgroup_array_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_CGROUP_ARRAY)
		return {};
	return static_cast<cgroup_array_map_impl *>(map_impl_ptr.get());
}
#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
std::optional<nv_gpu_device_hash_map_impl *>
bpf_map_handler::try_get_device_hash_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP)
		return {};
	return static_cast<nv_gpu_device_hash_map_impl *>(map_impl_ptr.get());
}
std::optional<nv_gpu_record_stream_map_impl *>
bpf_map_handler::try_get_record_stream_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP)
		return {};
	return static_cast<nv_gpu_record_stream_map_impl *>(
		map_impl_ptr.get());
}
#endif
std::optional<perf_event_array_kernel_user_impl *>
bpf_map_handler::try_get_shared_perf_event_array_map_impl() const
{
	if (type != bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY)
		return {};
	return static_cast<perf_event_array_kernel_user_impl *>(
		map_impl_ptr.get());
}
uint64_t bpf_map_handler::get_gpu_map_max_thread_count() const
{
#if !defined(BPFTIME_ENABLE_CUDA_ATTACH)
	return 0;
#endif

#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	if (this->type == bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP) {
		return static_cast<nv_gpu_per_thread_array_map_impl *>(
			       map_impl_ptr.get())
			->get_max_thread_count();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP ||
	    this->type == bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP) {
		return 1;
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP) {
		return static_cast<nv_gpu_ringbuf_map_impl *>(
			       map_impl_ptr.get())
			->get_max_thread_count();
	}

#ifdef BPFTIME_BUILD_WITH_LIBBPF
	if (this->type == bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_ARRAY) {
		return 1;
	}
#endif

	if (this->type == bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP) {
		return static_cast<nv_gpu_array_host_map_impl *>(
			       map_impl_ptr.get())
			->get_max_thread_count();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP) {
		return 1;
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP ||
	    this->type ==
		    bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP) {
		return static_cast<nv_gpu_device_array_map_impl *>(
			       map_impl_ptr.get())
			->get_max_thread_count();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP) {
		// pack_map_info(E, S, has_buffers) of this process's block
		// (0: none), made by the pre-pass
		uint64_t packed = 0;
		recstream_agent::find_block(
			static_cast<nv_gpu_record_stream_map_impl *>(
				map_impl_ptr.get()),
			&packed);
		return packed;
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP) {
		// the shards of this process's device copy (0: none)
		uint64_t shards = 0;
		if (gpu_model::find_device_hash_copy(
			    static_cast<nv_gpu_device_hash_map_impl *>(
				    map_impl_ptr.get()),
			    &shards) == 0)
			return 0;
		return shards;
	}
#endif

	SPDLOG_DEBUG("Not a GPU map!");
	return 0;
}
void *bpf_map_handler::get_gpu_map_extra_buffer() const
{
#if !defined(BPFTIME_ENABLE_CUDA_ATTACH)
	return nullptr;
#endif

#if defined(BPFTIME_ENABLE_CUDA_ATTACH)
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP) {
		return (void *)static_cast<nv_gpu_shared_hash_map_impl *>(
			       map_impl_ptr.get())
			->get_gpu_mem_buffer();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP) {
		return (void *)static_cast<nv_gpu_per_thread_array_map_impl *>(
			       map_impl_ptr.get())
			->get_gpu_mem_buffer();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP) {
		return (void *)static_cast<nv_gpu_shared_array_map_impl *>(
			       map_impl_ptr.get())
			->get_gpu_mem_buffer();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_RINGBUF_MAP) {
		return (void *)static_cast<nv_gpu_ringbuf_map_impl *>(
			       map_impl_ptr.get())
			->get_gpu_mem_buffer();
	}
	if (this->type ==
	    bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP) {
		return (void *)static_cast<array_map_kernel_gpu_impl *>(
			       map_impl_ptr.get())
			->try_initialize_for_agent_and_get_mapped_address();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP) {
		return (void *)static_cast<nv_gpu_array_host_map_impl *>(
			       map_impl_ptr.get())
			->get_gpu_mem_buffer();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP) {
		return (void *)static_cast<nv_gpu_shared_array_host_map_impl *>(
			       map_impl_ptr.get())
			->get_gpu_mem_buffer();
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP ||
	    this->type ==
		    bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP) {
		auto *impl = static_cast<nv_gpu_device_array_map_impl *>(
			map_impl_ptr.get());
		auto device = impl->get_gpu_mem_buffer();
		// The agent delivers into this map for the rest of the
		// process: one reference per process, taken with the first
		// device copy, never returned (as the array bindings' at
		// abrupt exit), so a tool's close cannot free it meanwhile.
		static std::mutex pinned_mutex;
		static std::vector<const void *> pinned;
		if (device != 0) {
			std::lock_guard<std::mutex> g(pinned_mutex);
			if (std::find(pinned.begin(), pinned.end(), impl) ==
			    pinned.end()) {
				inc_map_refcount();
				pinned.push_back(impl);
			}
		}
		return (void *)device;
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP) {
		// this process's block (full or counters-only), made by the
		// pre-pass, or NULL: refused or none (never made here)
		return (void *)recstream_agent::find_block(
			static_cast<nv_gpu_record_stream_map_impl *>(
				map_impl_ptr.get()),
			nullptr);
	}
	if (this->type == bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP) {
		// this process's device copy, made by the attach context's
		// pre-pass (plan D11a), or NULL: never made here (this runs
		// under the map-binding mutex)
		return (void *)gpu_model::find_device_hash_copy(
			static_cast<nv_gpu_device_hash_map_impl *>(
				map_impl_ptr.get()),
			nullptr);
	}
#endif

	// CPU maps (a printk format array) are asked too: not a warning.
	SPDLOG_DEBUG("Not a GPU map!");
	return nullptr;
}
int bpftime_register_map_ops(int map_type, bpftime_map_ops *ops)
{
	if (map_type < 0 || map_type >= (int)bpf_map_type::BPF_MAP_TYPE_MAX) {
		SPDLOG_ERROR("Invalid map type: {}", map_type);
		return -1;
	}
	global_map_ops_table[map_type] = *ops;
	return 0;
}

// Queue/stack map helper functions implementation
// The kernel drops write access to a frozen map for every syscall command
// (map_get_sys_perms): push, pop and lookup-and-delete too.
long bpf_map_handler::map_push_elem(const void *value, uint64_t flags,
				    bool from_syscall) const
{
	if (from_syscall && is_frozen()) {
		errno = EPERM;
		return -1;
	}
	const auto do_push = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->map_push_elem(value, flags);
		} else {
			return impl->map_push_elem(value, flags);
		}
	};

	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_push(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_push(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		auto impl = static_cast<bloom_filter_map_impl *>(
			map_impl_ptr.get());
		return do_push(impl);
	}
	default:
		SPDLOG_ERROR("map_push_elem not supported for map type: {}",
			     (int)type);
		return -ENOTSUP;
	}
}

long bpf_map_handler::map_pop_elem(void *value, bool from_syscall) const
{
	if (from_syscall && is_frozen()) {
		errno = EPERM;
		return -1;
	}
	const auto do_pop = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->map_pop_elem(value);
		} else {
			return impl->map_pop_elem(value);
		}
	};

	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_pop(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_pop(impl);
	}
	default:
		SPDLOG_ERROR("map_pop_elem not supported for map type: {}",
			     (int)type);
		return -ENOTSUP;
	}
}

// BPF_MAP_LOOKUP_AND_DELETE_ELEM, the syscall's command only. Dispatched by
// map type as the kernel's map_lookup_and_delete_elem
// (kernel/bpf/syscall.c): a keyless pop for queues and stacks, the element
// of `key` for the hash variants and stack trace maps (value in the syscall
// layout).
long bpf_map_handler::map_lookup_and_delete_elem(const void *key, void *value,
						 bool from_syscall) const
{
	if (is_frozen()) {
		errno = EPERM;
		return -1;
	}
	// Backends that declare should_lock: the handler owns their lock.
	const auto do_lookup_and_delete = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->lookup_and_delete(key, value, from_syscall);
		} else {
			return impl->lookup_and_delete(key, value, from_syscall);
		}
	};
	// The kernel copies key and value from and to the caller: a bad
	// pointer is EFAULT, and nothing is removed. A null key crashed the
	// hash paths, and a null value deleted the key without returning it
	// (null is the striped hash's "no copy").
	const bool keyed = type == bpf_map_type::BPF_MAP_TYPE_HASH ||
			   type == bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH ||
			   type == bpf_map_type::BPF_MAP_TYPE_LRU_HASH ||
			   type == bpf_map_type::BPF_MAP_TYPE_STACK_TRACE;
	const bool popped = type == bpf_map_type::BPF_MAP_TYPE_QUEUE ||
			    type == bpf_map_type::BPF_MAP_TYPE_STACK;
	if ((keyed && key == nullptr) || ((keyed || popped) && value == nullptr)) {
		errno = EFAULT;
		return -1;
	}
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_QUEUE:
	case bpf_map_type::BPF_MAP_TYPE_STACK:
		// map_pop_elem takes map_lock for queue and stack
		// (should_lock = true).
		return map_pop_elem(value, true);
	case bpf_map_type::BPF_MAP_TYPE_HASH: {
		auto impl = static_cast<hash_map_impl *>(map_impl_ptr.get());
		// Locks its stripes itself.
		return impl->lookup_and_delete_userspace(key, value);
	}
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH: {
		auto impl = static_cast<per_cpu_hash_map_impl *>(
			map_impl_ptr.get());
		std::optional<bpftime_lock_guard> guard;
		if constexpr (per_cpu_hash_map_impl::should_lock)
			guard.emplace(map_lock);
		return impl->lookup_and_delete_userspace(key, value);
	}
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH:
		return do_lookup_and_delete(
			static_cast<lru_var_hash_map_impl *>(map_impl_ptr.get()));
	case bpf_map_type::BPF_MAP_TYPE_STACK_TRACE:
		return do_lookup_and_delete(
			static_cast<stack_trace_map_impl *>(map_impl_ptr.get()));
	default:
		// The kernel: ENOTSUPP (524, kernel-internal, not ENOTSUP) for
		// the other map types.
		errno = 524;
		return -1;
	}
}

long bpf_map_handler::map_peek_elem(void *value, bool from_syscall) const
{
	const auto do_peek = [&](auto *impl) -> long {
		if (impl->should_lock) {
			bpftime_lock_guard guard(map_lock);
			return impl->map_peek_elem(value);
		} else {
			return impl->map_peek_elem(value);
		}
	};

	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_QUEUE: {
		auto impl = static_cast<queue_map_impl *>(map_impl_ptr.get());
		return do_peek(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_STACK: {
		auto impl = static_cast<stack_map_impl *>(map_impl_ptr.get());
		return do_peek(impl);
	}
	case bpf_map_type::BPF_MAP_TYPE_BLOOM_FILTER: {
		auto impl = static_cast<bloom_filter_map_impl *>(
			map_impl_ptr.get());
		return do_peek(impl);
	}
	default:
		SPDLOG_ERROR("map_peek_elem not supported for map type: {}",
			     (int)type);
		return -ENOTSUP;
	}
}

#if BPFTIME_ENABLE_MAP_USAGE_STATS
bool bpf_map_handler::usage_key_present(const void *key, bool from_syscall) const
{
	switch (type) {
	case bpf_map_type::BPF_MAP_TYPE_HASH:
	case bpf_map_type::BPF_MAP_TYPE_LRU_HASH:
	case bpf_map_type::BPF_MAP_TYPE_PERCPU_HASH:
	case bpf_map_type::BPF_MAP_TYPE_LRU_PERCPU_HASH:
		return map_lookup_elem_uncounted(key, from_syscall) != nullptr;
	default:
		return true; // Arrays: every in-range key exists.
	}
}

const void *bpf_map_handler::map_lookup_elem(const void *key,
					     bool from_syscall) const
{
	const void *result = map_lookup_elem_uncounted(key, from_syscall);
	map_usage::record_lookup(*this, result, from_syscall);
	return result;
}

long bpf_map_handler::map_update_elem(const void *key, const void *value,
				      uint64_t flags, bool from_syscall) const
{
	const bool existed =
		map_usage::enabled() && usage_key_present(key, from_syscall);
	long result = map_update_elem_uncounted(key, value, flags, from_syscall);
	map_usage::record_update(*this, result, existed, from_syscall);
	return result;
}

long bpf_map_handler::map_delete_elem(const void *key, bool from_syscall) const
{
	long result = map_delete_elem_uncounted(key, from_syscall);
	map_usage::record_delete(*this, result, from_syscall);
	return result;
}
#endif
} // namespace bpftime
