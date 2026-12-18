// gm_host.hpp: gpu-maps' host interface on NVBit, shared by the ported tools.
// Include once per tool, after nvbit.h. The tool calls:
//   gmh::install()                       before opening any map (nvbit_tool_init)
//   gmh::own_enter() / gmh::own_leave()  around its own CUDA work, if any
//   gmh::on_cuda_event(...)              first thing in nvbit_at_cuda_event; true:
//                                        the layer's own call, return at once
//   gmh::note_launch()                   for every instrumented launch
//   gmh::finish()                        at context end (the layer's exit delivery)
#pragma once
#include <atomic>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>

#include "gpu_maps_host.h"
#include "gpu_maps_c.h"

namespace gmh
{
inline FILE *log_f = nullptr;
inline std::atomic<uint64_t> app_syncs{0}, launches_after_sync{0};
inline std::atomic<void (*)(void)> sync_listener{nullptr};
inline std::recursive_mutex exit_mu; // the layer calls at_exit inside an open
inline void (*exit_fn)(void) = nullptr;
inline bool exit_done = false;

// The layer's own CUDA calls run as an NVBit tool thread: no callback.
inline thread_local int own_depth = 0;
inline uint64_t my_tid() { return std::hash<std::thread::id>{}(std::this_thread::get_id()); }
inline void own_enter() { if (own_depth++ == 0) nvbit_set_tool_thread(my_tid()); }
inline void own_leave() { if (--own_depth == 0) nvbit_unset_tool_thread(my_tid()); }

inline void h_log(void *, int level, const char *file, int line, const char *text)
{
	if (!log_f)
		return;
	fprintf(log_f, "[gpu_maps %d] %s:%d %s\n", level, file, line, text);
	fflush(log_f);
}
inline int h_own_launch(void *, void *f, unsigned gx, unsigned gy, unsigned gz, unsigned bx,
			unsigned by, unsigned bz, unsigned shared, void *s, void **params,
			void **extra)
{
	own_enter();
	CUresult r = cuLaunchKernel((CUfunction)f, gx, gy, gz, bx, by, bz, shared, (CUstream)s,
				    params, extra);
	own_leave();
	return (int)r;
}
inline void h_own_sync_begin(void *) { own_enter(); }
inline void h_own_sync_end(void *) { own_leave(); }
inline uint64_t h_app_sync_count(void *) { return app_syncs.load(); }
inline void h_set_listener(void *, void (*fn)(void)) { sync_listener.store(fn); }
inline void h_at_exit(void *, void (*fn)(void))
{
	std::lock_guard<std::recursive_mutex> g(exit_mu);
	exit_fn = fn;
}
inline uint64_t h_launches_since(void *) { return launches_after_sync.load(); }

inline gpu_maps_host host_if = {
	nullptr,	  h_log,	  nullptr,   h_own_launch,     h_own_sync_begin, h_own_sync_end,
	h_app_sync_count, h_set_listener, h_at_exit, h_launches_since,
};

inline void install(FILE *log = nullptr)
{
	log_f = log;
	gpu_maps_c_set_host(&host_if);
}

inline bool is_sync(nvbit_api_cuda_t cbid)
{
	return cbid == API_CUDA_cuCtxSynchronize || cbid == API_CUDA_cuCtxSynchronize_v2 ||
	       cbid == API_CUDA_cuStreamSynchronize || cbid == API_CUDA_cuStreamSynchronize_ptsz ||
	       cbid == API_CUDA_cuEventSynchronize;
}

// Pre-waits (gpu/pw-20261218): before an application call that holds every
// other thread's launch until it returns, wait first with one that does not
// (gpu-maps decides; nothing before a record stream exists). The wait runs as
// the tool's own call (no callback, not counted as an application sync).
inline void prewait(nvbit_api_cuda_t cbid, void *params)
{
	switch (cbid) {
	case API_CUDA_cuMemcpy: case API_CUDA_cuMemcpyDtoH_v2: case API_CUDA_cuMemcpyHtoD_v2:
	case API_CUDA_cuMemcpy2D_v2: case API_CUDA_cuMemcpy2DUnaligned_v2: case API_CUDA_cuMemcpy3D_v2:
		own_enter(); gpu_maps_c_prewait_stream((void *)CU_STREAM_LEGACY); own_leave(); break;
	case API_CUDA_cuMemcpy_ptds: case API_CUDA_cuMemcpyDtoH_v2_ptds: case API_CUDA_cuMemcpyHtoD_v2_ptds:
	case API_CUDA_cuMemcpy2D_v2_ptds: case API_CUDA_cuMemcpy2DUnaligned_v2_ptds: case API_CUDA_cuMemcpy3D_v2_ptds:
		own_enter(); gpu_maps_c_prewait_stream((void *)CU_STREAM_PER_THREAD); own_leave(); break;
	case API_CUDA_cuMemcpyDtoHAsync_v2: case API_CUDA_cuMemcpyDtoHAsync_v2_ptsz: {
		auto *p = (cuMemcpyDtoHAsync_v2_params *)params;
		if (p) { own_enter(); gpu_maps_c_prewait_async_copy(p->dstHost, (void *)p->hStream); own_leave(); }
		break;
	}
	case API_CUDA_cuMemcpyAsync: case API_CUDA_cuMemcpyAsync_ptsz: {
		auto *p = (cuMemcpyAsync_params *)params;
		if (p) { own_enter(); gpu_maps_c_prewait_async_copy((const void *)p->dst, (void *)p->hStream); own_leave(); }
		break;
	}
	case API_CUDA_cuMemFree_v2: {
		auto *p = (cuMemFree_v2_params *)params;
		if (p && p->dptr) { own_enter(); gpu_maps_c_prewait_context(); own_leave(); }
		break;
	}
	case API_CUDA_cuMemFreeHost:
		own_enter(); gpu_maps_c_prewait_context(); own_leave(); break;
	default: break;
	}
}

// The application's synchronizations (counted after a successful return, as
// bpftime counts them), for the layer's delivery; before that, the pre-waits.
inline bool on_cuda_event(int is_exit, nvbit_api_cuda_t cbid, CUresult *status, void *params = nullptr)
{
	if (own_depth)
		return true;
	if (!is_exit)
		prewait(cbid, params);
	if (is_exit && is_sync(cbid) && status && *status == CUDA_SUCCESS) {
		app_syncs.fetch_add(1);
		launches_after_sync.store(0);
		if (auto fn = sync_listener.load())
			fn();
	}
	return false;
}

inline void note_launch() { launches_after_sync.fetch_add(1); }

// Runs the layer's exit delivery once; true the first time.
inline bool finish()
{
	void (*fn)(void) = nullptr;
	{
		std::lock_guard<std::recursive_mutex> g(exit_mu);
		if (exit_done)
			return false;
		exit_done = true;
		fn = exit_fn;
	}
	if (fn)
		fn();
	return true;
}
} // namespace gmh
