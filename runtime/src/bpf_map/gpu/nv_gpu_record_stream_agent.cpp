// bpftime as the host of the layer's record stream delivery
// (nv_gpu_record_stream_agent.hpp; plan gpu/extract-plan-20261214, X2).
#include "nv_gpu_record_stream_agent.hpp"
#include "bpftime_shm_internal.hpp"
#include "gpu_maps_host.h"
#include "probed_launch_activity.hpp"
#include "spdlog/spdlog.h"
#include <cstdlib>
#include <mutex>

namespace bpftime::recstream_agent
{
namespace
{
void host_log(void *, int level, const char *file, int line, const char *text)
{
	const spdlog::level::level_enum lv =
		level >= GPU_MAPS_LOG_ERROR ? spdlog::level::err :
		level >= GPU_MAPS_LOG_WARN  ? spdlog::level::warn :
					      spdlog::level::info;
	spdlog::default_logger_raw()->log(spdlog::source_loc{ file, line, "" },
					  lv, "{}", text);
}

void host_wake_consumers(void *)
{
	shm_holder.global_shared_memory.notify_perf_event_consumers();
}

int host_own_launch(void *, void *f, unsigned gx, unsigned gy, unsigned gz,
		    unsigned bx, unsigned by, unsigned bz, unsigned shared,
		    void *stream, void **params, void **extra)
{
	return (int)attach::probed_launch_activity::agent_launch(
		(CUfunction)f, gx, gy, gz, bx, by, bz, shared, (CUstream)stream,
		params, extra);
}

void host_own_sync_begin(void *)
{
	attach::probed_launch_activity::agent_sync_depth()++;
}

void host_own_sync_end(void *)
{
	attach::probed_launch_activity::agent_sync_depth()--;
}

uint64_t host_app_sync_count(void *)
{
	return attach::launch_activity().app_sync_count();
}

void host_set_app_sync_listener(void *, void (*fn)())
{
	attach::launch_activity().set_record_sync_listener(fn);
}

void host_at_exit(void *, void (*fn)())
{
	atexit(fn);
}

uint64_t host_launches_since_last_sync(void *)
{
	return attach::launch_activity().notes_since_last_sync();
}

} // namespace

void install_host()
{
	static std::once_flag once;
	std::call_once(once, [] {
		gpu_maps_host h{};
		h.log = host_log;
		h.wake_consumers = host_wake_consumers;
		h.own_launch = host_own_launch;
		h.own_sync_begin = host_own_sync_begin;
		h.own_sync_end = host_own_sync_end;
		h.app_sync_count = host_app_sync_count;
		h.set_app_sync_listener = host_set_app_sync_listener;
		h.at_exit = host_at_exit;
		h.launches_since_last_sync = host_launches_since_last_sync;
		gpu_maps_set_host(&h);
	});
}

CUdeviceptr find_block(nv_gpu_record_stream_map_impl *map, uint64_t *packed)
{
	return bpftime_gpu_maps::recstream::find_block(
		map->view().area_words(), map->generation(), packed);
}

CUdeviceptr find_wait_ctl(nv_gpu_record_stream_map_impl *map)
{
	return bpftime_gpu_maps::recstream::find_wait_ctl(
		map->view().area_words(), map->generation());
}

CUdeviceptr make_block(nv_gpu_record_stream_map_impl *map)
{
	install_host();
	return bpftime_gpu_maps::recstream::make_block(map->view());
}
} // namespace bpftime::recstream_agent
