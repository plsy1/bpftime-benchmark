/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2022, eunomia-bpf org
 * All rights reserved.
 */
#include "bpftime_shm.hpp"
#include "bpf_map/map_production_ab.hpp"
#include "handler/map_handler.hpp"
#include "handler/memfd_handler.hpp"
#include <ebpf-vm.h>
#include "handler/epoll_handler.hpp"
#include "handler/handler_manager.hpp"
#include "handler/link_handler.hpp"
#include "handler/perf_event_handler.hpp"
#include "spdlog/spdlog.h"
#include <bpftime_shm_internal.hpp>
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <bpf_map/array_map_binding.hpp>
#if __linux__
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/epoll.h>
#include <climits>
#include <linux/futex.h>
#include <sys/syscall.h>
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
#include <cuda_runtime.h>
#include <cuda_runtime_api.h>
#include <cuda.h>
#include <bpf_attach_ctx.hpp>
namespace bpftime
{
void stop_cuda_watcher_before_shm_unmap();
} // namespace bpftime
#endif
#elif __APPLE__
#include "bpftime_epoll.h"
#endif
#include <unistd.h>
#include <variant>
#include <sys/mman.h>

static bool global_shm_initialized = false;

extern "C" void bpftime_initialize_global_shm(bpftime::shm_open_type type)
{
	using namespace bpftime;
	// Use placement new, which will not allocate memory, but just
	// call the constructor
	new (&shm_holder.global_shared_memory) bpftime_shm(type);
	global_shm_initialized = true;
	global_shm_released.store(false, std::memory_order_release);
	SPDLOG_INFO("Global shm initialized");
}

extern "C" void bpftime_destroy_global_shm()
{
	using namespace bpftime;
	if (global_shm_initialized) {
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
		stop_cuda_watcher_before_shm_unmap();
#endif
		// Before unmapping: programs triggered from now on are skipped.
		global_shm_released.store(true, std::memory_order_release);
		// SPDLOG_INFO("Global shm destructed");
		shm_holder.global_shared_memory.~bpftime_shm();
		// Make this idempotent: clear the flag so a later explicit call
		// or the __destruct_shm static destructor does not destroy the
		// already-destroyed object a second time.
		global_shm_initialized = false;
		// Why not spdlog? because global variables that spdlog used
		// were already destroyed..
#ifdef DEBUG
		fprintf(stderr, "INFO [%d]: Global shm destructed\n",
			(int)getpid());
#endif
	}
}

extern "C" bool bpftime_global_shm_is_initialized()
{
	return global_shm_initialized;
}

extern "C" void bpftime_remove_global_shm()
{
	using namespace bpftime;
	if (boost::interprocess::shared_memory_object::remove(
		    get_global_shm_name()) != false) {
		SPDLOG_INFO("Global shm removed");
	}
}

static __attribute__((destructor(65535))) void __destruct_shm()
{
	// If the global shm was never successfully initialized (e.g. a process
	// that links the runtime but never created/opened shm, or whose
	// bpftime_shm constructor threw on the expected "shm not ready yet"
	// path), the object is uninitialized — touching it (get_open_type /
	// remove_pid_from_alive_agent_set) would read garbage and can crash on
	// exit. Bail out before any access.
	if (!global_shm_initialized)
		return;
	// This usually indicates that the living shared memory object is used
	// by an agent instance
	if (bpftime::shm_holder.global_shared_memory.get_open_type() ==
	    bpftime::shm_open_type::SHM_OPEN_ONLY) {
		// Try our best to remove the current pid from alive agent's set
		int self_pid = getpid();
		// It doesn't matter if the current pid is not in the set
		bpftime::shm_holder.global_shared_memory
			.remove_pid_from_alive_agent_set(self_pid);
	}

	bpftime_destroy_global_shm();
}

namespace bpftime
{

bpftime_shm_holder shm_holder;
std::atomic<bool> global_shm_released{ false };

namespace
{
class pid_set_scoped_lock {
public:
	explicit pid_set_scoped_lock(
		boost::interprocess::interprocess_mutex *mutex)
		: mutex(mutex)
	{
		if (mutex == nullptr) {
			locked = true;
			return;
		}

		const auto deadline = std::chrono::steady_clock::now() +
				      std::chrono::milliseconds(250);
		do {
			try {
				if (mutex->try_lock()) {
					locked = true;
					return;
				}
			} catch (const std::exception &ex) {
				SPDLOG_WARN(
					"Unable to lock bpftime pid set: {}",
					ex.what());
				return;
			} catch (...) {
				SPDLOG_WARN(
					"Unable to lock bpftime pid set");
				return;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (std::chrono::steady_clock::now() < deadline);

		SPDLOG_WARN("Timed out locking bpftime pid set");
	}

	pid_set_scoped_lock(const pid_set_scoped_lock &) = delete;
	pid_set_scoped_lock &
	operator=(const pid_set_scoped_lock &) = delete;

	~pid_set_scoped_lock()
	{
		if (locked && mutex != nullptr) {
			try {
				mutex->unlock();
			} catch (const std::exception &ex) {
				SPDLOG_WARN(
					"Unable to unlock bpftime pid set: {}",
					ex.what());
			} catch (...) {
				SPDLOG_WARN("Unable to unlock bpftime pid set");
			}
		}
	}

	bool owns_lock() const noexcept { return locked; }

private:
	boost::interprocess::interprocess_mutex *mutex = nullptr;
	bool locked = false;
};
} // namespace

shm_lifecycle_lock::shm_lifecycle_lock(const char *shm_name) noexcept
{
#if __linux__
	try {
		std::string sanitized;
		for (const unsigned char ch :
		     std::string(shm_name == nullptr ? "" : shm_name)) {
			if (std::isalnum(ch) || ch == '_' || ch == '-' ||
			    ch == '.') {
				sanitized.push_back(static_cast<char>(ch));
			} else {
				sanitized.push_back('_');
			}
		}
		if (sanitized.empty()) {
			sanitized = "default";
		}
		std::string lock_path =
			"/tmp/bpftime-shm-" + sanitized + ".lock";
		lock_fd = open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC,
			       0666);
		if (lock_fd < 0) {
			return;
		}
		(void)fchmod(lock_fd, 0666);
		while (flock(lock_fd, LOCK_EX) != 0) {
			if (errno != EINTR) {
				close(lock_fd);
				lock_fd = -1;
				return;
			}
		}
	} catch (...) {
		if (lock_fd >= 0) {
			close(lock_fd);
			lock_fd = -1;
		}
	}
#else
	(void)shm_name;
#endif
}

shm_lifecycle_lock::~shm_lifecycle_lock()
{
#if __linux__
	if (lock_fd >= 0) {
		(void)flock(lock_fd, LOCK_UN);
		close(lock_fd);
	}
#endif
}

// Check whether a certain pid was already equipped with syscall tracer
// Using a set stored in the shared memory
bool bpftime_shm::check_syscall_trace_setup(int pid)
{
	if (syscall_installed_pids == nullptr) {
		return false;
	}
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	return syscall_installed_pids->contains(pid);
}

// Set whether a certain pid was already equipped with syscall tracer
// Using a set stored in the shared memory
void bpftime_shm::set_syscall_trace_setup(int pid, bool whether)
{
	if (syscall_installed_pids == nullptr) {
		return;
	}
	auto update = [&]() {
		if (whether) {
			syscall_installed_pids->insert(pid);
		} else {
			syscall_installed_pids->erase(pid);
		}
	};
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return;
	}
	update();
}

const bpf_map_handler *bpftime_shm::try_get_map_handler(int fd) const
{
	if (!is_map_fd(fd)) {
		errno = ENOENT;
		return nullptr;
	}
	return &std::get<bpftime::bpf_map_handler>(manager->get_handler(fd));
}

uint32_t bpftime_shm::bpf_map_value_size(int fd) const
{
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->get_userspace_value_size() : 0;
}

const void *bpftime_shm::bpf_map_lookup_elem(int fd, const void *key,
					     bool from_syscall) const
{
	const auto mode = get_map_production_ab_mode();
	if (!from_syscall &&
	    (mode == map_production_ab_mode::cache_control ||
	     mode == map_production_ab_mode::cached_handler ||
	     mode == map_production_ab_mode::direct_map)) {
		static thread_local std::vector<const bpf_map_handler *> cache;
		if (cache.empty())
			cache.resize(manager->size(), nullptr);
		if (fd < 0 || (std::size_t)fd >= cache.size())
			return nullptr;
		auto *&handler = cache[fd];
		if (!handler)
			handler = try_get_map_handler(fd);
		if (!handler)
			return nullptr;
		if (mode == map_production_ab_mode::cache_control) {
			auto *normal = try_get_map_handler(fd);
			return normal ? normal->map_lookup_elem(key, false) : nullptr;
		}
		return mode == map_production_ab_mode::direct_map ?
			       handler->diagnostic_direct_lookup(key) :
			       handler->map_lookup_elem(key, false);
	}
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->map_lookup_elem(key, from_syscall) : nullptr;
}

long bpftime_shm::bpf_map_update_elem(int fd, const void *key,
				      const void *value, uint64_t flags,
				      bool from_syscall) const
{
	const auto mode = get_map_production_ab_mode();
	if (!from_syscall &&
	    (mode == map_production_ab_mode::cache_control ||
	     mode == map_production_ab_mode::cached_handler ||
	     mode == map_production_ab_mode::direct_map)) {
		static thread_local std::vector<const bpf_map_handler *> cache;
		if (cache.empty())
			cache.resize(manager->size(), nullptr);
		if (fd < 0 || (std::size_t)fd >= cache.size())
			return -1;
		auto *&handler = cache[fd];
		if (!handler)
			handler = try_get_map_handler(fd);
		if (!handler)
			return -1;
		if (mode == map_production_ab_mode::cache_control) {
			auto *normal = try_get_map_handler(fd);
			return normal ? normal->map_update_elem(key, value, flags,
							 false) : -1;
		}
		return mode == map_production_ab_mode::direct_map ?
			       handler->diagnostic_direct_update(key, value, flags) :
			       handler->map_update_elem(key, value, flags, false);
	}
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->map_update_elem(key, value, flags,
						  from_syscall) :
			 -1;
}

long bpftime_shm::bpf_delete_elem(int fd, const void *key,
				  bool from_syscall) const
{
	const auto mode = get_map_production_ab_mode();
	if (!from_syscall &&
	    (mode == map_production_ab_mode::cache_control ||
	     mode == map_production_ab_mode::cached_handler ||
	     mode == map_production_ab_mode::direct_map)) {
		static thread_local std::vector<const bpf_map_handler *> cache;
		if (cache.empty())
			cache.resize(manager->size(), nullptr);
		if (fd < 0 || (std::size_t)fd >= cache.size())
			return -1;
		auto *&handler = cache[fd];
		if (!handler)
			handler = try_get_map_handler(fd);
		if (!handler)
			return -1;
		if (mode == map_production_ab_mode::cache_control) {
			auto *normal = try_get_map_handler(fd);
			return normal ? normal->map_delete_elem(key, false) : -1;
		}
		return mode == map_production_ab_mode::direct_map ?
			       handler->diagnostic_direct_delete(key) :
			       handler->map_delete_elem(key, false);
	}
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->map_delete_elem(key, from_syscall) : -1;
}

long bpftime_shm::bpf_map_push_elem(int fd, const void *value, uint64_t flags,
				    bool from_syscall) const
{
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->map_push_elem(value, flags, from_syscall) : -1;
}

long bpftime_shm::bpf_map_pop_elem(int fd, void *value, bool from_syscall) const
{
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->map_pop_elem(value, from_syscall) : -1;
}

long bpftime_shm::bpf_map_lookup_and_delete_elem(int fd, const void *key,
						 void *value,
						 bool from_syscall) const
{
	auto *handler = try_get_map_handler(fd);
	return handler ?
		       handler->map_lookup_and_delete_elem(key, value,
							   from_syscall) :
		       -1;
}

long bpftime_shm::bpf_map_peek_elem(int fd, void *value,
				    bool from_syscall) const
{
	auto *handler = try_get_map_handler(fd);
	return handler ? handler->map_peek_elem(value, from_syscall) : -1;
}

int bpftime_shm::bpf_map_get_next_key(int fd, const void *key, void *next_key,
				      bool from_syscall) const
{
	auto *handler = try_get_map_handler(fd);
	return handler ?
		       handler->bpf_map_get_next_key(key, next_key,
						     from_syscall) :
		       -1;
}

int bpftime_shm::add_kprobe(std::optional<int> fd, const char *func_name,
			    uint64_t addr, bool retprobe, size_t ref_ctr_off)
{
	int new_fd = fd.has_value() ? *fd : open_fake_fd();
	SPDLOG_DEBUG(
		"Set fd {} to kprobe, func_name={},addr={:x},retprobe={},ref_ctr_off={}",
		new_fd, func_name, addr, retprobe, ref_ctr_off);

	return manager->set_handler(
		new_fd,
		bpftime::bpf_perf_event_handler(retprobe, addr, func_name,
						ref_ctr_off, segment),
		segment);
}
int bpftime_shm::add_uprobe(int fd, int pid, const char *name, uint64_t offset,
			    bool retprobe, size_t ref_ctr_off)
{
	if (fd < 0) {
		// if fd is negative, we need to create a new fd for allocating
		fd = open_fake_fd();
	}
	SPDLOG_DEBUG("Set fd {} to uprobe, pid={}, name={}, offset={}", fd, pid,
		     name, offset);
	return manager->set_handler(
		fd,
		bpftime::bpf_perf_event_handler{ retprobe, offset, pid, name,
						 ref_ctr_off, segment },
		segment);
}

int bpftime_shm::add_uprobe_override(int fd, int pid, const char *name,
				     uint64_t offset, bool is_replace)
{
	if (fd < 0) {
		// if fd is negative, we need to create a new fd for allocating
		fd = open_fake_fd();
	}
	SPDLOG_DEBUG("Set fd {} to ureplace, pid={}, name={}, offset={}", fd,
		     pid, name, offset);
	if (is_replace) {
		return manager->set_handler(
			fd,
			bpf_perf_event_handler(
				bpf_event_type::BPF_TYPE_UREPLACE, offset, pid,
				name, segment, true),
			segment);
	} else {
		return manager->set_handler(
			fd,
			bpf_perf_event_handler(
				bpf_event_type::BPF_TYPE_UPROBE_OVERRIDE,
				offset, pid, name, segment, true),
			segment);
	}
}

int bpftime_shm::add_tracepoint(int fd, int pid, int32_t tracepoint_id)
{
	if (fd < 0) {
		// if fd is negative, we need to create a new fd for allocating
		fd = open_fake_fd();
	}
	return manager->set_handler(
		fd,
		bpftime::bpf_perf_event_handler(pid, tracepoint_id, segment),
		segment);
}

int bpftime_shm::add_software_perf_event(int cpu, int32_t sample_type,
					 int64_t config,
					 software_perf_event_wakeup wakeup)
{
	return add_software_perf_event(open_fake_fd(), cpu, sample_type,
				       config, wakeup);
}

int bpftime_shm::add_software_perf_event(int fd, int cpu, int32_t sample_type,
					 int64_t config,
					 software_perf_event_wakeup wakeup)
{
	return manager->set_handler(
		fd,
		bpftime::bpf_perf_event_handler(cpu, sample_type, config,
						segment, wakeup),
		segment);
}

int bpftime_shm::attach_perf_to_bpf(int perf_fd, int bpf_fd,
				    std::optional<uint64_t> cookie)
{
	if (!is_perf_fd(perf_fd)) {
		SPDLOG_ERROR("Fd {} is not a perf fd", perf_fd);
		errno = ENOENT;
		return -1;
	}
	return add_bpf_prog_attach_target(perf_fd, bpf_fd, cookie);
}

int bpftime_shm::add_bpf_prog_attach_target(int perf_fd, int bpf_fd,
					    std::optional<uint64_t> cookie)
{
	SPDLOG_DEBUG("Try attaching prog fd {} to perf fd {}, with cookie = {}",
		     bpf_fd, perf_fd, cookie.has_value());
	if (cookie) {
		SPDLOG_DEBUG("With cookie: {}", *cookie);
	}

	if (!is_prog_fd(bpf_fd)) {
		SPDLOG_ERROR("Fd {} is not a prog fd", bpf_fd);
		errno = ENOENT;
		return -1;
	}
	int next_id = open_fake_fd();
	if (next_id < 0) {
		SPDLOG_ERROR("Unable to find an available id: {}", next_id);
		return -ENOSPC;
	}
	manager->set_handler(next_id, bpf_link_handler(bpf_fd, perf_fd, cookie),
			     segment);
	return next_id;
}

int bpftime_shm::perf_event_enable(int fd) const
{
	if (!is_perf_fd(fd)) {
		errno = ENOENT;
		return -1;
	}
	auto &handler = std::get<bpftime::bpf_perf_event_handler>(
		manager->get_handler(fd));
	return handler.enable();
}

int bpftime_shm::perf_event_disable(int fd) const
{
	if (!is_perf_fd(fd)) {
		errno = ENOENT;
		return -1;
	}
	auto &handler = std::get<bpftime::bpf_perf_event_handler>(
		manager->get_handler(fd));
	return handler.disable();
}

int bpftime_shm::add_software_perf_event_to_epoll(int swpe_fd, int epoll_fd,
						  epoll_data_t extra_data)
{
	if (!is_epoll_fd(epoll_fd)) {
		SPDLOG_ERROR("Fd {} is expected to be an epoll fd", epoll_fd);
		errno = EINVAL;
		return -1;
	}
	auto &epoll_inst =
		std::get<epoll_handler>(manager->get_handler(epoll_fd));
	if (!is_software_perf_event_handler_fd(swpe_fd)) {
		SPDLOG_ERROR(
			"Fd {} is expected to be an software perf event handler",
			swpe_fd);
		errno = EINVAL;
		return -1;
	}
	auto &perf_handler =
		std::get<bpf_perf_event_handler>(manager->get_handler(swpe_fd));
	if (perf_handler.type != (int)bpf_event_type::PERF_TYPE_SOFTWARE) {
		SPDLOG_ERROR(
			"Expected perf fd {} to be a software perf event instance",
			swpe_fd);
		errno = EINVAL;
		return -1;
	}
	if (auto ptr = perf_handler.try_get_software_perf_data_weak_ptr();
	    ptr.has_value()) {
		epoll_inst.files.emplace_back(ptr.value(), extra_data);
		return 0;
	} else {
		SPDLOG_ERROR(
			"Expected perf handler {} to have software perf event data",
			swpe_fd);
		errno = EINVAL;
		return -1;
	}
}
int bpftime_shm::add_ringbuf_to_epoll(int ringbuf_fd, int epoll_fd,
				      epoll_data_t extra_data)
{
	if (!is_epoll_fd(epoll_fd)) {
		SPDLOG_ERROR("Fd {} is expected to be an epoll fd", epoll_fd);
		errno = EINVAL;
		return -1;
	}
	auto &epoll_inst =
		std::get<epoll_handler>(manager->get_handler(epoll_fd));

	if (!is_map_fd(ringbuf_fd)) {
		SPDLOG_ERROR("Fd {} is expected to be an map fd", ringbuf_fd);
		errno = EINVAL;
		return -1;
	}
	auto &map_inst =
		std::get<bpf_map_handler>(manager->get_handler(ringbuf_fd));

	auto ringbuf_map_impl = map_inst.try_get_ringbuf_map_impl();
	if (auto val = ringbuf_map_impl.value_or(nullptr)) {
		epoll_inst.files.emplace_back(val->create_impl_weak_ptr(),
					      extra_data);
		SPDLOG_DEBUG("Ringbuf {} added to epoll {}", ringbuf_fd,
			     epoll_fd);
		return 0;
	} else {
		errno = EINVAL;
		SPDLOG_ERROR("Map fd {} is expected to be an ringbuf map",
			     ringbuf_fd);
		return -1;
	}
}
int bpftime_shm::epoll_create()
{
	int fd = open_fake_fd();
	if (fd < 0)
		return fd;
	if (epoll_create_at(fd) < 0) {
		int saved_errno = errno;
		close(fd);
		errno = saved_errno;
		return -1;
	}
	return fd;
}

int bpftime_shm::epoll_create_at(int fd)
{
	if (manager->is_allocated(fd)) {
		SPDLOG_ERROR(
			"Creating epoll instance, but fd {} is already occupied",
			fd);
		errno = EEXIST;
		return -1;
	}
	fd = manager->set_handler(fd, bpftime::epoll_handler(segment), segment);
	SPDLOG_DEBUG("Epoll instance created: fd={}", fd);
	return fd;
}

const handler_variant &bpftime_shm::get_handler(int fd) const
{
	return manager->get_handler(fd);
}
bool bpftime_shm::is_epoll_fd(int fd) const
{
	if (manager == nullptr || fd < 0 ||
	    (std::size_t)fd >= manager->size()) {
		SPDLOG_ERROR("Invalid fd: {}", fd);
		return false;
	}
	const auto &handler = manager->get_handler(fd);
	return std::holds_alternative<bpftime::epoll_handler>(handler);
}

bool bpftime_shm::is_stack_trace_map_fd(int fd) const
{
	if (!is_map_fd(fd))
		return false;
	auto &map_impl = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_impl.type == bpf_map_type::BPF_MAP_TYPE_STACK_TRACE;
}
std::optional<stack_trace_map_impl *>
bpftime_shm::try_get_stack_trace_impl(int fd) const
{
	if (!is_stack_trace_map_fd(fd)) {
		SPDLOG_ERROR("Expected fd {} to be an stack trace map fd", fd);
		return {};
	}
	auto &map_handler = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_handler.try_get_stack_trace_map_impl();
}

bool bpftime_shm::is_map_fd(int fd) const
{
	if (manager == nullptr || fd < 0 ||
	    (std::size_t)fd >= manager->size()) {
		return false;
	}
	const auto &handler = manager->get_handler(fd);
	return std::holds_alternative<bpftime::bpf_map_handler>(handler);
}
bool bpftime_shm::is_ringbuf_map_fd(int fd) const
{
	if (!is_map_fd(fd))
		return false;
	auto &map_impl = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_impl.type == bpf_map_type::BPF_MAP_TYPE_RINGBUF;
}
bool bpftime_shm::is_shared_perf_event_array_map_fd(int fd) const
{
	if (!is_map_fd(fd))
		return false;
	auto &map_impl = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_impl.type ==
	       bpf_map_type::BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY;
}
bool bpftime_shm::is_array_map_fd(int fd) const
{
	if (!is_map_fd(fd))
		return false;
	auto &map_impl = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_impl.type == bpf_map_type::BPF_MAP_TYPE_ARRAY;
}

bool bpftime_shm::is_prog_array_map_fd(int fd) const
{
	if (!is_map_fd(fd))
		return false;
	auto &map_impl = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_impl.type == bpf_map_type::BPF_MAP_TYPE_PROG_ARRAY;
}
std::optional<ringbuf_map_impl *>
bpftime_shm::try_get_ringbuf_map_impl(int fd) const
{
	// Every bpf_ringbuf_reserve, submit and output comes here: one bounds
	// check and one read of the handler. Through is_ringbuf_map_fd it
	// took get_handler three times, each through the init guard of its
	// function-local static (an acquire load, ~20% of a producer's
	// samples; uprobe/output-dims-20261106, finding 13).
	if (manager != nullptr && fd >= 0 && (std::size_t)fd < manager->size()) {
		if (auto *map_handler = std::get_if<bpf_map_handler>(
			    &manager->get_handler_at_valid_fd(fd));
		    map_handler != nullptr) {
			if (auto impl = map_handler->try_get_ringbuf_map_impl())
				return impl; // the type is checked there
		}
	}
	SPDLOG_ERROR("Expected fd {} to be an ringbuf map fd", fd);
	return {};
}

std::optional<array_map_impl *>
bpftime_shm::try_get_array_map_impl(int fd) const
{
	if (!is_array_map_fd(fd)) {
		SPDLOG_ERROR("Expected fd {} to be an array map fd", fd);
		return {};
	}
	auto &map_handler = std::get<bpf_map_handler>(manager->get_handler(fd));
	return map_handler.try_get_array_map_impl();
}
bool bpftime_shm::is_prog_fd(int fd) const
{
	if (manager == nullptr || fd < 0 ||
	    (std::size_t)fd >= manager->size()) {
		return false;
	}
	const auto &handler = manager->get_handler(fd);
	return std::holds_alternative<bpftime::bpf_prog_handler>(handler);
}

// Distinct map fds a program names through LDDW map pseudo instructions.
// Same encoding as the kernel: an LDDW (opcode 0x18) whose src_reg is
// BPF_PSEUDO_MAP_FD (1) or BPF_PSEUDO_MAP_VALUE (2) carries a map fd in imm,
// and an LDDW occupies two instruction slots.
static std::vector<int>
pseudo_map_fds(const struct ebpf_inst *insns, std::size_t insn_cnt)
{
	constexpr uint8_t lddw = 0x18;
	std::vector<int> fds;
	for (std::size_t i = 0; i < insn_cnt; i++) {
		if (insns[i].code != lddw)
			continue;
		if (insns[i].src_reg == 1 || insns[i].src_reg == 2)
			fds.push_back(insns[i].imm);
		i++; // skip the LDDW's second slot
	}
	std::sort(fds.begin(), fds.end());
	fds.erase(std::unique(fds.begin(), fds.end()), fds.end());
	return fds;
}

void bpftime_shm::register_prog_map_refs(const struct ebpf_inst *insns,
					  std::size_t insn_cnt)
{
	if (map_prog_refs == nullptr || map_prog_refs_lock == nullptr ||
	    insns == nullptr)
		return;
	auto fds = pseudo_map_fds(insns, insn_cnt);
	pid_set_scoped_lock lock(map_prog_refs_lock);
	if (!lock.owns_lock())
		return;
	for (int fd : fds)
		++(*map_prog_refs)[fd];
}

void bpftime_shm::unregister_prog_map_refs(const struct ebpf_inst *insns,
					    std::size_t insn_cnt)
{
	if (map_prog_refs == nullptr || map_prog_refs_lock == nullptr ||
	    insns == nullptr)
		return;
	auto fds = pseudo_map_fds(insns, insn_cnt);
	pid_set_scoped_lock lock(map_prog_refs_lock);
	if (!lock.owns_lock())
		return;
	for (int fd : fds) {
		auto it = map_prog_refs->find(fd);
		if (it == map_prog_refs->end() || it->second == 0)
			continue;
		if (--it->second == 0)
			map_prog_refs->erase(it);
	}
}

bool bpftime_shm::is_map_referenced_by_prog(int fd) const
{
	if (map_prog_refs == nullptr || map_prog_refs_lock == nullptr ||
	    !is_map_fd(fd))
		return false;
	pid_set_scoped_lock lock(map_prog_refs_lock);
	if (!lock.owns_lock())
		return false;
	auto it = map_prog_refs->find(fd);
	return it != map_prog_refs->end() && it->second > 0;
}

bool bpftime_shm::is_perf_fd(int fd) const
{
	if (manager == nullptr || fd < 0 ||
	    (std::size_t)fd >= manager->size()) {
		return false;
	}
	const auto &handler = manager->get_handler(fd);
	return std::holds_alternative<bpftime::bpf_perf_event_handler>(handler);
}

int bpftime_shm::open_fake_fd()
{
	int fd = open("/dev/null", O_RDONLY);
	int cnt = 5;
	while (fd <= 2 && fd >= 0 && --cnt > 0) {
		fd = dup(fd);
	}
	if (fd < 0) {
		// open/dup failed; errno is already set by libc.
		return -errno;
	}
	if ((std::size_t)fd >= manager->size()) {
		SPDLOG_ERROR("open_fake_fd: fd {} exceeds handler pool size {}", fd, manager->size());
		close(fd);
		errno = ENOSPC;
		return -ENOSPC;
	}
	return fd;
}

// handle bpf commands to load a bpf program
int bpftime_shm::add_bpf_prog(int fd, const ebpf_inst *insn, size_t insn_cnt,
			      const char *prog_name, int prog_type,
			      const std::vector<uint8_t> &aot_object,
			      const std::vector<uint8_t> &aot_key)
{
	if (fd < 0) {
		// if fd is negative, we need to create a new fd for allocating
		fd = open_fake_fd();
	}
	SPDLOG_DEBUG(
		"Set handler fd {} to bpf_prog_handler, name {}, prog_type {}, insn_cnt {}",
		fd, prog_name, prog_type, insn_cnt);
	int result = manager->set_handler(
		fd,
		bpftime::bpf_prog_handler(segment, insn, insn_cnt, prog_name,
					  prog_type, aot_object, aot_key),
		segment);
	if (result >= 0)
		register_prog_map_refs(insn, insn_cnt);
	return result;
}

// add a bpf link fd
int bpftime_shm::add_bpf_link(int fd, struct bpf_link_create_args *args)
{
	if (!args) {
		errno = EINVAL;
		return -1;
	}
	// Validate before allocating an fd so error paths don't leak the fd that
	// open_fake_fd() would otherwise create.
	if (!is_prog_fd(args->prog_fd)) {
		errno = EBADF;
		return -1;
	}
	// For perf-event links (uprobe/kprobe/tracepoint) the target must be a
	// valid perf-event handler fd, matching the kernel's BPF_LINK_CREATE
	// validation. Without this a stale/non-perf target_fd would be silently
	// accepted.
	if (args->attach_type == BPFTIME_BPF_PERF_EVENT_ATTACH_TYPE &&
	    !is_perf_event_handler_fd(args->target_fd)) {
		// libbpf and cilium/ebpf probe perf-link support with
		// target_fd=-1 and target_fd=0 respectively; both expect
		// EBADF, so those expected probes stay at debug level.
		if (args->target_fd == static_cast<uint32_t>(-1) ||
		    args->target_fd == 0) {
			SPDLOG_DEBUG(
				"add_bpf_link: rejecting expected perf-link probe with target_fd {}",
				static_cast<int>(args->target_fd));
		} else {
			SPDLOG_ERROR(
				"add_bpf_link: target_fd {} is not a perf-event handler for BPF_PERF_EVENT link",
				static_cast<int>(args->target_fd));
		}
		errno = EBADF;
		return -1;
	}
	if (fd < 0) {
		// if fd is negative, we need to create a new fd for allocating
		fd = open_fake_fd();
	}
	return manager->set_handler(fd, bpftime::bpf_link_handler(*args),
				    segment);
}

void bpftime_shm::close_fd(int fd)
{
	if (!manager)
		return;
	if (fd >= 0 && (std::size_t)fd < manager->size() &&
	    manager->is_allocated(fd)) {
		const auto &handler = manager->get_handler(fd);
		if (const auto *prog =
			    std::get_if<bpftime::bpf_prog_handler>(&handler)) {
			unregister_prog_map_refs(prog->insns.data(),
						 prog->insns.size());
		} else if (std::holds_alternative<bpftime::bpf_map_handler>(
				   handler)) {
			// A map slot released directly must not leave a stale
			// reference count behind.
			if (map_prog_refs != nullptr &&
			    map_prog_refs_lock != nullptr) {
				pid_set_scoped_lock lock(map_prog_refs_lock);
				if (lock.owns_lock())
					map_prog_refs->erase(fd);
			}
		}
	}
	manager->clear_id_at(fd, segment);
}

#if BPFTIME_ENABLE_MPK
void bpftime_shm::enable_mpk()
{
	if (manager == nullptr || !is_mpk_init) {
		return;
	}
	if (pkey_set(pkey, PKEY_DISABLE_WRITE) == -1) {
		SPDLOG_ERROR("pkey_set read only failed");
	}
}

void bpftime_shm::disable_mpk()
{
	if (manager == nullptr || !is_mpk_init) {
		return;
	}
	if (pkey_set(pkey, 0) == -1) {
		SPDLOG_ERROR("pkey_set disable failed");
	}
}
#endif

bool bpftime_shm::is_exist_fake_fd(int fd) const
{
	if (manager == nullptr || fd < 0 ||
	    (std::size_t)fd >= manager->size()) {
		return false;
	}
	return manager->is_allocated(fd);
}

bpftime_shm::bpftime_shm(const char *shm_name, shm_open_type type)
	: open_type(type)
{
	// Get the config from env because the shared memory is not initialized
	auto config = construct_runtime_config_from_env();
	size_t memory_size = config.shm_memory_size;
	size_t max_fd_count = config.max_fd_count;
	if (type == shm_open_type::SHM_OPEN_ONLY) {
		SPDLOG_DEBUG("start: bpftime_shm for client setup");
		// open the shm
		segment = boost::interprocess::managed_shared_memory(
			boost::interprocess::open_only, shm_name);
		manager = segment.find<bpftime::handler_manager>(
					 bpftime::DEFAULT_GLOBAL_HANDLER_NAME)
				  .first;
		syscall_installed_pids =
			segment.find<syscall_pid_set>(
				       DEFAULT_SYSCALL_PID_SET_NAME)
				.first;
		runtime_config =
			segment.find<struct runtime_config>(
				       bpftime::DEFAULT_AGENT_CONFIG_NAME)
				.first;

		injected_pids =
			segment.find<alive_agent_pids>(
				       bpftime::DEFAULT_ALIVE_AGENT_PIDS_NAME)
				.first;
		alive_syscall_server_pids =
			segment.find<alive_syscall_server_pid_set>(
				       bpftime::DEFAULT_ALIVE_SYSCALL_SERVER_PIDS_NAME)
				.first;
		pid_set_lock =
			segment.find<boost::interprocess::interprocess_mutex>(
				       bpftime::DEFAULT_PID_SET_LOCK_NAME)
				.first;
		epoch_state = segment.find<bpftime_global_epoch_state>(
					     "bpftime_global_epoch_state")
				      .first;
		map_prog_refs =
			segment.find<map_prog_ref_count_map>(
				bpftime::DEFAULT_MAP_PROG_REFS_NAME)
				.first;
		map_prog_refs_lock =
			segment.find<boost::interprocess::interprocess_mutex>(
				bpftime::DEFAULT_MAP_PROG_REFS_LOCK_NAME)
				.first;
		perf_wakeup_state =
			segment.find<bpftime_perf_wakeup_state>(
				       "bpftime_perf_wakeup_state")
				.first;
		SPDLOG_DEBUG("done: bpftime_shm for client setup");
	} else if (type == shm_open_type::SHM_CREATE_OR_OPEN ||
		   type == shm_open_type::SHM_CREATE_ONLY) {
		SPDLOG_DEBUG(
			"start: bpftime_shm for create or open setup for memory size {}",
			memory_size);
		if (type == shm_open_type::SHM_CREATE_ONLY) {
			segment = boost::interprocess::managed_shared_memory(
				boost::interprocess::create_only, shm_name,
				memory_size << 20);
		} else {
			segment = boost::interprocess::managed_shared_memory(
				boost::interprocess::open_or_create, shm_name,
				memory_size << 20);
		}

		manager = segment.find_or_construct<bpftime::handler_manager>(
			bpftime::DEFAULT_GLOBAL_HANDLER_NAME)(segment,
							      max_fd_count);
		SPDLOG_DEBUG("done: bpftime_shm for server setup: manager");

		syscall_installed_pids =
			segment.find_or_construct<syscall_pid_set>(
				bpftime::DEFAULT_SYSCALL_PID_SET_NAME)(
				std::less<int>(),
				syscall_pid_set_allocator(
					segment.get_segment_manager()));
		SPDLOG_DEBUG(
			"done: bpftime_shm for server setup: syscall_pid_set");

		runtime_config = segment.find_or_construct<struct runtime_config>(
			bpftime::DEFAULT_AGENT_CONFIG_NAME)(config);

		injected_pids = segment.find_or_construct<alive_agent_pids>(
			bpftime::DEFAULT_ALIVE_AGENT_PIDS_NAME)(
			std::less<int>(),
			alive_agent_pid_set_allocator(
				segment.get_segment_manager()));
		alive_syscall_server_pids =
			segment.find_or_construct<alive_syscall_server_pid_set>(
				bpftime::DEFAULT_ALIVE_SYSCALL_SERVER_PIDS_NAME)(
				std::less<int>(),
				alive_syscall_server_pid_set_allocator(
					segment.get_segment_manager()));
		pid_set_lock =
			segment.find_or_construct<
				boost::interprocess::interprocess_mutex>(
				bpftime::DEFAULT_PID_SET_LOCK_NAME)();
		epoch_state =
			segment.find_or_construct<bpftime_global_epoch_state>(
				"bpftime_global_epoch_state")();
		map_prog_refs = segment.find_or_construct<map_prog_ref_count_map>(
			bpftime::DEFAULT_MAP_PROG_REFS_NAME)(
			std::less<int>(),
			map_prog_ref_allocator(segment.get_segment_manager()));
		map_prog_refs_lock =
			segment.find_or_construct<
				boost::interprocess::interprocess_mutex>(
				bpftime::DEFAULT_MAP_PROG_REFS_LOCK_NAME)();
		perf_wakeup_state =
			segment.find_or_construct<bpftime_perf_wakeup_state>(
				"bpftime_perf_wakeup_state")();
		SPDLOG_DEBUG("done: bpftime_shm for open_or_create setup");
	} else if (type == shm_open_type::SHM_REMOVE_AND_CREATE) {
		SPDLOG_DEBUG(
			"start: bpftime_shm for server setup for memory size {}",
			memory_size);
		boost::interprocess::shared_memory_object::remove(shm_name);
		// create the shm
		SPDLOG_DEBUG(
			"done: bpftime_shm for server setup: remove installed segment");
		segment = boost::interprocess::managed_shared_memory(
			boost::interprocess::create_only,
			// Allocate 20M bytes of memory by default
			shm_name, memory_size << 20);
		SPDLOG_DEBUG("done: bpftime_shm for server setup: segment");

		manager = segment.construct<bpftime::handler_manager>(
			bpftime::DEFAULT_GLOBAL_HANDLER_NAME)(segment,
							      max_fd_count);
		SPDLOG_DEBUG("done: bpftime_shm for server setup: manager");

		syscall_installed_pids = segment.construct<syscall_pid_set>(
			bpftime::DEFAULT_SYSCALL_PID_SET_NAME)(
			std::less<int>(),
			syscall_pid_set_allocator(
				segment.get_segment_manager()));
		SPDLOG_DEBUG(
			"done: bpftime_shm for server setup: syscall_pid_set");

		runtime_config = segment.construct<struct runtime_config>(
			bpftime::DEFAULT_AGENT_CONFIG_NAME)(config);
		SPDLOG_DEBUG(
			"done: bpftime_shm for server setup: runtime_config");

		injected_pids = segment.construct<alive_agent_pids>(
			bpftime::DEFAULT_ALIVE_AGENT_PIDS_NAME)(
			std::less<int>(),
			alive_agent_pid_set_allocator(
				segment.get_segment_manager()));
		alive_syscall_server_pids =
			segment.construct<alive_syscall_server_pid_set>(
				bpftime::DEFAULT_ALIVE_SYSCALL_SERVER_PIDS_NAME)(
				std::less<int>(),
				alive_syscall_server_pid_set_allocator(
					segment.get_segment_manager()));
		pid_set_lock =
			segment.construct<
				boost::interprocess::interprocess_mutex>(
				bpftime::DEFAULT_PID_SET_LOCK_NAME)();
		epoch_state = segment.construct<bpftime_global_epoch_state>(
			"bpftime_global_epoch_state")();
		map_prog_refs = segment.construct<map_prog_ref_count_map>(
			bpftime::DEFAULT_MAP_PROG_REFS_NAME)(
			std::less<int>(),
			map_prog_ref_allocator(segment.get_segment_manager()));
		map_prog_refs_lock =
			segment.construct<
				boost::interprocess::interprocess_mutex>(
				bpftime::DEFAULT_MAP_PROG_REFS_LOCK_NAME)();
		perf_wakeup_state = segment.construct<bpftime_perf_wakeup_state>(
			"bpftime_perf_wakeup_state")();
		SPDLOG_DEBUG("done: bpftime_shm for server setup.");
	} else if (type == shm_open_type::SHM_NO_CREATE) {
		// not create any shm
		SPDLOG_WARN(
			"NOT creating global shm. This is only for testing purpose.");
		return;
	}
	if (type != shm_open_type::SHM_OPEN_ONLY)
		(void)map_binding_mutex(segment); // Advertise the binding protocol.
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
	// Move CommSharedMem from the agent’s local memory to shared memory to
	// improve performance.
	if (open_type == shm_open_type::SHM_OPEN_ONLY) {
		auto pair = segment.find<cuda::CommSharedMem>(
			"cuda_comm_shared_mem");
		for (int i = 0; pair.first == nullptr && i < 100; i++) {
			usleep(10000);
			pair = segment.find<cuda::CommSharedMem>(
				"cuda_comm_shared_mem");
		}
		if (pair.first == nullptr) {
			SPDLOG_ERROR(
				"CommSharedMem not found in shared memory; did syscall-server initialize CUDA support?");
			cuda_comm_shared_mem = nullptr;
		} else {
			cuda_comm_shared_mem = pair.first;
		}
		// Register the shared communication memory for CUDA device
		// mapping. This must happen after we have located the
		// CommSharedMem in the shared segment.
		if (cuda_comm_shared_mem != nullptr)
			register_cuda_host_memory();
	} else {
		auto pair = segment.find<cuda::CommSharedMem>(
			"cuda_comm_shared_mem");
		if (pair.first != nullptr) {
			cuda_comm_shared_mem = pair.first;
		} else {
			cuda_comm_shared_mem =
				segment.construct<cuda::CommSharedMem>(
					"cuda_comm_shared_mem")();
			memset(cuda_comm_shared_mem, 0,
			       sizeof(cuda::CommSharedMem));
			SPDLOG_DEBUG(
				"Constructed CommSharedMem in shared memory at {:p}",
				(void *)cuda_comm_shared_mem);
		}
	}
#endif
	// local_runtime_config.emplace(segment);

#if BPFTIME_ENABLE_MPK
	// init mpk key
	pkey = pkey_alloc(0, PKEY_DISABLE_WRITE);
	if (pkey == -1) {
		SPDLOG_ERROR("pkey_alloc failed");
		return;
	}

	// protect shm segment
	if (pkey_mprotect(segment.get_address(), segment.get_size(),
			  PROT_READ | PROT_WRITE, pkey) == -1) {
		SPDLOG_ERROR("pkey_mprotect failed");
		return;
	}
	is_mpk_init = true;
#endif
}

std::uint64_t bpftime_shm::read_stable_epoch_seq(int max_tries) const
{
	if (!epoch_state)
		return BPFTIME_EPOCH_SEQ_MISSING;
	for (int i = 0; i < max_tries; i++) {
		std::uint64_t a = __atomic_load_n(&epoch_state->epoch_seq,
						  __ATOMIC_ACQUIRE);
		if (a & 1U) {
			// Writer in progress.
			usleep(1000);
			continue;
		}
		std::uint64_t b = __atomic_load_n(&epoch_state->epoch_seq,
						  __ATOMIC_ACQUIRE);
		if (a == b)
			return a;
	}
	return BPFTIME_EPOCH_SEQ_UNSTABLE;
}

void bpftime_shm::notify_perf_event_consumers(bool urgent) const
{
#if __linux__
	if (!perf_wakeup_state)
		return;
	// Pairs with the fence in bpftime_epoll_wait: either the consumer's
	// re-check after registering sees the record just published, or this
	// load sees the registration.
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (__atomic_load_n(&perf_wakeup_state->waiters, __ATOMIC_RELAXED) == 0 &&
	    !(urgent &&
	      __atomic_load_n(&perf_wakeup_state->nappers, __ATOMIC_RELAXED) != 0))
		return;
	wake_consumers();
#endif
}

void bpftime_shm::notify_ringbuf_consumers(const ringbuf_map_impl &ringbuf,
					   const void *sample, bool force) const
{
#if __linux__
	if (!perf_wakeup_state)
		return;
	// The same pairing. The consumer position is read only with a
	// consumer waiting: a running consumer writes it for every record,
	// and loading it on every submit made single-thread output about 10%
	// slower. Acquire: every change of `waiters` is a read-modify-write, so
	// seeing a registration shows the position stored before it.
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	const uint32_t waiters =
		__atomic_load_n(&perf_wakeup_state->waiters, __ATOMIC_ACQUIRE);
	const uint32_t nappers =
		__atomic_load_n(&perf_wakeup_state->nappers, __ATOMIC_ACQUIRE);
	if (waiters == 0 && nappers == 0)
		return;
	// Napping consumers by bpf's rule too: woken only at half a ring, a
	// ring shared by every producer lost records in bursts (8,240-byte
	// records, 4 threads: 89%; uprobe/improve-20261106, item 3).
	if (force || ringbuf.consumer_at(sample))
		wake_consumers();
#endif
}

void bpftime_shm::wake_consumers() const
{
#if __linux__
	__atomic_add_fetch(&perf_wakeup_state->sequence, 1, __ATOMIC_RELEASE);
	// Shared (non-private) futex: consumers are other processes.
	syscall(SYS_futex, &perf_wakeup_state->sequence, FUTEX_WAKE, INT_MAX,
		nullptr, nullptr, 0);
#endif
}

std::uint64_t bpftime_shm::begin_new_session()
{
	map_binding_guard binding_guard(map_binding_mutex(segment));
	if (!epoch_state) {
		SPDLOG_WARN("begin_new_session: epoch_state missing");
		reset_server_state();
		return 0;
	}
	// Mark updating (odd).
	__atomic_add_fetch(&epoch_state->epoch_seq, 1, __ATOMIC_ACQ_REL);
	reset_server_state();
	// Mark stable (even).
	std::uint64_t seq = __atomic_add_fetch(&epoch_state->epoch_seq, 1,
					       __ATOMIC_ACQ_REL);
	return seq;
}

bpftime_shm::bpftime_shm(bpftime::shm_open_type type)
	: bpftime_shm(bpftime::get_global_shm_name(), type)
{
	SPDLOG_INFO("Global shm constructed. shm_open_type {} for {}",
		    (int)type, bpftime::get_global_shm_name());
}
int bpftime_shm::translate_shared_map_type_to_kernel_map_type(int type)
{
	if (type ==
	    (int)bpf_map_type::BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP) {
		return (int)bpf_map_type::BPF_MAP_TYPE_ARRAY;
	} else {
		return type;
	}
}
int bpftime_shm::add_bpf_map(int fd, const char *name,
			     bpftime::bpf_map_attr attr)
{
	const bool own_fd = fd < 0;
	if (own_fd) {
		// if fd is negative, we need to create a new fd for allocating
		fd = open_fake_fd();
		if (fd < 0) {
			// open_fake_fd returns -errno; creation returns -1 with
			// errno, as map_init and set_handler do.
			errno = -fd;
			return -1;
		}
	}
	// A rejected map must not keep the descriptor opened for it (libbpf
	// retries a failed creation once: two leaked per map).
	const auto fail = [&](int ret) {
		if (own_fd && fd >= 0) {
			const int err = errno;
			close(fd);
			errno = err;
		}
		return ret;
	};
	if (!manager) {
		return fail(-1);
	}
#ifdef ENABLE_BPFTIME_VERIFIER
	auto helpers = verifier::get_map_descriptors();
	helpers[fd] = verifier::BpftimeMapDescriptor{
		.original_fd = fd,
		.type = static_cast<uint32_t>(attr.type),
		.key_size = attr.key_size,
		.value_size = attr.value_size,
		.max_entries = attr.max_ents,
		.inner_map_fd = static_cast<unsigned int>(-1)
	};
	verifier::set_map_descriptors(helpers);
#endif
	if (!std::holds_alternative<unused_handler>(manager->get_handler(fd))) {
		SPDLOG_DEBUG(
			"Creating map handler at {}, which must destroy the existing handler");
		manager->clear_id_at(fd, segment);
	}
	const int ret = manager->set_handler(
		fd, bpftime::bpf_map_handler(fd, name, segment, attr), segment);
	return ret < 0 ? fail(ret) : ret;
}

int bpftime_shm::dup_bpf_map(int oldfd, int newfd)
{
	map_binding_guard binding_guard(map_binding_mutex(segment));
	if (!is_map_fd(oldfd)) {
		SPDLOG_ERROR("Expected {} to be a map fd", oldfd);
		errno = EBADF;
		return -1;
	}
	if (oldfd == newfd)
		return oldfd;
	if (newfd < 0) {
		// if fd is negative, we need to create a new fd for allocating
		newfd = open_fake_fd();
	}
	if (!manager) {
		return -1;
	}

	// Get the original map handler
	auto &handler =
		std::get<bpftime::bpf_map_handler>(manager->get_handler(oldfd));
	// A dup(2)'d fd should reference the same underlying map. Keep the same
	// map name when possible so we can share the same container in shm.
	std::string shared_name = handler.name.c_str();
	std::string fallback_name = std::string("dup_") + handler.name.c_str();
	// Destroy old handler
	auto &old_handler = manager->get_handler(newfd);
	if (!std::holds_alternative<unused_handler>(old_handler)) {
		SPDLOG_DEBUG("Dup to fd {}, destroying old handler", newfd);

		manager->clear_id_at(newfd, segment);
	}

	if (handler.can_share_map_impl()) {
		bpftime::bpf_map_handler dup_handler(newfd, shared_name.c_str(),
						     segment, handler.attr);
		dup_handler.share_map_impl_from(handler);
		handler.inc_map_refcount();
		return manager->set_handler(newfd, std::move(dup_handler),
					    segment);
	}

	// Fallback: create an independent map if the source map doesn't support
	// sharing (e.g. legacy shm objects).
	return manager->set_handler(
		newfd,
		bpftime::bpf_map_handler(newfd, fallback_name.c_str(), segment,
					 handler.attr),
		segment);
}

const handler_manager *bpftime_shm::get_manager() const
{
	return manager;
}

bool bpftime_shm::is_perf_event_handler_fd(int fd) const
{
	if (manager == nullptr || fd < 0 ||
	    (std::size_t)fd >= manager->size()) {
		return false;
	}
	auto &handler = get_handler(fd);
	return std::holds_alternative<bpf_perf_event_handler>(handler);
}

bool bpftime_shm::is_software_perf_event_handler_fd(int fd) const
{
	if (!is_perf_event_handler_fd(fd))
		return false;
	const auto &hd = std::get<bpf_perf_event_handler>(get_handler(fd));
	return hd.type == (int)bpf_event_type::PERF_TYPE_SOFTWARE;
}

// local agent config can be used for test or local process

void bpftime_shm::set_runtime_config(struct runtime_config &&config)
{
	if (runtime_config == nullptr) {
		SPDLOG_INFO(
			"global runtime_config is nullptr, set current process config");
		local_runtime_config.emplace(std::move(config));
		return;
	}

	runtime_config->~runtime_config();
	std::construct_at(runtime_config, std::move(config));
}

const struct runtime_config &bpftime_shm::get_runtime_config()
{
	if (runtime_config == nullptr) {
		SPDLOG_DEBUG("use current process config");
		return *local_runtime_config;
	}
	return *runtime_config;
}

const bpftime::runtime_config &bpftime_get_runtime_config()
{
	return shm_holder.global_shared_memory.get_runtime_config();
}

void bpftime_set_runtime_config(bpftime::runtime_config &&cfg)
{
	shm_holder.global_shared_memory.set_runtime_config(std::move(cfg));
}

std::optional<void *>
bpftime_shm::get_software_perf_event_raw_buffer(int fd, size_t buffer_sz) const
{
	if (!is_software_perf_event_handler_fd(fd)) {
		SPDLOG_ERROR("Expected {} to be an perf event fd", fd);
		errno = EINVAL;
		return nullptr;
	}
	const auto &handler = std::get<bpf_perf_event_handler>(get_handler(fd));
	return handler.try_get_software_perf_data_raw_buffer(buffer_sz);
}
int bpftime_shm::add_custom_perf_event(int type, const char *attach_argument)
{
	int fd = open_fake_fd();
	if (fd < 0) {
		SPDLOG_ERROR("Unable to allocate id for custom perf event: {}",
			     errno);
		return fd;
	}
	manager->set_handler(
		fd, bpf_perf_event_handler(type, attach_argument, segment),
		segment);
	return fd;
}
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
std::atomic<int> cuda_driver_initialized_before_agent{ -1 };

int cuda_device_ordinal() noexcept
{
	int ordinal = 0;
	if (const char *p = getenv("BPFTIME_CUDA_DEVICE"); p && p[0] != '\0') {
		char *end = nullptr;
		long v = strtol(p, &end, 10);
		if (end != p && v >= 0 && v <= INT_MAX)
			ordinal = (int)v;
	}
	return ordinal;
}

// Driver API only: a runtime API call here would initialize the
// application's shared cudart (the agent links libcudart.so too), and cudart
// loads every fatbin the application registered (cuLibraryLoadData) before
// the agent knows its probes, so they could not be patched at load time.
bool bpftime_shm::register_cuda_host_memory()
{
	if (open_type != shm_open_type::SHM_OPEN_ONLY) {
		SPDLOG_WARN("Only agent side can register cuda host memory");
		return false;
	}

	const auto prefault_range = [](void *addr, std::size_t size) {
		constexpr std::size_t kPageSize = 4096;
		volatile unsigned char sink = 0;
		auto *p = static_cast<volatile unsigned char *>(addr);
		for (std::size_t i = 0; i < size; i += kPageSize) {
			sink ^= p[i];
		}
	};

	// Before our cuInit: cuDeviceGetCount fails with
	// CUDA_ERROR_NOT_INITIALIZED until somebody (cudart) called cuInit.
	{
		int count = 0;
		CUresult probe = cuDeviceGetCount(&count);
		int expected = -1;
		cuda_driver_initialized_before_agent.compare_exchange_strong(
			expected, probe == CUDA_ERROR_NOT_INITIALIZED ? 0 : 1);
	}
	CUresult err = cuInit(0);
	if (err != CUDA_SUCCESS) {
		SPDLOG_ERROR("cuInit() failed: {}", (int)err);
		return false;
	}
	CUdevice device = 0;
	if (err = cuDeviceGet(&device, cuda_device_ordinal());
	    err != CUDA_SUCCESS) {
		SPDLOG_ERROR("cuDeviceGet({}) failed: {}", cuda_device_ordinal(),
			     (int)err);
		return false;
	}
	// No cudaSetDeviceFlags(cudaDeviceMapHost) equivalent: since CUDA 11
	// every context maps pinned memory (CU_CTX_MAP_HOST has no effect, and
	// cuDevicePrimaryCtxSetFlags rejects it).
	// The primary context, current on this thread, as cudart's implicit
	// initialization left it. The reference is kept for the process.
	CUcontext primary = nullptr;
	if (err = cuDevicePrimaryCtxRetain(&primary, device);
	    err != CUDA_SUCCESS) {
		SPDLOG_ERROR("cuDevicePrimaryCtxRetain() failed: {}", (int)err);
		return false;
	}
	cuCtxSetCurrent(primary);

	// 1. Get the base address and size of the Boost.Interprocess segment
	void *base_addr = segment.get_address(); // Starting address
	std::size_t seg_size = segment.get_size(); // Total bytes in segment
	prefault_range(base_addr, seg_size);

	// 2. Register with CUDA (portable: valid in every context)
	err = cuMemHostRegister(base_addr, seg_size,
				CU_MEMHOSTREGISTER_DEVICEMAP |
					CU_MEMHOSTREGISTER_PORTABLE);
	if (err != CUDA_SUCCESS) {
		SPDLOG_ERROR("cuMemHostRegister() failed: {}", (int)err);
		return false;
	}

	SPDLOG_INFO("Registered shared memory with CUDA: addr={} size={}",
		    base_addr, seg_size);
	cuda_host_memory_registered = true;
	return true;
}
#endif
bpftime::bpftime_shm::~bpftime_shm()
{
	if (open_type == shm_open_type::SHM_NO_CREATE) {
		return; // Nothing to do
	}

	void *base_addr = segment.get_address();
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
	if (!cuda_host_memory_registered) {
		return;
	}
	CUresult err = cuMemHostUnregister(base_addr);
	// Use fprintf here to avoid spdlog de-initialized issues
	if (err != CUDA_SUCCESS) {
		// Suppress noisy teardown errors which are benign during
		// shutdown
		if (err == CUDA_ERROR_DEINITIALIZED ||
		    err == CUDA_ERROR_INVALID_VALUE ||
		    err == CUDA_ERROR_HOST_MEMORY_NOT_REGISTERED ||
		    err == CUDA_ERROR_INVALID_CONTEXT) {
			return;
		}
		fprintf(stderr, "cuMemHostUnregister() failed: %d\n",
			(int)err);
		return;
	}
#endif
}

bool bpftime_shm::add_pid_into_alive_agent_set(int pid)
{
	if (injected_pids == nullptr) {
		return true;
	}
	auto update = [&]() { injected_pids->insert(pid); };
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	update();
	return true;
}
bool bpftime_shm::remove_pid_from_alive_agent_set(int pid)
{
	if (injected_pids == nullptr) {
		return true;
	}
	auto update = [&]() { injected_pids->erase(pid); };
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	update();
	return true;
}
bool bpftime_shm::iterate_all_pids_in_alive_agent_set(
	std::function<void(int)> &&cb)
{
	std::vector<int> pids;
	auto snapshot = [&]() {
		if (injected_pids != nullptr) {
			pids.assign(injected_pids->begin(), injected_pids->end());
		}
	};
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	snapshot();
	for (auto x : pids) {
		cb(x);
	}
	return true;
}

bool bpftime_shm::add_pid_into_alive_syscall_server_set(int pid)
{
	if (alive_syscall_server_pids == nullptr) {
		return true;
	}
	auto update = [&]() { alive_syscall_server_pids->insert(pid); };
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	update();
	return true;
}

bool bpftime_shm::remove_pid_from_alive_syscall_server_set(int pid)
{
	if (alive_syscall_server_pids == nullptr) {
		return true;
	}
	auto update = [&]() { alive_syscall_server_pids->erase(pid); };
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	update();
	return true;
}

bool bpftime_shm::iterate_all_pids_in_alive_syscall_server_set(
	std::function<void(int)> &&cb)
{
	std::vector<int> pids;
	auto snapshot = [&]() {
		if (alive_syscall_server_pids != nullptr) {
			pids.assign(alive_syscall_server_pids->begin(),
				    alive_syscall_server_pids->end());
		}
	};
	pid_set_scoped_lock lock(pid_set_lock);
	if (!lock.owns_lock()) {
		return false;
	}
	snapshot();
	for (auto x : pids) {
		cb(x);
	}
	return true;
}

void bpftime_shm::reset_server_state()
{
	if (manager == nullptr) {
		return;
	}
	map_binding_guard binding_guard(map_binding_mutex(segment));
	manager->clear_all(segment);
	if (syscall_installed_pids != nullptr) {
		auto clear_syscall_pids = [&]() {
			syscall_installed_pids->clear();
		};
		pid_set_scoped_lock lock(pid_set_lock);
		if (!lock.owns_lock()) {
			return;
		}
		clear_syscall_pids();
	}
	if (map_prog_refs != nullptr && map_prog_refs_lock != nullptr) {
		pid_set_scoped_lock lock(map_prog_refs_lock);
		if (lock.owns_lock())
			map_prog_refs->clear();
	}
}
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
int bpftime_shm::poll_gpu_ringbuf_map(
	int mapfd, const std::function<void(const void *, uint64_t)> &fn)
{
	if (!is_map_fd(mapfd)) {
		SPDLOG_ERROR("Expected {} to be a mapfd", mapfd);
		return -1;
	}
	auto &map_handler =
		std::get<bpf_map_handler>(manager->get_handler(mapfd));
	// a record stream: its per-record shim (STAGE1 section 8)
	if (auto rs = map_handler.try_get_record_stream_map_impl(); rs) {
		struct call {
			const std::function<void(const void *, uint64_t)> *fn;
		} c{ &fn };
		const int64_t n = (*rs)->poll_records(
			(uint64_t)getpid(),
			[](const void *rec, uint64_t bytes, void *p) {
				(*((call *)p)->fn)(rec, bytes);
			},
			&c);
		return n < 0 ? -1 : (int)n;
	}

	auto impl_opt = map_handler.try_get_nv_gpu_ringbuf_map_impl();
	if (!impl_opt) {
		SPDLOG_ERROR(
			"Failed to get nv_gpu_ringbuf_map_impl for mapfd {}",
			mapfd);
		return -1;
	}
	auto &impl = *impl_opt;
	return impl->drain_data(fn);
}

int bpftime_shm::poll_gpu_stream(
	int mapfd, void *ctx,
	int (*fn)(void *, const struct bpftime_gpu_stream_batch *),
	uint64_t max_records, int timeout_ms)
{
	if (!is_map_fd(mapfd)) {
		errno = EINVAL;
		return -1;
	}
	auto &h = std::get<bpf_map_handler>(manager->get_handler(mapfd));
	auto rs = h.try_get_record_stream_map_impl();
	if (!rs || fn == nullptr) {
		errno = EINVAL;
		return -1;
	}
	auto *impl = *rs;
	const uint64_t pid = (uint64_t)getpid();
	const auto deadline = std::chrono::steady_clock::now() +
			      std::chrono::milliseconds(timeout_ms);
	for (;;) {
		const int64_t n =
			impl->poll_batches(pid, fn, ctx, max_records);
		if (n != 0 || timeout_ms <= 0)
			return n < 0 ? -1 : (int)std::min<int64_t>(n, INT_MAX);
		const auto left =
			std::chrono::duration_cast<std::chrono::nanoseconds>(
				deadline - std::chrono::steady_clock::now())
				.count();
		if (left <= 0)
			return 0;
		const timespec ts{ (time_t)(left / 1000000000),
				   (long)(left % 1000000000) };
#if __linux__
		if (perf_wakeup_state != nullptr) {
			// registered as bpftime_epoll_wait's waiters: register,
			// fence, re-check, sleep; a producer publishes, fences
			// and loads `waiters` (notify_perf_event_consumers)
			auto *w = perf_wakeup_state;
			const uint32_t seq =
				__atomic_load_n(&w->sequence, __ATOMIC_ACQUIRE);
			__atomic_add_fetch(&w->waiters, 1, __ATOMIC_SEQ_CST);
			__atomic_thread_fence(__ATOMIC_SEQ_CST);
			long ret = 0;
			if (!impl->has_entries())
				ret = syscall(SYS_futex, &w->sequence,
					      FUTEX_WAIT, seq, &ts, nullptr, 0);
			const int saved = errno;
			__atomic_sub_fetch(&w->waiters, 1, __ATOMIC_RELEASE);
			if (ret == -1 && saved == EINTR) {
				errno = EINTR;
				return -1;
			}
			continue;
		}
#endif
		// no wake-up object (an older segment): poll every ms
		const timespec ms{ 0, std::min<long>(left, 1000000) };
		nanosleep(&ms, nullptr);
	}
}

int bpftime_shm::close_gpu_stream(int mapfd)
{
	if (!is_map_fd(mapfd)) {
		errno = EINVAL;
		return -1;
	}
	auto &h = std::get<bpf_map_handler>(manager->get_handler(mapfd));
	auto rs = h.try_get_record_stream_map_impl();
	if (!rs) {
		errno = EINVAL;
		return -1;
	}
	(*rs)->release_consumer((uint64_t)getpid());
	return 0;
}
#endif
int bpftime_shm::add_memfd_handler(const char *name, int flags)
{
	int fd = open_fake_fd();
	fd = manager->set_handler(fd, memfd_handler(name, flags, segment),
				  segment);
	SPDLOG_DEBUG("Created memfd handler at {}, name {}, flags {}", fd, name,
		     flags);
	return fd;
}
} // namespace bpftime
