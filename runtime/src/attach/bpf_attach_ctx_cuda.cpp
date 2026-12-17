#include "bpftime_shm_internal.hpp"
#include "cuda_runtime_api.h"
#include "driver_types.h"
#include "nv_attach_impl.hpp"
#include "nv_attach_utils.hpp"
#include "probed_launch_activity.hpp"
#include "cuda_watcher_policy.hpp"
#include <sys/auxv.h>
#include <sys/prctl.h>
#include <time.h>
#include "bpf_map/array_map_binding.hpp"
#include "bpf_map/gpu/nv_gpu_model_maps.hpp"
#include "bpf_map/gpu/nv_gpu_device_hash_map.hpp"
#include "bpf_map/gpu/nv_gpu_record_stream_agent.hpp"
#include "handler/handler_manager.hpp"
#include <set>
#include <string_view>
#include <bpf_attach_ctx.hpp>
#include "bpftime_ratelimited_log.hpp"
#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>
#include <spdlog/spdlog.h>
#include "cuda.h"

extern "C" {
extern uint64_t bpftime_trace_printk(uint64_t fmt, uint64_t fmt_size, ...);
}

#define CUDART_SAFE_CALL(x, error)                                             \
	do {                                                                   \
		if (auto result = x; result != cudaSuccess) {                  \
			SPDLOG_ERROR("error: {} failed with error code {}",    \
				     #x, (int)result);                         \
			throw std::runtime_error(error);                       \
		}                                                              \
	} while (0)
#define NV_SAFE_CALL(x, error_message)                                         \
	do {                                                                   \
		CUresult result = x;                                           \
		if (result != CUDA_SUCCESS) {                                  \
			SPDLOG_ERROR("error: {} failed with error code {}",    \
				     #x, (int)result);                         \
			throw std::runtime_error(error_message);               \
		}                                                              \
	} while (0)

#define NV_SAFE_CALL_NO_THROW(x, error_message)                                \
	do {                                                                   \
		CUresult result = x;                                           \
		if (result != CUDA_SUCCESS) {                                  \
			SPDLOG_ERROR("error: {} failed with error code {}",    \
				     #x, (int)result);                         \
		}                                                              \
	} while (0)

#define NV_SAFE_CALL_2(x, error_message)                                       \
	do {                                                                   \
		CUresult result = x;                                           \
		if (result != CUDA_SUCCESS) {                                  \
			SPDLOG_ERROR(                                          \
				"error: {} failed with error code {}: {}", #x, \
				(int)result, error_message);                   \
			return -1;                                             \
		}                                                              \
	} while (0)

#define NV_SAFE_CALL_3(x, error_message)                                       \
	do {                                                                   \
		CUresult result = x;                                           \
		if (result != CUDA_SUCCESS) {                                  \
			SPDLOG_ERROR(                                          \
				"error: {} failed with error code {}: {}", #x, \
				(int)result, error_message);                   \
			return {};                                             \
		}                                                              \
	} while (0)

namespace bpftime
{
namespace
{
std::once_flag g_cuda_watcher_atexit_once;
std::mutex g_cuda_watcher_mutex;
std::thread *g_cuda_watcher_thread = nullptr;
std::shared_ptr<std::atomic<bool>> g_cuda_watcher_stop_flag;

void stop_cuda_watcher_thread_at_exit()
{
	std::thread *thread_to_join = nullptr;
	std::shared_ptr<std::atomic<bool>> flag_to_set;
	{
		std::lock_guard<std::mutex> guard(g_cuda_watcher_mutex);
		thread_to_join = g_cuda_watcher_thread;
		flag_to_set = g_cuda_watcher_stop_flag;
		g_cuda_watcher_thread = nullptr;
		g_cuda_watcher_stop_flag.reset();
	}
	if (flag_to_set)
		flag_to_set->store(true, std::memory_order_release);
	if (thread_to_join != nullptr && thread_to_join->joinable())
		thread_to_join->join();
}
} // namespace

void stop_cuda_watcher_before_shm_unmap()
{
	stop_cuda_watcher_thread_at_exit();
}

std::optional<attach::nv_attach_impl *>
bpf_attach_ctx::find_nv_attach_impl() const
{
	for (const auto &entry : this->attach_impl_holders) {
		if (auto p =
			    dynamic_cast<attach::nv_attach_impl *>(entry.get());
		    p)
			return p;
	}
	return {};
}
namespace
{
// Serves the request the GPU posted in ctx's CommSharedMem: reads the
// request, writes the response. The caller signals completion.
void serve_cuda_request(cuda::CUDAContext *ctx)
{
	auto *comm = ctx->cuda_shared_mem;
	const auto req_id = comm->request_id;
	const auto map_fd = comm->map_id;
	SPDLOG_DEBUG("CUDA Received call request id {}, map_fd = {}", req_id,
		     map_fd);
	if (req_id == (int)cuda::HelperOperation::MAP_LOOKUP) {
		const auto &req = comm->req.map_lookup;
		auto &resp = comm->resp.map_lookup;
		// A GPU program's helper request: not subject to the
		// BPF_F_RDONLY/BPF_F_WRONLY fd-mode checks (#776).
		auto ptr = bpftime_map_lookup_elem_with_origin(map_fd, req.key,
							       false);
		resp.value = nullptr;
		if (ptr) {
			resp.value = cuda::gpu_address_of_map_value(ptr);
			if (resp.value == nullptr)
				BPFTIME_LOG_WARN_RATELIMITED(
					"CUDA: map {} lookup found a value at {:p}, which the GPU cannot reach; the GPU thread gets NULL",
					map_fd, ptr);
		}
		SPDLOG_DEBUG(
			"CUDA: Executing map lookup for {}, key= {:x} result = {:x}",
			map_fd, *(uintptr_t *)(uintptr_t)&req.key,
			(uintptr_t)resp.value);
	} else if (req_id == (int)cuda::HelperOperation::MAP_UPDATE) {
		const auto &req = comm->req.map_update;
		auto &resp = comm->resp.map_update;
		resp.result = bpftime_map_update_elem_with_origin(
			map_fd, req.key, req.value, req.flags, false);
		SPDLOG_DEBUG("CUDA: Executing map update for {}, result = {}",
			     map_fd, resp.result);
	} else if (req_id == (int)cuda::HelperOperation::MAP_DELETE) {
		const auto &req = comm->req.map_delete;
		auto &resp = comm->resp.map_delete;
		resp.result =
			bpftime_map_delete_elem_with_origin(map_fd, req.key, false);
		SPDLOG_DEBUG("CUDA: Executing map delete for {}, result = {}",
			     map_fd, resp.result);
	} else if (req_id == (int)cuda::HelperOperation::TRACE_PRINTK) {
		const auto &req = comm->req.trace_printk;
		auto &resp = comm->resp.trace_printk;
		resp.result = bpftime_trace_printk((uintptr_t)req.fmt,
						   req.fmt_size, req.arg1,
						   req.arg2, req.arg3);
		SPDLOG_DEBUG(
			"CUDA: Executing bpf_printk: {}, arg1={}, arg2={}, arg3={}",
			req.fmt, req.arg1, req.arg2, req.arg3);
	} else if (req_id ==
		   (int)cuda::HelperOperation::GET_CURRENT_PID_TGID) {
		// The value modules get written (attach::trampoline_pid_tgid):
		// the tgid in both halves. The low half used to be this watcher
		// thread's tid, nothing the calling GPU thread has to do with.
		auto &resp = comm->resp.get_tid_pgid;
		resp.result = attach::trampoline_pid_tgid();
		SPDLOG_DEBUG("Called get_current_pid_tgid: {:x}", resp.result);
	} else if (req_id == (int)cuda::HelperOperation::PUTS) {
		const auto &req = comm->req.puts;
		auto &resp = comm->resp.puts;
		SPDLOG_INFO("eBPF: {}", req.data);
		resp.result = 0;
	} else {
		SPDLOG_WARN("Unknown request id {}", req_id);
	}
}

inline void cpu_relax()
{
#if defined(__aarch64__)
	asm volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#endif
}

// With BPFTIME_CUDA_WATCHER_WFE=1 the watcher waits for a request with WFE
// while a probed kernel may run: an exclusive load marks flag1's line, and the
// GPU's write to it ends the wait (results gpu/wfe-20261111: about 2 us at any
// gap; a host call 14-16 us, gpu/hostwake-fix-20261111). The architected
// timer's event stream ends every wait within about 100 us too, so the
// watcher still sees its stop flag and, querying the events every 100 us, a
// kernel's end; without it, or off aarch64, the setting does nothing. Only for
// noted launches: requests from unnoted ones (the latch) take the sleeps. Not
// the default: a watcher in WFE counts as running for the scheduler and holds
// its core while any noted probed kernel runs, with host calls or not; under
// full CPU load the load lost 13% of its throughput and 11% of host calls took
// over 1 ms (46f5a7cb's build, set W of gpu/watcher-policy-20261112).
bool cuda_watcher_can_wait_on_flag()
{
#if defined(__aarch64__)
	const char *v = getenv("BPFTIME_CUDA_WATCHER_WFE");
	if (v == nullptr || strcmp(v, "1") != 0)
		return false;
	return (getauxval(AT_HWCAP) & HWCAP_EVTSTRM) != 0;
#else
	return false;
#endif
}

// Linux arm64's __cmpwait: returns after an event once *p may differ from old.
inline void wait_while_equal(volatile int *p, int old)
{
#if defined(__aarch64__)
	uint32_t tmp;
	asm volatile("sevl\n"
		     "wfe\n"
		     "ldxr %w[tmp], %[v]\n"
		     "eor %w[tmp], %w[tmp], %w[old]\n"
		     "cbnz %w[tmp], 1f\n"
		     "wfe\n"
		     "1:"
		     : [tmp] "=&r"(tmp), [v] "+Q"(*(volatile uint32_t *)p)
		     : [old] "r"((uint32_t)old)
		     : "memory");
#else
	(void)p;
	(void)old;
	cpu_relax();
#endif
}

// How often a watcher in WFE checks whether the noted kernels have ended.
constexpr uint64_t wfe_event_query_every_us = 100;

inline uint64_t watcher_now_us()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000;
}
} // namespace

void bpf_attach_ctx::start_cuda_watcher_thread()
{
	if (!cuda_ctx)
		return;
	if (cuda_watcher_thread.joinable())
		return;
	auto flag = cuda_ctx->cuda_watcher_should_stop;
	cuda_watcher_thread = std::thread([flag, this]() {
		auto *ctx = cuda_ctx.get();
		// The device's primary context (the agent retained it, cudart
		// uses it): map lookups ask the driver for their values' device
		// addresses, which needs a current context.
		CUdevice device = 0;
		CUcontext primary = nullptr;
		if (cuDeviceGet(&device, cuda_device_ordinal()) ==
			    CUDA_SUCCESS &&
		    cuDevicePrimaryCtxRetain(&primary, device) == CUDA_SUCCESS)
			cuCtxSetCurrent(primary);
		else
			SPDLOG_WARN(
				"CUDA watcher: no context for device {}; GPU map lookups through host calls return NULL",
				cuda_device_ordinal());
		namespace w = cuda_watcher;
		auto &activity = attach::launch_activity();
		const bool wfe = cuda_watcher_can_wait_on_flag();
		// The watcher queries events (activity.any_running()) while
		// the application may be capturing a graph in another thread:
		// in the default (global) mode that makes such calls of other
		// threads invalidate the capture. Relaxed for this thread only.
		CUstreamCaptureMode capture_mode = CU_STREAM_CAPTURE_MODE_RELAXED;
		cuThreadExchangeStreamCaptureMode(&capture_mode);
		// The deferral sleeps are 20 us: with the default 50 us timer
		// slack they would end up to 50 us late. This thread only.
		prctl(PR_SET_TIMERSLACK, 1000UL, 0, 0, 0);
		auto *state = ctx->cuda_watcher.get();
		auto *comm = ctx->cuda_shared_mem;

		w::poll_window window;
		w::deferral deferral;
		w::unseen_launch_latch latch;
		uint64_t last_request = 0; // end of the last service, 0: none
		// launches of probed code seen so far; inflight: a noted launch
		// may still run (rechecked every event_query_every_us)
		uint64_t seen_launches = activity.generation();
		bool inflight = false;
		uint64_t last_event_query = 0;
		bool was_latched = false;

		auto try_serve = [&]() -> bool {
			int posted = 1;
			// flag1 1 -> 0 takes the request; acquire: the GPU
			// wrote it before flag1 (membar.sys)
			if (__atomic_load_n(&comm->flag1, __ATOMIC_RELAXED) !=
				    1 ||
			    !__atomic_compare_exchange_n(&comm->flag1, &posted,
							 0, false,
							 __ATOMIC_ACQUIRE,
							 __ATOMIC_RELAXED))
				return false;
			const uint64_t t = watcher_now_us();
			serve_cuda_request(ctx);
			// release: the response before flag2
			__atomic_store_n(&comm->flag2, 1, __ATOMIC_RELEASE);
			latch.on_request(t, !inflight &&
						    activity.generation() ==
							    seen_launches);
			const uint64_t gap =
				last_request ? t - last_request : UINT64_MAX;
			if (gap <= window.window_us())
				state->window_catches.fetch_add(
					1, std::memory_order_relaxed);
			window.on_request(gap);
			deferral.on_request();
			last_request = watcher_now_us();
			return true;
		};
		// Whether a probed kernel may run: a launch noted since the
		// last look, a noted launch not finished at the last event
		// query (made every query_every_us), or the unseen-launch latch.
		auto kernels_may_run = [&](uint64_t t,
					   uint64_t query_every_us) -> bool {
			const uint64_t g = activity.generation();
			if (g != seen_launches) {
				seen_launches = g;
				inflight = true;
				last_event_query = t;
			} else if (inflight &&
				   t - last_event_query >= query_every_us) {
				inflight = activity.any_running();
				last_event_query = t;
			}
			const bool latched = latch.latched(t);
			if (latched != was_latched) {
				was_latched = latched;
				state->unseen_latched.store(
					latched, std::memory_order_release);
				SPDLOG_DEBUG(
					"CUDA watcher: {}",
					latched ?
						"requests come from launches no hook noted; not parking" :
						"no unnoted requests for 1 s; parking again");
			}
			return inflight || latched;
		};
		auto sleep_us = [&](uint64_t us) {
			const uint64_t t0 = watcher_now_us();
			timespec ts{ 0, (long)(us * 1000) };
			clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, nullptr);
			deferral.on_sleep(us, watcher_now_us() - t0);
		};

		while (!flag->load(std::memory_order_acquire)) {
			if (try_serve())
				continue;
			const uint64_t t = watcher_now_us();
			if (wfe) {
				// WFE for noted launches only, whose ends are
				// queried every 100 us as before; requests from
				// unnoted launches (latched) take the sleeps
				// below: WFE there held a core while idle.
				kernels_may_run(t, wfe_event_query_every_us);
				const bool on_flag = inflight;
				if (on_flag != state->waiting_on_flag.load(
						       std::memory_order_relaxed))
					state->waiting_on_flag.store(
						on_flag,
						std::memory_order_release);
				if (on_flag) {
					wait_while_equal(&comm->flag1, 0);
					continue;
				}
			}
			// polls for the window after the last request
			if (last_request != 0 &&
			    t - last_request < window.window_us()) {
				cpu_relax();
				continue;
			}
			if (deferral.take()) {
				sleep_us(w::deferral_sleep_us);
				continue;
			}
			if (kernels_may_run(t, w::event_query_every_us)) {
				state->sleeps.fetch_add(1,
							std::memory_order_relaxed);
				sleep_us(w::slow_sleep_us);
				continue;
			}
			// No probed kernel runs: park until a launch is noted
			// (a request that came meanwhile first). A request found
			// waiting when the park ends at its backstop came from a
			// launch no hook noted: a hit for the latch.
			if (try_serve())
				continue;
			const uint64_t g0 = seen_launches;
			state->parks.fetch_add(1, std::memory_order_relaxed);
			activity.wait_for_note(
				g0, std::chrono::microseconds(
					    w::park_backstop_us));
			const uint64_t now = watcher_now_us();
			if (activity.generation() == g0 &&
			    now - t >= w::park_backstop_us &&
			    __atomic_load_n(&comm->flag1, __ATOMIC_ACQUIRE) ==
				    1)
				latch.on_hit(now);
		}
		if (primary != nullptr) {
			cuCtxSetCurrent(nullptr);
			cuDevicePrimaryCtxRelease(device);
		}
		SPDLOG_INFO("Exiting CUDA watcher thread");
	});

	std::call_once(g_cuda_watcher_atexit_once, []() {
		std::atexit(stop_cuda_watcher_thread_at_exit);
	});
	{
		std::lock_guard<std::mutex> guard(g_cuda_watcher_mutex);
		g_cuda_watcher_thread = &cuda_watcher_thread;
		g_cuda_watcher_stop_flag = flag;
	}
}

void bpf_attach_ctx::stop_cuda_watcher_thread()
{
	if (!cuda_ctx)
		return;
	auto flag = cuda_ctx->cuda_watcher_should_stop;
	if (flag)
		flag->store(true, std::memory_order_release);
	{
		std::lock_guard<std::mutex> guard(g_cuda_watcher_mutex);
		if (g_cuda_watcher_thread == &cuda_watcher_thread) {
			g_cuda_watcher_thread = nullptr;
			g_cuda_watcher_stop_flag.reset();
		}
	}
	if (cuda_watcher_thread.joinable()) {
		try {
			cuda_watcher_thread.join();
		} catch (const std::system_error &ex) {
			SPDLOG_WARN("Failed to join CUDA watcher thread: {}",
				    ex.what());
			try {
				if (cuda_watcher_thread.joinable())
					cuda_watcher_thread.detach();
			} catch (const std::system_error &detach_ex) {
				SPDLOG_WARN(
					"Failed to detach CUDA watcher thread after join failure: {}",
					detach_ex.what());
			}
		}
	}
}
// An ordinary array map's values lie in the segment, which this process
// registered with CUDA: their device address lets the trampoline use them
// without host calls. The map is pinned (an array_map_binding, as the CPU
// JIT's inlined lookups pin theirs) for as long as this context lives:
// patched modules keep the address after the loader closes the map or a new
// session starts (they cannot be unloaded, and a loader that exits without
// a detach leaves their probes running), and without the pin the GPU would
// write into storage the segment had given to something else. NULL when the
// map cannot be pinned or the GPU cannot reach it: host calls, as before.
// Counting builds keep the host calls, so every operation is counted (the
// CPU JIT's array inlining is off there too).
void *bpf_attach_ctx::gpu_address_of_array_values(int fd)
{
#if BPFTIME_ENABLE_MAP_USAGE_STATS
	(void)fd;
	return nullptr;
#else
	auto memory = shm_holder.global_shared_memory.retain_mapping();
	const auto *manager = shm_holder.global_shared_memory.get_manager();
	if (!memory || !manager ||
	    !memory->find<boost::interprocess::interprocess_recursive_mutex>(
			    "bpftime_map_binding_mutex_v1")
		     .first)
		return nullptr; // a segment without the binding protocol
	auto binding = array_map_binding::acquire(memory, manager, fd, false);
	if (!binding)
		return nullptr;
	void *device = cuda::gpu_address_of_map_value(binding->raw_data());
	if (device == nullptr)
		return nullptr;
	// one pin per array storage, however many links ask
	gpu_array_bindings.emplace(binding->raw_data(), std::move(binding));
	return device;
#endif
}

namespace
{
// 1533 maps and companions this process pinned: one reference each per
// process, never returned (the owner delivers into them until it exits),
// as 1531's device copies
std::mutex devhash_pins_mutex;
std::vector<const void *> devhash_pinned;
std::vector<std::shared_ptr<array_map_binding>> devhash_companions;
std::set<const void *> devhash_companion_logged;

// Whether a link of the manager runs a CUDA program (cuda__*).
bool has_cuda_link(const handler_manager *manager)
{
	for (size_t i = 0; i < manager->size(); i++) {
		if (!manager->is_allocated((int)i))
			continue;
		const auto &h = manager->get_handler((int)i);
		if (!std::holds_alternative<bpf_link_handler>(h))
			continue;
		const int p = std::get<bpf_link_handler>(h).prog_id;
		if (p < 0 || (size_t)p >= manager->size() ||
		    !manager->is_allocated(p))
			continue;
		const auto &ph = manager->get_handler(p);
		if (std::holds_alternative<bpf_prog_handler>(ph) &&
		    std::string_view(std::get<bpf_prog_handler>(ph).name.c_str())
			    .starts_with("cuda__"))
			return true;
	}
	return false;
}

const bpf_map_handler *map_at(const handler_manager *manager, int64_t i)
{
	if (i < 0 || (size_t)i >= manager->size() ||
	    !manager->is_allocated((int)i))
		return nullptr;
	const auto &h = manager->get_handler((int)i);
	return std::holds_alternative<bpf_map_handler>(h) ?
		       &std::get<bpf_map_handler>(h) :
		       nullptr;
}

// D12: an ARRAY, key 4, value 8, at least 16 entries, named the hash's
// name cut to 12 bytes and "_st"
std::string companion_name(const bpf_map_handler &hash)
{
	return std::string(std::string_view(hash.name.c_str()).substr(0, 12)) +
	       "_st";
}
bool named(const bpf_map_handler &m, const std::string &name)
{
	return std::string_view(m.name.c_str()) == name;
}
bool companion_shape(const bpf_map_handler &m)
{
	return m.type == bpf_map_type::BPF_MAP_TYPE_ARRAY &&
	       m.get_key_size() == 4 && m.get_value_size() == 8 &&
	       m.get_max_entries() >= bpftime::DEVHASH_STATUS_WORDS;
}

// The companion of the 1533 map at index i (D12), pinned: its index and
// value words; index -1 with unbind set when a stored binding's slot no
// longer holds it. Nothing is stored here: only the process whose copy is
// made records the binding (another agent leaves the link alone). Under
// the binding guard.
struct companion_choice {
	int64_t index = -1;
	uint64_t *words = nullptr;
	bool unbind = false;
};
companion_choice choose_companion(
	const std::shared_ptr<boost::interprocess::managed_shared_memory> &memory,
	const handler_manager *manager, int i, const bpf_map_handler &hash,
	nv_gpu_device_hash_map_impl *impl)
{
	const std::string name = companion_name(hash);
	companion_choice out;
	auto log_once = [&](const std::string &why) {
		if (devhash_companion_logged.insert(impl).second)
			SPDLOG_WARN(
				"GPU device hash map {} (fd {}): no companion status array {} ({})",
				hash.name.c_str(), i, name, why);
	};
	int64_t index = impl->get_companion();
	if (index >= 0) {
		// a binding stored by an earlier owner: its slot may have been
		// closed and reused since
		const auto *m = map_at(manager, index);
		if (m == nullptr || !named(*m, name) || !companion_shape(*m)) {
			log_once("the stored slot " + std::to_string(index) +
				 " no longer holds it");
			out.unbind = true;
			return out;
		}
	} else {
		int arrays = 0, hashes = 0;
		for (size_t j = 0; j < manager->size(); j++) {
			const auto *m = map_at(manager, (int64_t)j);
			if (m == nullptr)
				continue;
			if (m->type == bpf_map_type::BPF_MAP_TYPE_ARRAY &&
			    named(*m, name)) {
				arrays++;
				index = (int64_t)j;
			}
			if (m->type ==
				    bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP &&
			    companion_name(*m) == name)
				hashes++;
		}
		if (arrays == 0)
			return out; // none declared: nothing to say
		if (arrays != 1 || hashes != 1) {
			log_once(std::to_string(arrays) + " arrays and " +
				 std::to_string(hashes) +
				 " device hash maps share the name");
			return out;
		}
		if (!companion_shape(*map_at(manager, index))) {
			log_once("not an array of at least 16 8-byte values");
			return out;
		}
	}
	auto binding = array_map_binding::acquire(memory, manager, (int)index,
						  false);
	if (!binding) {
		log_once("cannot pin it");
		return out;
	}
	void *words = binding->raw_data();
	bool kept = false;
	for (auto &b : devhash_companions)
		if (b->raw_data() == words)
			kept = true;
	if (!kept)
		devhash_companions.push_back(std::move(binding));
	out.index = index;
	out.words = (uint64_t *)words;
	return out;
}
} // namespace

void bpf_attach_ctx::prepare_device_hash_copies(const handler_manager *manager)
{
	if (!cuda_ctx || direct_run || manager == nullptr ||
	    manager != shm_holder.global_shared_memory.get_manager())
		return;
	// this agent handles CUDA attaches (the direct run registers them too)
	if (attach_impls.count(attach::ATTACH_CUDA_PROBE) == 0 &&
	    attach_impls.count(attach::ATTACH_CUDA_RETPROBE) == 0)
		return;
	auto memory = shm_holder.global_shared_memory.retain_mapping();
	if (!memory)
		return;
	struct pending {
		nv_gpu_device_hash_map_impl *impl;
		companion_choice comp;
	};
	std::vector<pending> todo;
	try {
		// quick, and nothing here waits
		map_binding_guard guard(map_binding_mutex(*memory));
		// an agent with no CUDA link never claims or seals a map
		if (!has_cuda_link(manager))
			return;
		std::lock_guard<std::mutex> pins(devhash_pins_mutex);
		for (size_t i = 0; i < manager->size(); i++) {
			const auto *m = map_at(manager, (int64_t)i);
			if (m == nullptr ||
			    m->type !=
				    bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP)
				continue;
			auto impl = m->try_get_device_hash_map_impl();
			if (!impl || *impl == nullptr ||
			    gpu_model::find_device_hash_copy(*impl, nullptr) != 0)
				continue;
			if (std::find(devhash_pinned.begin(), devhash_pinned.end(),
				      *impl) == devhash_pinned.end()) {
				m->inc_map_refcount();
				devhash_pinned.push_back(*impl);
			}
			todo.push_back({ *impl, choose_companion(memory, manager,
								 (int)i, *m,
								 *impl) });
		}
	} catch (const std::exception &e) {
		SPDLOG_ERROR("GPU device hash maps: no device copies ({})",
			     e.what());
		return;
	}
	if (todo.empty())
		return;
	// the device's primary context (retained by the agent for the
	// process), as the watcher takes it
	CUcontext current = nullptr;
	CUdevice device = 0;
	CUcontext primary = nullptr;
	if (cuCtxGetCurrent(&current) != CUDA_SUCCESS || current == nullptr) {
		if (cuDeviceGet(&device, cuda_device_ordinal()) != CUDA_SUCCESS ||
		    cuDevicePrimaryCtxRetain(&primary, device) != CUDA_SUCCESS) {
			SPDLOG_ERROR(
				"GPU device hash maps: no context for device {}; no device copies",
				cuda_device_ordinal());
			return;
		}
		cuCtxSetCurrent(primary);
	}
	for (auto &t : todo) {
		try {
			if (gpu_model::make_device_hash_copy(t.impl,
							     t.comp.words) == 0)
				continue;
			// the owner records the binding (D12)
			if (t.comp.index >= 0)
				t.impl->set_companion(t.comp.index);
			else if (t.comp.unbind)
				t.impl->set_companion(-1);
		} catch (const std::exception &e) {
			SPDLOG_ERROR("GPU device hash map: no device copy ({})",
				     e.what());
		}
	}
	if (primary != nullptr) {
		cuCtxSetCurrent(nullptr);
		cuDevicePrimaryCtxRelease(device);
	}
}

void bpf_attach_ctx::prepare_record_streams(const handler_manager *manager)
{
	if (!cuda_ctx || direct_run || manager == nullptr ||
	    manager != shm_holder.global_shared_memory.get_manager())
		return;
	if (attach_impls.count(attach::ATTACH_CUDA_PROBE) == 0 &&
	    attach_impls.count(attach::ATTACH_CUDA_RETPROBE) == 0)
		return;
	auto memory = shm_holder.global_shared_memory.retain_mapping();
	if (!memory)
		return;
	std::vector<nv_gpu_record_stream_map_impl *> todo;
	try {
		map_binding_guard guard(map_binding_mutex(*memory));
		if (!has_cuda_link(manager))
			return;
		std::lock_guard<std::mutex> pins(devhash_pins_mutex);
		for (size_t i = 0; i < manager->size(); i++) {
			const auto *m = map_at(manager, (int64_t)i);
			if (m == nullptr ||
			    m->type != bpf_map_type::
					       BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP)
				continue;
			auto impl = m->try_get_record_stream_map_impl();
			if (!impl || *impl == nullptr)
				continue;
			// one reference per process, never returned (its block
			// and delivery use the object until the exit)
			if (std::find(devhash_pinned.begin(), devhash_pinned.end(),
				      *impl) == devhash_pinned.end()) {
				m->inc_map_refcount();
				devhash_pinned.push_back(*impl);
			}
			todo.push_back(*impl);
		}
	} catch (const std::exception &e) {
		SPDLOG_ERROR("GPU record streams: no blocks ({})", e.what());
		return;
	}
	if (todo.empty())
		return;
	CUcontext current = nullptr;
	CUdevice device = 0;
	CUcontext primary = nullptr;
	if (cuCtxGetCurrent(&current) != CUDA_SUCCESS || current == nullptr) {
		if (cuDeviceGet(&device, cuda_device_ordinal()) != CUDA_SUCCESS ||
		    cuDevicePrimaryCtxRetain(&primary, device) != CUDA_SUCCESS) {
			SPDLOG_ERROR(
				"GPU record streams: no context for device {}; no blocks",
				cuda_device_ordinal());
			return;
		}
		cuCtxSetCurrent(primary);
	}
	for (auto *impl : todo)
		recstream_agent::make_block(impl);
	if (primary != nullptr) {
		cuCtxSetCurrent(nullptr);
		cuDevicePrimaryCtxRelease(device);
	}
}

uint64_t bpf_attach_ctx::devhash_live_header(int fd, uint64_t base,
					     uint32_t key) const
{
	// as create_map_basic_info reads the table (no lock); 1533 maps with a
	// copy are pinned by this process (prepare_device_hash_copies)
	const auto *manager = shm_holder.global_shared_memory.get_manager();
	if (manager == nullptr || fd < 0 || (size_t)fd >= manager->size())
		return 0;
	const auto &handler = manager->get_handler(fd);
	if (!std::holds_alternative<bpf_map_handler>(handler))
		return 0;
	const auto &map = std::get<bpf_map_handler>(handler);
	if (map.type != bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP)
		return 0;
	auto impl = map.try_get_device_hash_map_impl();
	if (!impl || *impl == nullptr || base == 0 ||
	    gpu_model::find_device_hash_copy(*impl, nullptr) !=
		    (CUdeviceptr)base)
		return 0;
	return (*impl)->mirror_live_header(key);
}

uint64_t bpf_attach_ctx::rec_wait_ctl(int fd) const
{
	// as create_map_basic_info reads the table (no lock); 1534 maps with a
	// block are pinned by this process (prepare_record_stream_blocks)
	const auto *manager = shm_holder.global_shared_memory.get_manager();
	if (manager == nullptr || fd < 0 || (size_t)fd >= manager->size())
		return 0;
	const auto &handler = manager->get_handler(fd);
	if (!std::holds_alternative<bpf_map_handler>(handler))
		return 0;
	const auto &map = std::get<bpf_map_handler>(handler);
	if (map.type != bpf_map_type::BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP)
		return 0;
	auto impl = map.try_get_record_stream_map_impl();
	if (!impl || *impl == nullptr)
		return 0;
	return (uint64_t)recstream_agent::find_wait_ctl(*impl);
}

std::vector<attach::MapBasicInfo>
bpf_attach_ctx::create_map_basic_info(int filled_size)
{
	std::vector<attach::MapBasicInfo> local_basic_info(filled_size);
	for (auto &entry : local_basic_info) {
		entry.enabled = false;
		entry.key_size = 0;
		entry.value_size = 0;
		entry.max_entries = 0;
		entry.map_type = 0;
		entry.extra_buffer = nullptr;
		entry.max_thread_count = 0;
	}
	uint64_t thread_local_bytes = 0;
	const auto &handler_manager =
		*shm_holder.global_shared_memory.get_manager();
	for (size_t i = 0; i < handler_manager.size(); i++) {
		const auto &current_handler = handler_manager.get_handler(i);
		if (std::holds_alternative<bpf_map_handler>(current_handler)) {
			auto &local = local_basic_info[i];
			const auto &map =
				std::get<bpf_map_handler>(current_handler);
			auto gpu_buffer = map.get_gpu_map_extra_buffer();
			if (map.type == bpf_map_type::BPF_MAP_TYPE_ARRAY)
				gpu_buffer = gpu_address_of_array_values((int)i);
			SPDLOG_INFO(
				"Copying map fd {} to device, key size={}, value size={}, max ent={}, map_type = {}, gpu_buffer = {:x}",
				i, map.get_key_size(), map.get_value_size(),
				map.get_max_entries(), (int)map.type,
				(uintptr_t)gpu_buffer);

			if (i >= local_basic_info.size()) {
				SPDLOG_ERROR(
					"Too large map fd: {}, max to be {}", i,
					local_basic_info.size());
				return {};
			}

			local.enabled = true;
			local.key_size = map.get_key_size();
			local.value_size = map.get_value_size();
			local.max_entries = map.get_max_entries();
			local.map_type = (int)map.type;
			local.extra_buffer = gpu_buffer;
			local.max_thread_count =
				map.get_gpu_map_max_thread_count();
			if (map.type == bpf_map_type::
					    BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP) {
				// its place in every probed kernel's
				// thread-local area (the routing reads it
				// back): 8-byte aligned, in fd order
				local.extra_buffer =
					(void *)(uintptr_t)thread_local_bytes;
				thread_local_bytes +=
					((uint64_t)map.get_value_size() *
						 map.get_max_entries() +
					 7) &
					~7ull;
			}
		}
	}
	if (thread_local_bytes > 0)
		SPDLOG_INFO(
			"GPU thread-local maps need {} bytes of local memory per thread",
			thread_local_bytes);

	return local_basic_info;
}

namespace cuda
{

void *gpu_address_of_map_value(const void *value)
{
	CUmemorytype type = CU_MEMORYTYPE_HOST;
	if (cuPointerGetAttribute(&type, CU_POINTER_ATTRIBUTE_MEMORY_TYPE,
				  (CUdeviceptr)value) == CUDA_SUCCESS &&
	    (type == CU_MEMORYTYPE_DEVICE || type == CU_MEMORYTYPE_UNIFIED))
		return const_cast<void *>(value);
	// Host memory: its address in a registered range's device mapping.
	// The offset from CommSharedMem used here before gave an illegal
	// address for anything outside the registered segment.
	CUdeviceptr device = 0;
	if (cuMemHostGetDevicePointer(&device, const_cast<void *>(value), 0) ==
	    CUDA_SUCCESS)
		return reinterpret_cast<void *>(device);
	return nullptr;
}

void cuda_context_destroyer(CUcontext ptr)
{
	NV_SAFE_CALL(cuCtxDestroy(ptr), "destroy cuda context");
}
void cuda_module_destroyer(CUmodule ptr)
{
	NV_SAFE_CALL(cuModuleUnload(ptr), "Unload CUDA module");
}

std::optional<std::unique_ptr<cuda::CUDAContext>> create_cuda_context()
{
	SPDLOG_INFO("Initializing CUDA shared memory");
	auto *cuda_shared_mem =
		shm_holder.global_shared_memory.get_cuda_comm_shared_mem();
	if (!cuda_shared_mem) {
		SPDLOG_ERROR(
			"CUDA shared communication memory not initialized in shared segment");
		return std::nullopt;
	}
	// The GPU reaches CommSharedMem through the segment's registration
	// (register_cuda_host_memory, in agents). Without a device address (no
	// usable GPU: cuInit failed; a process that did not register the
	// segment) this process has no CUDA attach, and only that: the attach
	// context must still come up for the other probes. It used to throw
	// here, out of bpf_attach_ctx's constructor, and the agent disabled
	// itself (CPU probes included). Driver API: a runtime call would
	// initialize the application's shared cudart before the probes are
	// known (see register_cuda_host_memory).
	CUdeviceptr device_addr = 0;
	if (auto err = cuMemHostGetDevicePointer(
		    &device_addr, (void *)cuda_shared_mem, 0);
	    err != CUDA_SUCCESS) {
		SPDLOG_WARN(
			"CommSharedMem has no device address (cuMemHostGetDevicePointer: {})",
			(int)err);
		return std::nullopt;
	}
	// Only now: the request slot is shared with the processes that can
	// use it.
	memset(cuda_shared_mem, 0, sizeof(*cuda_shared_mem));

	auto cuda_ctx = std::make_optional(std::make_unique<cuda::CUDAContext>(
		cuda_shared_mem, static_cast<uintptr_t>(device_addr)));

	SPDLOG_INFO("CUDA context created");
	return cuda_ctx;
}
CUDAContext::~CUDAContext()
{
	SPDLOG_INFO("Destructing CUDAContext");
}
CUDAContext::CUDAContext(cuda::CommSharedMem *mem, uintptr_t device_pointer)
	: cuda_shared_mem(mem), cuda_shared_mem_device_pointer(device_pointer)

{
	set_cuda_shared_mem_device_pointer(cuda_shared_mem_device_pointer);
	SPDLOG_INFO("CommSharedMem host {:p} mapped to device {:p}",
		    (void *)cuda_shared_mem,
		    reinterpret_cast<void *>(cuda_shared_mem_device_pointer));
}

} // namespace cuda
} // namespace bpftime
