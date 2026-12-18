// #include "pos/cuda_impl/utils/fatbin.h"
#include "cuda.h"
#include "cuda_runtime_api.h"
#include "driver_types.h"
#include "spdlog/spdlog.h"
#include "vector_types.h"
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <dlfcn.h>
#include <frida-gum.h>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>
#include <boost/core/demangle.hpp>
#include "nv_attach_impl.hpp"
#include "probed_launch_activity.hpp"
#include "bpftime_ratelimited_log.hpp"
#include "recstream_deliver.hpp"
#include <stdexcept>
using namespace bpftime;
using namespace attach;

#define CUDA_DRIVER_CHECK_EXCEPTION(expr, message)                             \
	do {                                                                   \
		if (auto err = expr; err != CUDA_SUCCESS) {                    \
			SPDLOG_ERROR("{}: {}", message, (int)err);             \
			throw std::runtime_error(message);                     \
		}                                                              \
	} while (false)

extern "C" {

typedef struct __attribute__((__packed__)) fat_elf_header {
	uint32_t magic;
	uint16_t version;
	uint16_t header_size;
	uint64_t size;
} fat_elf_header_t;
}

typedef struct _CUDARuntimeFunctionHooker {
	GObject parent;
} CUDARuntimeFunctionHooker;

static void cuda_runtime_function_hooker_iface_init(gpointer g_iface,
						    gpointer iface_data);

// #define EXAMPLE_TYPE_LISTENER (cuda_runtime_function_hooker_iface_init())
G_DECLARE_FINAL_TYPE(CUDARuntimeFunctionHooker, cuda_runtime_function_hooker,
		     BPFTIME, NV_ATTACH_IMPL, GObject)
G_DEFINE_TYPE_EXTENDED(
	CUDARuntimeFunctionHooker, cuda_runtime_function_hooker, G_TYPE_OBJECT,
	0,
	G_IMPLEMENT_INTERFACE(GUM_TYPE_INVOCATION_LISTENER,
			      cuda_runtime_function_hooker_iface_init))

using cu_graph_add_kernel_node_v1_fn_t =
	CUresult (*)(CUgraphNode *, CUgraph, const CUgraphNode *, size_t,
		     const CUDA_KERNEL_NODE_PARAMS_v1 *);
using cu_graph_add_kernel_node_v2_fn_t = decltype(&cuGraphAddKernelNode_v2);
using cu_graph_exec_kernel_node_set_params_v1_fn_t = CUresult (*)(
	CUgraphExec, CUgraphNode, const CUDA_KERNEL_NODE_PARAMS_v1 *);
using cu_graph_exec_kernel_node_set_params_v2_fn_t =
	decltype(&cuGraphExecKernelNodeSetParams_v2);
using cu_graph_kernel_node_set_params_v1_fn_t =
	CUresult (*)(CUgraphNode, const CUDA_KERNEL_NODE_PARAMS_v1 *);
using cu_graph_kernel_node_set_params_v2_fn_t =
	decltype(&cuGraphKernelNodeSetParams_v2);
using cuda_memcpy_from_symbol_async_fn_t = decltype(&cudaMemcpyFromSymbolAsync);
using cuda_memcpy_from_symbol_fn_t = decltype(&cudaMemcpyFromSymbol);

using cuda_launch_kernel_fn_t = cudaError_t (*)(const void *, dim3, dim3,
						void **, size_t, cudaStream_t);
using cu_launch_kernel_fn_t = CUresult (*)(CUfunction, unsigned int,
					   unsigned int, unsigned int,
					   unsigned int, unsigned int,
					   unsigned int, unsigned int, CUstream,
					   void **, void **);

static bool cuda_graph_stream_is_capturing(cudaStream_t stream)
{
	cudaStreamCaptureStatus status = cudaStreamCaptureStatusNone;
	auto err = cudaStreamIsCapturing(stream, &status);
	if (err != cudaSuccess) {
		SPDLOG_WARN("Call to cudaStreamIsCapturing failed: {}",
			    (int)err);
		return false;
	}
	return status != cudaStreamCaptureStatusNone;
}

// threads of a launch, for nv_attach_impl::check_device_array_threads
static uint64_t launch_threads(dim3 grid, dim3 block)
{
	return (uint64_t)grid.x * grid.y * grid.z * block.x * block.y *
	       block.z;
}

static cudaError_t
cuda_launch_kernel_common(nv_attach_impl *impl, void *original_fn_ptr,
			  const void *func, dim3 grid_dim, dim3 block_dim,
			  void **args, size_t shared_mem, cudaStream_t stream)
{
	auto original =
		reinterpret_cast<cuda_launch_kernel_fn_t>(original_fn_ptr);
	if (!original) {
		SPDLOG_ERROR("Original cudaLaunchKernel function is null");
		return cudaErrorUnknown;
	}
	if (impl == nullptr)
		return original(func, grid_dim, block_dim, args, shared_mem,
				stream);
	if (!impl->is_enabled())
		return original(func, grid_dim, block_dim, args, shared_mem,
				stream);
	if (cuda_graph_stream_is_capturing(stream))
		return original(func, grid_dim, block_dim, args, shared_mem,
				stream);

	// Ensure a CUDA context is current for this thread before calling
	// driver APIs
	{
		CUcontext current = nullptr;
		if (cuCtxGetCurrent(&current) != CUDA_SUCCESS ||
		    current == nullptr) {
			cuInit(0);
			int dev_index = 0;
			if (const char *p = getenv("BPFTIME_CUDA_DEVICE");
			    p && p[0] != '\0') {
				try {
					dev_index = std::stoi(std::string(p));
					if (dev_index < 0)
						dev_index = 0;
				} catch (...) {
					dev_index = 0;
				}
			}
			CUdevice dev = 0;
			if (cuDeviceGet(&dev, dev_index) == CUDA_SUCCESS) {
				CUcontext ctx = nullptr;
				if (cuDevicePrimaryCtxRetain(&ctx, dev) ==
					    CUDA_SUCCESS &&
				    ctx != nullptr) {
					cuCtxSetCurrent(ctx);
				}
			}
		}
	}

	const auto log_cufunc_attrs = [](CUfunction f) {
		if (f == nullptr)
			return;
		int local_bytes = 0;
		int shared_bytes = 0;
		int const_bytes = 0;
		int regs = 0;
		int max_tpb = 0;
		cuFuncGetAttribute(&local_bytes,
				   CU_FUNC_ATTRIBUTE_LOCAL_SIZE_BYTES, f);
		cuFuncGetAttribute(&shared_bytes,
				   CU_FUNC_ATTRIBUTE_SHARED_SIZE_BYTES, f);
		cuFuncGetAttribute(&const_bytes,
				   CU_FUNC_ATTRIBUTE_CONST_SIZE_BYTES, f);
		cuFuncGetAttribute(&regs, CU_FUNC_ATTRIBUTE_NUM_REGS, f);
		cuFuncGetAttribute(&max_tpb,
				   CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK, f);
		SPDLOG_WARN(
			"Patched CUfunction attrs: local={}B shared={}B const={}B regs={} max_tpb={}",
			local_bytes, shared_bytes, const_bytes, regs, max_tpb);
	};

	if (auto itr1 = impl->symbol_address_to_fatbin.find((void *)func);
	    itr1 != impl->symbol_address_to_fatbin.end()) {
		const auto &fatbin = *itr1->second;
		const auto &handle =
			fatbin.function_addr_to_symbol.at((void *)func);
		SPDLOG_DEBUG("Launching kernel..");
		if (auto err = cuLaunchKernel(
			    handle.func, grid_dim.x, grid_dim.y, grid_dim.z,
			    block_dim.x, block_dim.y, block_dim.z, shared_mem,
			    stream, args, nullptr);
		    err != CUDA_SUCCESS) {
			const char *error_name = nullptr;
			const char *error_string = nullptr;
			cuGetErrorName(err, &error_name);
			cuGetErrorString(err, &error_string);
			SPDLOG_ERROR("Unable to launch kernel: {} ({})",
				     error_name ? error_name : "UNKNOWN",
				     error_string ? error_string :
						    "No description");
			SPDLOG_ERROR("Error code: {}", (int)err);
			log_cufunc_attrs(handle.func);
			// Preserve target semantics: fall back to the original
			// runtime launch path if patched launch fails.
			return original(func, grid_dim, block_dim, args,
					shared_mem, stream);
		}
		impl->record_patched_launch(stream);
		impl->check_device_array_threads(
			launch_threads(grid_dim, block_dim));
		return cudaSuccess;
	}

	// Late attach: if bootstrap hasn't completed yet, fall back to the
	// original launch path (bootstrap is kicked off during attach/refresh).
	// With load-time substitution every launch takes this path: a kernel
	// of a patched image runs its probes, and the host-call watcher keeps
	// awake while it may run.
	if (!impl->is_late_bootstrap_done()) {
		auto err = original(func, grid_dim, block_dim, args, shared_mem,
				    stream);
		if (err == cudaSuccess &&
		    impl->note_launch_if_probed(func, stream))
			impl->check_device_array_threads(
				launch_threads(grid_dim, block_dim));
		return err;
	}

	// Fallback path for late attach: resolve host stub symbol name to
	// locate the patched CUfunction mapping.
	if (auto name = impl->resolve_host_function_symbol((void *)func);
	    name) {
		if (auto patched = impl->find_patched_kernel_function(*name);
		    patched) {
			SPDLOG_DEBUG(
				"Late attach launch: resolved {} -> patched CUfunction",
				name->c_str());
			if (auto err = cuLaunchKernel(*patched, grid_dim.x,
						      grid_dim.y, grid_dim.z,
						      block_dim.x, block_dim.y,
						      block_dim.z, shared_mem,
						      stream, args, nullptr);
			    err != CUDA_SUCCESS) {
				const char *error_name = nullptr;
				const char *error_string = nullptr;
				cuGetErrorName(err, &error_name);
				cuGetErrorString(err, &error_string);
				SPDLOG_ERROR(
					"Unable to launch patched kernel {}: {} ({})",
					name->c_str(),
					error_name ? error_name : "UNKNOWN",
					error_string ? error_string :
						       "No description");
				log_cufunc_attrs(*patched);
				// Preserve target semantics: fall back to
				// original runtime launch path if patched
				// launch fails.
				return original(func, grid_dim, block_dim, args,
						shared_mem, stream);
			}
			impl->record_patched_launch(stream);
			impl->check_device_array_threads(
				launch_threads(grid_dim, block_dim));
			return cudaSuccess;
		}
		BPFTIME_LOG_WARN_RATELIMITED(
			"nv_attach_impl: late path: a launch of {} found no patched kernel; it runs unpatched",
			name->c_str());
	} else {
		BPFTIME_LOG_WARN_RATELIMITED(
			"nv_attach_impl: late path: a launch of {:x} could not be named (a CUDA 13 kernel handle or a stripped binary); it runs unpatched",
			(uintptr_t)func);
	}

	return original(func, grid_dim, block_dim, args, shared_mem, stream);
}

static void example_listener_on_enter_impl(GumInvocationContext *ic)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto context =
		GUM_IC_GET_FUNC_DATA(ic, CUDARuntimeFunctionHookerContext *);
	if (context == nullptr || context->impl == nullptr ||
	    !context->impl->is_enabled())
		return;
	// Patched as cudart loads the fatbin: no copy of it is loaded here.
	if (context->impl->substitutes_at_load() &&
	    (context->to_function == AttachedToFunction::RegisterFatbin ||
	     context->to_function == AttachedToFunction::RegisterFunction ||
	     context->to_function == AttachedToFunction::RegisterVariable ||
	     context->to_function == AttachedToFunction::RegisterFatbinEnd))
		return;
	if (context->to_function == AttachedToFunction::RegisterFatbin) {
		SPDLOG_DEBUG("Entering __cudaRegisterFatBinary..");
		context->impl->current_fatbin = nullptr;

		auto header = (__fatBinC_Wrapper_t *)
			gum_invocation_context_get_nth_argument(gum_ctx, 0);
		auto data = (const char *)header->data;
		fat_elf_header_t *curr_header = (fat_elf_header_t *)data;
		const char *tail = (const char *)curr_header;
		while (true) {
			// #define FATBIN_TEXT_MAGIC 0xBA55ED50
			if (curr_header->magic == 0xBA55ED50) {
				SPDLOG_DEBUG(
					"Got CUBIN section header size = {}, size = {}",
					static_cast<int>(
						curr_header->header_size),
					static_cast<int>(curr_header->size));
				tail = ((const char *)curr_header) +
				       curr_header->header_size +
				       curr_header->size;
				curr_header = (fat_elf_header_t *)tail;
			} else {
				break;
			}
		};
		std::vector<uint8_t> data_vec((uint8_t *)data, (uint8_t *)tail);
		SPDLOG_INFO("Finally size = {}", data_vec.size());
		auto extracted_ptx =
			context->impl->extract_ptxs(std::move(data_vec));
		SPDLOG_INFO("Patching PTXs");
		auto fatbin_record = std::make_unique<struct fatbin_record>();
		fatbin_record->original_ptx = extracted_ptx;
		fatbin_record->module_pool = context->impl->module_pool;
		fatbin_record->ptx_pool = context->impl->ptx_pool;

		context->impl->fatbin_records.emplace_back(
			std::move(fatbin_record));
		context->impl->current_fatbin =
			context->impl->fatbin_records.back().get();

	} else if (context->to_function ==
		   AttachedToFunction::RegisterFunction) {
		SPDLOG_DEBUG("Entering __cudaRegisterFunction..");
		auto &impl = *context->impl;
		auto current_fatbin = context->impl->current_fatbin;
		if (current_fatbin == nullptr)
			return;
		current_fatbin->try_loading_ptxs(*context->impl);

		auto func_addr =
			gum_invocation_context_get_nth_argument(gum_ctx, 1);
		auto symbol_name =
			(const char *)gum_invocation_context_get_nth_argument(
				gum_ctx, 3);
		if (auto ok = current_fatbin->find_and_fill_function_info(
			    func_addr, symbol_name);
		    !ok) {
			SPDLOG_WARN(
				"Unable to find_and_fill function info of symbol named {}, the PTX may not be compiled due to not modifying by nv_attach_impl",
				symbol_name);
		} else {
			context->impl->symbol_address_to_fatbin[func_addr] =
				current_fatbin;
			if (auto itr = current_fatbin->function_addr_to_symbol
					       .find(func_addr);
			    itr !=
			    current_fatbin->function_addr_to_symbol.end())
				impl.record_patched_kernel_function(
					std::string(symbol_name),
					itr->second.func);
			SPDLOG_DEBUG(
				"Registered kernel function name {} addr {:x}",
				symbol_name, (uintptr_t)func_addr);
		}

	} else if (context->to_function ==
		   AttachedToFunction::RegisterVariable) {
		SPDLOG_DEBUG("Entering __cudaRegisterVar");
		auto current_fatbin = context->impl->current_fatbin;
		if (current_fatbin == nullptr)
			return;
		current_fatbin->try_loading_ptxs(*context->impl);
		auto fatbin_handle =
			gum_invocation_context_get_nth_argument(gum_ctx, 0);
		auto var_addr =
			gum_invocation_context_get_nth_argument(gum_ctx, 1);
		auto symbol_name =
			(const char *)gum_invocation_context_get_nth_argument(
				gum_ctx, 3);
		SPDLOG_DEBUG("Registering variable named {}", symbol_name);

		if (bool ok = current_fatbin->find_and_fill_variable_info(
			    var_addr, symbol_name);
		    !ok) {
			SPDLOG_WARN(
				"Unable to find_and_fill variable info of symbol names {}, the PTX may not be compiled due to not modifying by nv_attach_impl",
				symbol_name);
		} else {
			context->impl->symbol_address_to_fatbin[var_addr] =
				current_fatbin;
			SPDLOG_DEBUG("Registered variable name {} addr {:x}",
				     symbol_name, (uintptr_t)var_addr);
		}

	} else if (context->to_function ==
		   AttachedToFunction::RegisterFatbinEnd) {
		SPDLOG_DEBUG("Entering __cudaRegisterFatBinaryEnd..");
		auto &current_fatbin = context->impl->current_fatbin;

		current_fatbin = nullptr;
	} else if (context->to_function ==
			   AttachedToFunction::CudaMemcpyToSymbol ||
		   context->to_function ==
			   AttachedToFunction::CudaMemcpyToSymbolAsync) {
		auto symbol =
			(const void *)gum_invocation_context_get_nth_argument(
				gum_ctx, 0);
		auto src =
			(const void *)gum_invocation_context_get_nth_argument(
				gum_ctx, 1);
		auto count = static_cast<size_t>(reinterpret_cast<uintptr_t>(
			gum_invocation_context_get_nth_argument(gum_ctx, 2)));
		auto offset = static_cast<size_t>(reinterpret_cast<uintptr_t>(
			gum_invocation_context_get_nth_argument(gum_ctx, 3)));
		auto kind =
			static_cast<cudaMemcpyKind>(reinterpret_cast<uintptr_t>(
				gum_invocation_context_get_nth_argument(gum_ctx,
									4)));
		cudaStream_t stream = nullptr;
		bool async = context->to_function ==
			     AttachedToFunction::CudaMemcpyToSymbolAsync;
		if (async) {
			stream = (cudaStream_t)
				gum_invocation_context_get_nth_argument(gum_ctx,
									5);
		}
		context->impl->mirror_cuda_memcpy_to_symbol(
			symbol, src, count, offset, kind, stream, async);
	}
}

// Frida-Gum invokes these listeners through a C frame. A C++ exception
// escaping across that frame is undefined behavior and surfaces as a glib
// assertion (SIGTRAP with a core dump), the host crash reported in issue
// #409. The wrappers contain every failure so the original CUDA runtime
// call continues untouched when instrumentation cannot proceed: a fatbin
// that cannot be patched keeps its original module.
static void example_listener_on_enter(GumInvocationListener *listener,
				      GumInvocationContext *ic)
{
	try {
		if (ic != nullptr)
			example_listener_on_enter_impl(ic);
	} catch (const std::exception &ex) {
		SPDLOG_ERROR(
			"CUDA attach on_enter failed, continuing without instrumentation: {}",
			ex.what());
	} catch (...) {
		SPDLOG_ERROR(
			"CUDA attach on_enter failed with an unknown error, continuing without instrumentation");
	}
}

static void example_listener_on_leave_impl(GumInvocationContext *ic)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto context =
		GUM_IC_GET_FUNC_DATA(ic, CUDARuntimeFunctionHookerContext *);
	if (context == nullptr || context->impl == nullptr ||
	    !context->impl->is_enabled())
		return;
	if (context->to_function == AttachedToFunction::RegisterFatbin) {
		SPDLOG_DEBUG("Leaving RegisterFatbin");
	} else if (context->to_function ==
		   AttachedToFunction::RegisterFunction) {
		SPDLOG_DEBUG("Leaving RegisterFunction");
	} else if (context->to_function ==
		   AttachedToFunction::RegisterVariable) {
		SPDLOG_DEBUG("Leaving __cudaRegisterVar");
	} else if (context->to_function ==
		   AttachedToFunction::RegisterFatbinEnd) {
		SPDLOG_DEBUG("Leaving __cudaRegisterFatBinaryEnd..");
	}
}

static void example_listener_on_leave(GumInvocationListener *listener,
				      GumInvocationContext *ic)
{
	try {
		if (ic != nullptr)
			example_listener_on_leave_impl(ic);
	} catch (const std::exception &ex) {
		SPDLOG_ERROR(
			"CUDA attach on_leave failed, continuing without instrumentation: {}",
			ex.what());
	} catch (...) {
		SPDLOG_ERROR(
			"CUDA attach on_leave failed with an unknown error, continuing without instrumentation");
	}
}

static void
cuda_runtime_function_hooker_class_init(CUDARuntimeFunctionHookerClass *klass)
{
}

static void cuda_runtime_function_hooker_iface_init(gpointer g_iface,
						    gpointer iface_data)
{
	auto iface = (GumInvocationListenerInterface *)g_iface;

	iface->on_enter = example_listener_on_enter;
	iface->on_leave = example_listener_on_leave;
}

static void cuda_runtime_function_hooker_init(CUDARuntimeFunctionHooker *self)
{
}

extern "C" cudaError_t
cuda_runtime_function__cudaLaunchKernel(const void *func, dim3 grid_dim,
					dim3 block_dim, void **args,
					size_t shared_mem, cudaStream_t stream)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	if (impl != nullptr) {
		SPDLOG_DEBUG("grid_dim: {}, {}, {}", grid_dim.x, grid_dim.y,
			     grid_dim.z);
		SPDLOG_DEBUG("block_dim: {}, {}, {}", block_dim.x, block_dim.y,
			     block_dim.z);
	}
	void *original =
		state->orig_cuda_launch_kernel.load(std::memory_order_acquire);
	return cuda_launch_kernel_common(impl, original, func, grid_dim,
					 block_dim, args, shared_mem, stream);
}

static std::optional<std::string>
cuda_graph_maybe_get_kernel_name_from_cufunction(nv_attach_impl &impl,
						 CUfunction function)
{
	if (auto cached = impl.find_original_kernel_name(function); cached)
		return cached;
	using cu_func_get_name_fn_t = CUresult (*)(const char **, CUfunction);
	static cu_func_get_name_fn_t cu_func_get_name =
		(cu_func_get_name_fn_t)dlsym(RTLD_DEFAULT, "cuFuncGetName");
	if (!cu_func_get_name)
		return std::nullopt;
	const char *name = nullptr;
	if (auto err = cu_func_get_name(&name, function); err != CUDA_SUCCESS)
		return std::nullopt;
	if (name == nullptr || name[0] == '\0')
		return std::nullopt;
	impl.record_original_cufunction_name(function, std::string(name));
	return std::string(name);
}

static std::optional<std::string>
cuda_graph_maybe_get_kernel_name_from_cukernel(CUkernel kernel)
{
	using cu_kernel_get_name_fn_t = CUresult (*)(const char **, CUkernel);
	static cu_kernel_get_name_fn_t cu_kernel_get_name =
		(cu_kernel_get_name_fn_t)dlsym(RTLD_DEFAULT, "cuKernelGetName");
	if (!cu_kernel_get_name)
		return std::nullopt;
	const char *name = nullptr;
	if (auto err = cu_kernel_get_name(&name, kernel); err != CUDA_SUCCESS)
		return std::nullopt;
	if (name == nullptr)
		return std::nullopt;
	return std::string(name);
}

static CUresult cu_launch_kernel_common(
	nv_attach_impl *impl, void *original_fn_ptr, CUfunction func,
	unsigned int grid_dim_x, unsigned int grid_dim_y, unsigned int grid_dim_z,
	unsigned int block_dim_x, unsigned int block_dim_y,
	unsigned int block_dim_z, unsigned int shared_mem_bytes, CUstream stream,
	void **kernel_params, void **extra)
{
	auto original = reinterpret_cast<cu_launch_kernel_fn_t>(original_fn_ptr);
	if (!original) {
		SPDLOG_ERROR("Original cuLaunchKernel function is null");
		return CUDA_ERROR_UNKNOWN;
	}
	// the agent's own kernels (probed_launch_activity::agent_launch)
	if (probed_launch_activity::agent_launch_depth() != 0)
		return original(func, grid_dim_x, grid_dim_y, grid_dim_z,
				block_dim_x, block_dim_y, block_dim_z,
				shared_mem_bytes, stream, kernel_params, extra);
	if (impl == nullptr)
		return original(func, grid_dim_x, grid_dim_y, grid_dim_z,
				block_dim_x, block_dim_y, block_dim_z,
				shared_mem_bytes, stream, kernel_params, extra);
	if (!impl->is_enabled())
		return original(func, grid_dim_x, grid_dim_y, grid_dim_z,
				block_dim_x, block_dim_y, block_dim_z,
				shared_mem_bytes, stream, kernel_params, extra);
	if (!impl->is_late_bootstrap_done()) {
		// as in cuda_launch_kernel_common
		auto err = original(func, grid_dim_x, grid_dim_y, grid_dim_z,
				    block_dim_x, block_dim_y, block_dim_z,
				    shared_mem_bytes, stream, kernel_params,
				    extra);
		if (err == CUDA_SUCCESS &&
		    impl->note_launch_if_probed(func, stream))
			impl->check_device_array_threads(
				launch_threads(dim3(grid_dim_x, grid_dim_y,
						    grid_dim_z),
					       dim3(block_dim_x, block_dim_y,
						    block_dim_z)));
		return err;
	}

	auto kernel_name = cuda_graph_maybe_get_kernel_name_from_cufunction(
		*impl, func);
	if (kernel_name) {
		// A patched function is what the cudaLaunchKernel redirect
		// passes here: it records its own launch.
		if (auto patched = impl->find_patched_kernel_function(*kernel_name);
		    patched && *patched != func) {
			auto err = original(*patched, grid_dim_x, grid_dim_y,
					    grid_dim_z, block_dim_x, block_dim_y,
					    block_dim_z, shared_mem_bytes, stream,
					    kernel_params, extra);
			if (err == CUDA_SUCCESS) {
				// after the launch: detach waits for it
				impl->record_patched_launch(
					reinterpret_cast<cudaStream_t>(stream));
				impl->check_device_array_threads(launch_threads(
					dim3(grid_dim_x, grid_dim_y, grid_dim_z),
					dim3(block_dim_x, block_dim_y,
					     block_dim_z)));
				return err;
			}
			BPFTIME_LOG_WARN_RATELIMITED(
				"nv_attach_impl: late path: the patched launch of {} failed ({}); launching the original",
				kernel_name->c_str(), (int)err);
		}
	} else {
		BPFTIME_LOG_WARN_RATELIMITED(
			"nv_attach_impl: late path: a cuLaunchKernel of {:x} could not be named (a CUDA 13 kernel handle); it runs unpatched",
			(uintptr_t)func);
	}
	return original(func, grid_dim_x, grid_dim_y, grid_dim_z, block_dim_x,
			block_dim_y, block_dim_z, shared_mem_bytes, stream,
			kernel_params, extra);
}

// The application's synchronizations: counted for the GPU map delivery
// (probed_launch_activity::note_app_sync) after the original returned
// success.
static nv_attach_hook_state *sync_hook_state()
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = gum_ctx ? (nv_attach_hook_state *)
					gum_invocation_context_get_replacement_data(
						gum_ctx) :
				nullptr;
	return state ? state : &nv_attach_get_hook_state();
}
extern "C" CUresult cuda_driver_function__cuStreamSynchronize(CUstream s)
{
	auto fn = (CUresult(*)(CUstream))sync_hook_state()
			  ->orig_cu_stream_synchronize.load(
				  std::memory_order_acquire);
	CUresult r = fn ? fn(s) : CUDA_ERROR_NOT_INITIALIZED;
	if (r == CUDA_SUCCESS)
		launch_activity().note_app_sync();
	return r;
}
extern "C" CUresult cuda_driver_function__cuStreamSynchronize_ptsz(CUstream s)
{
	auto fn = (CUresult(*)(CUstream))sync_hook_state()
			  ->orig_cu_stream_synchronize_ptsz.load(
				  std::memory_order_acquire);
	CUresult r = fn ? fn(s) : CUDA_ERROR_NOT_INITIALIZED;
	if (r == CUDA_SUCCESS)
		launch_activity().note_app_sync();
	return r;
}
extern "C" CUresult cuda_driver_function__cuCtxSynchronize()
{
	auto fn = (CUresult(*)())sync_hook_state()
			  ->orig_cu_ctx_synchronize.load(
				  std::memory_order_acquire);
	CUresult r = fn ? fn() : CUDA_ERROR_NOT_INITIALIZED;
	if (r == CUDA_SUCCESS)
		launch_activity().note_app_sync();
	return r;
}
extern "C" CUresult cuda_driver_function__cuCtxSynchronize_v2(CUcontext c)
{
	auto fn = (CUresult(*)(CUcontext))sync_hook_state()
			  ->orig_cu_ctx_synchronize_v2.load(
				  std::memory_order_acquire);
	CUresult r = fn ? fn(c) : CUDA_ERROR_NOT_INITIALIZED;
	if (r == CUDA_SUCCESS)
		launch_activity().note_app_sync();
	return r;
}
extern "C" CUresult cuda_driver_function__cuEventSynchronize(CUevent e)
{
	auto fn = (CUresult(*)(CUevent))sync_hook_state()
			  ->orig_cu_event_synchronize.load(
				  std::memory_order_acquire);
	CUresult r = fn ? fn(e) : CUDA_ERROR_NOT_INITIALIZED;
	if (r == CUDA_SUCCESS)
		launch_activity().note_app_sync();
	return r;
}

// Pre-waits (gpu/pw-20261218): an application call that blocks until the GPU
// has run the work queued before it holds every other thread's kernel launch
// until it returns, so the GPU map delivery, which launches kernels, stalls as
// long as the application waits. Each replacement waits first with a call that
// does not hold launches (gpu_maps decides; nothing before a record stream
// block exists), then makes the original call, which then finds the work done.
// The wait is the one the original call makes anyway: synchronous copies wait
// for their stream (legacy or per-thread), frees for the context, asynchronous
// copies only into pageable memory (the only case that blocks).
namespace
{
namespace pw = bpftime_gpu_maps::recstream;
template <size_t I> void *prewait_original()
{
	return sync_hook_state()->orig_prewait[I].load(
		std::memory_order_acquire);
}
} // namespace
#define BPFTIME_PW_HOOK(I, NAME, PARAMS, ARGS, WAIT)                           \
	extern "C" CUresult cuda_driver_function__pw_##NAME PARAMS             \
	{                                                                      \
		auto fn = (CUresult(*) PARAMS)prewait_original<I>();           \
		if (fn == nullptr)                                             \
			return CUDA_ERROR_NOT_INITIALIZED;                     \
		WAIT;                                                          \
		return fn ARGS;                                                \
	}
#define PW_LEGACY pw::prewait_stream(CU_STREAM_LEGACY)
#define PW_PER_THREAD pw::prewait_stream(CU_STREAM_PER_THREAD)
BPFTIME_PW_HOOK(0, cuMemcpy, (CUdeviceptr d, CUdeviceptr s, size_t n), (d, s, n), PW_LEGACY)
BPFTIME_PW_HOOK(1, cuMemcpy_ptds, (CUdeviceptr d, CUdeviceptr s, size_t n), (d, s, n), PW_PER_THREAD)
BPFTIME_PW_HOOK(2, cuMemcpyDtoH_v2, (void *d, CUdeviceptr s, size_t n), (d, s, n), PW_LEGACY)
BPFTIME_PW_HOOK(3, cuMemcpyDtoH_v2_ptds, (void *d, CUdeviceptr s, size_t n), (d, s, n), PW_PER_THREAD)
BPFTIME_PW_HOOK(4, cuMemcpyHtoD_v2, (CUdeviceptr d, const void *s, size_t n), (d, s, n), PW_LEGACY)
BPFTIME_PW_HOOK(5, cuMemcpyHtoD_v2_ptds, (CUdeviceptr d, const void *s, size_t n), (d, s, n), PW_PER_THREAD)
BPFTIME_PW_HOOK(6, cuMemcpy2D_v2, (const void *p), (p), PW_LEGACY)
BPFTIME_PW_HOOK(7, cuMemcpy2D_v2_ptds, (const void *p), (p), PW_PER_THREAD)
BPFTIME_PW_HOOK(8, cuMemcpy2DUnaligned_v2, (const void *p), (p), PW_LEGACY)
BPFTIME_PW_HOOK(9, cuMemcpy2DUnaligned_v2_ptds, (const void *p), (p), PW_PER_THREAD)
BPFTIME_PW_HOOK(10, cuMemcpy3D_v2, (const void *p), (p), PW_LEGACY)
BPFTIME_PW_HOOK(11, cuMemcpy3D_v2_ptds, (const void *p), (p), PW_PER_THREAD)
BPFTIME_PW_HOOK(12, cuMemcpyDtoHAsync_v2, (void *d, CUdeviceptr s, size_t n, CUstream st), (d, s, n, st), pw::prewait_async_copy(d, st))
BPFTIME_PW_HOOK(13, cuMemcpyDtoHAsync_v2_ptsz, (void *d, CUdeviceptr s, size_t n, CUstream st), (d, s, n, st), pw::prewait_async_copy(d, st))
BPFTIME_PW_HOOK(14, cuMemcpyAsync, (CUdeviceptr d, CUdeviceptr s, size_t n, CUstream st), (d, s, n, st), pw::prewait_async_copy((const void *)d, st))
BPFTIME_PW_HOOK(15, cuMemcpyAsync_ptsz, (CUdeviceptr d, CUdeviceptr s, size_t n, CUstream st), (d, s, n, st), pw::prewait_async_copy((const void *)d, st))
BPFTIME_PW_HOOK(16, cuMemFree_v2, (CUdeviceptr p), (p), if (p) pw::prewait_context())
BPFTIME_PW_HOOK(17, cuMemFreeHost, (void *p), (p), pw::prewait_context())
#undef PW_LEGACY
#undef PW_PER_THREAD
#undef BPFTIME_PW_HOOK
extern "C" const nv_prewait_hook *nv_attach_prewait_hooks(size_t *n)
{
#define PW_ENTRY(NAME) { #NAME, (void *)&cuda_driver_function__pw_##NAME }
	static const nv_prewait_hook hooks[] = {
		PW_ENTRY(cuMemcpy), PW_ENTRY(cuMemcpy_ptds),
		PW_ENTRY(cuMemcpyDtoH_v2), PW_ENTRY(cuMemcpyDtoH_v2_ptds),
		PW_ENTRY(cuMemcpyHtoD_v2), PW_ENTRY(cuMemcpyHtoD_v2_ptds),
		PW_ENTRY(cuMemcpy2D_v2), PW_ENTRY(cuMemcpy2D_v2_ptds),
		PW_ENTRY(cuMemcpy2DUnaligned_v2),
		PW_ENTRY(cuMemcpy2DUnaligned_v2_ptds), PW_ENTRY(cuMemcpy3D_v2),
		PW_ENTRY(cuMemcpy3D_v2_ptds), PW_ENTRY(cuMemcpyDtoHAsync_v2),
		PW_ENTRY(cuMemcpyDtoHAsync_v2_ptsz), PW_ENTRY(cuMemcpyAsync),
		PW_ENTRY(cuMemcpyAsync_ptsz), PW_ENTRY(cuMemFree_v2),
		PW_ENTRY(cuMemFreeHost),
	};
#undef PW_ENTRY
	static_assert(sizeof(hooks) / sizeof(hooks[0]) ==
		      nv_attach_hook_state::PREWAIT_HOOKS);
	*n = sizeof(hooks) / sizeof(hooks[0]);
	return hooks;
}

extern "C" CUresult cuda_driver_function__cuLaunchKernel(
	CUfunction func, unsigned int gridDimX, unsigned int gridDimY,
	unsigned int gridDimZ, unsigned int blockDimX, unsigned int blockDimY,
	unsigned int blockDimZ, unsigned int sharedMemBytes, CUstream hStream,
	void **kernelParams, void **extra)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	void *original =
		state->orig_cu_launch_kernel.load(std::memory_order_acquire);
	return cu_launch_kernel_common(impl, original, func, gridDimX, gridDimY,
				       gridDimZ, blockDimX, blockDimY, blockDimZ,
				       sharedMemBytes, hStream, kernelParams,
				       extra);
}

extern "C" cudaError_t cuda_runtime_function__cudaLaunchKernel_ptsz(
	const void *func, dim3 grid_dim, dim3 block_dim, void **args,
	size_t shared_mem, cudaStream_t stream)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	if (impl != nullptr) {
		SPDLOG_DEBUG("grid_dim: {}, {}, {}", grid_dim.x, grid_dim.y,
			     grid_dim.z);
		SPDLOG_DEBUG("block_dim: {}, {}, {}", block_dim.x, block_dim.y,
			     block_dim.z);
	}
	void *original = state->orig_cuda_launch_kernel_ptsz.load(
		std::memory_order_acquire);
	// _ptsz: stream 0 is this thread's default stream, not the legacy one
	// (an event recorded on the legacy stream would serialize the
	// application's blocking streams)
	if (stream == nullptr)
		stream = cudaStreamPerThread;
	return cuda_launch_kernel_common(impl, original, func, grid_dim,
					 block_dim, args, shared_mem, stream);
}

static const CUDA_KERNEL_NODE_PARAMS_v1 *
cuda_graph_maybe_patch_kernel_node_params_v1(
	nv_attach_impl &impl, const CUDA_KERNEL_NODE_PARAMS_v1 *params,
	CUDA_KERNEL_NODE_PARAMS_v1 &patched_params)
{
	if (params == nullptr || params->func == nullptr) {
		return params;
	}
	auto kernel_name = cuda_graph_maybe_get_kernel_name_from_cufunction(
		impl, params->func);
	if (!kernel_name) {
		return params;
	}
	auto patched_func = impl.find_patched_kernel_function(*kernel_name);
	if (!patched_func) {
		return params;
	}
	patched_params = *params;
	patched_params.func = *patched_func;
	return &patched_params;
}

static const CUDA_KERNEL_NODE_PARAMS_v2 *
cuda_graph_maybe_patch_kernel_node_params_v2(
	nv_attach_impl &impl, const CUDA_KERNEL_NODE_PARAMS_v2 *params,
	CUDA_KERNEL_NODE_PARAMS_v2 &patched_params)
{
	if (params == nullptr) {
		return params;
	}
	std::optional<std::string> kernel_name;
	if (params->func != nullptr) {
		kernel_name = cuda_graph_maybe_get_kernel_name_from_cufunction(
			impl, params->func);
	} else if (params->kern != nullptr) {
		kernel_name = cuda_graph_maybe_get_kernel_name_from_cukernel(
			params->kern);
	} else {
	}
	if (!kernel_name) {
		return params;
	}
	auto patched_func = impl.find_patched_kernel_function(*kernel_name);
	if (!patched_func) {
		return params;
	}
	patched_params = *params;
	patched_params.func = *patched_func;
	patched_params.kern = nullptr;
	return &patched_params;
}

extern "C" CUresult cuda_driver_function__cuGraphAddKernelNode_v1(
	CUgraphNode *phGraphNode, CUgraph hGraph,
	const CUgraphNode *dependencies, size_t numDependencies,
	const CUDA_KERNEL_NODE_PARAMS_v1 *nodeParams)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original = reinterpret_cast<cu_graph_add_kernel_node_v1_fn_t>(
		state->orig_cu_graph_add_kernel_node_v1.load(
			std::memory_order_acquire));
	if (!original)
		return CUDA_ERROR_UNKNOWN;
	if (impl == nullptr || !impl->is_enabled())
		return original(phGraphNode, hGraph, dependencies,
				numDependencies, nodeParams);
	CUDA_KERNEL_NODE_PARAMS_v1 patched_params;
	auto params_to_use = cuda_graph_maybe_patch_kernel_node_params_v1(
		*impl, nodeParams, patched_params);
	return original(phGraphNode, hGraph, dependencies, numDependencies,
			params_to_use);
}

extern "C" CUresult cuda_driver_function__cuGraphAddKernelNode_v2(
	CUgraphNode *phGraphNode, CUgraph hGraph,
	const CUgraphNode *dependencies, size_t numDependencies,
	const CUDA_KERNEL_NODE_PARAMS_v2 *nodeParams)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original = reinterpret_cast<cu_graph_add_kernel_node_v2_fn_t>(
		state->orig_cu_graph_add_kernel_node_v2.load(
			std::memory_order_acquire));
	if (!original)
		return CUDA_ERROR_UNKNOWN;
	if (impl == nullptr || !impl->is_enabled())
		return original(phGraphNode, hGraph, dependencies,
				numDependencies, nodeParams);
	CUDA_KERNEL_NODE_PARAMS_v2 patched_params;
	auto params_to_use = cuda_graph_maybe_patch_kernel_node_params_v2(
		*impl, nodeParams, patched_params);
	return original(phGraphNode, hGraph, dependencies, numDependencies,
			params_to_use);
}

extern "C" CUresult cuda_driver_function__cuGraphExecKernelNodeSetParams_v1(
	CUgraphExec hGraphExec, CUgraphNode hNode,
	const CUDA_KERNEL_NODE_PARAMS_v1 *nodeParams)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original =
		reinterpret_cast<cu_graph_exec_kernel_node_set_params_v1_fn_t>(
			state->orig_cu_graph_exec_kernel_node_set_params_v1.load(
				std::memory_order_acquire));
	if (!original)
		return CUDA_ERROR_UNKNOWN;
	if (impl == nullptr || !impl->is_enabled())
		return original(hGraphExec, hNode, nodeParams);
	CUDA_KERNEL_NODE_PARAMS_v1 patched_params;
	auto params_to_use = cuda_graph_maybe_patch_kernel_node_params_v1(
		*impl, nodeParams, patched_params);
	return original(hGraphExec, hNode, params_to_use);
}

extern "C" CUresult cuda_driver_function__cuGraphExecKernelNodeSetParams_v2(
	CUgraphExec hGraphExec, CUgraphNode hNode,
	const CUDA_KERNEL_NODE_PARAMS_v2 *nodeParams)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original =
		reinterpret_cast<cu_graph_exec_kernel_node_set_params_v2_fn_t>(
			state->orig_cu_graph_exec_kernel_node_set_params_v2.load(
				std::memory_order_acquire));
	if (!original)
		return CUDA_ERROR_UNKNOWN;
	if (impl == nullptr || !impl->is_enabled())
		return original(hGraphExec, hNode, nodeParams);
	CUDA_KERNEL_NODE_PARAMS_v2 patched_params;
	auto params_to_use = cuda_graph_maybe_patch_kernel_node_params_v2(
		*impl, nodeParams, patched_params);
	return original(hGraphExec, hNode, params_to_use);
}

extern "C" CUresult cuda_driver_function__cuGraphKernelNodeSetParams_v1(
	CUgraphNode hNode, const CUDA_KERNEL_NODE_PARAMS_v1 *nodeParams)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original =
		reinterpret_cast<cu_graph_kernel_node_set_params_v1_fn_t>(
			state->orig_cu_graph_kernel_node_set_params_v1.load(
				std::memory_order_acquire));
	if (!original)
		return CUDA_ERROR_UNKNOWN;
	if (impl == nullptr || !impl->is_enabled())
		return original(hNode, nodeParams);
	CUDA_KERNEL_NODE_PARAMS_v1 patched_params;
	auto params_to_use = cuda_graph_maybe_patch_kernel_node_params_v1(
		*impl, nodeParams, patched_params);
	return original(hNode, params_to_use);
}

extern "C" CUresult cuda_driver_function__cuGraphKernelNodeSetParams_v2(
	CUgraphNode hNode, const CUDA_KERNEL_NODE_PARAMS_v2 *nodeParams)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original =
		reinterpret_cast<cu_graph_kernel_node_set_params_v2_fn_t>(
			state->orig_cu_graph_kernel_node_set_params_v2.load(
				std::memory_order_acquire));
	if (!original)
		return CUDA_ERROR_UNKNOWN;
	if (impl == nullptr || !impl->is_enabled())
		return original(hNode, nodeParams);
	CUDA_KERNEL_NODE_PARAMS_v2 patched_params;
	auto params_to_use = cuda_graph_maybe_patch_kernel_node_params_v2(
		*impl, nodeParams, patched_params);
	return original(hNode, params_to_use);
}

static cudaError_t mirror_cuda_memcpy_from_symbol(
	nv_attach_impl *impl, bool async, void *dst, const void *symbol,
	size_t count, size_t offset, cudaMemcpyKind kind, cudaStream_t stream,
	cuda_memcpy_from_symbol_fn_t original_sync,
	cuda_memcpy_from_symbol_async_fn_t original_async)
{
	auto record_itr = impl->symbol_address_to_fatbin.find((void *)symbol);
	if (record_itr == impl->symbol_address_to_fatbin.end()) {
		impl->bootstrap_existing_fatbins_once();

		// Late attach fallback: resolve host symbol name and read from
		// a patched module global if present.
		if (auto name =
			    impl->resolve_host_function_symbol((void *)symbol);
		    name) {
			// Host stubs are name-mangled; also probe the demangled name.
			std::string demangled =
				boost::core::demangle(name->c_str());
			if (demangled.empty() || demangled == *name)
				demangled.clear();
			for (const auto &rec_uptr : impl->fatbin_records) {
				auto *rec = rec_uptr.get();
				if (rec == nullptr)
					continue;
				for (const auto &ptx : rec->ptxs) {
					CUdeviceptr dptr;
					size_t sz;
					auto err = cuModuleGetGlobal(
						&dptr, &sz, ptx->module_ptr,
						name->c_str());
					if (err != CUDA_SUCCESS && !demangled.empty()) {
						err = cuModuleGetGlobal(
							&dptr, &sz,
							ptx->module_ptr,
							demangled.c_str());
					}
					if (err != CUDA_SUCCESS)
						continue;
					if (offset >= sz) {
						SPDLOG_WARN(
							"mirror_cuda_memcpy_from_symbol: offset {} exceeds size {} for symbol {}",
							offset, sz,
							name->c_str());
						return cudaErrorUnknown;
					}
					size_t writable = sz - offset;
					size_t bytes_to_copy =
						std::min(count, writable);
					if (bytes_to_copy == 0)
						return cudaErrorUnknown;
					CUdeviceptr src = dptr + offset;
					CUstream cu_stream =
						reinterpret_cast<CUstream>(
							stream);
					CUresult status = CUDA_SUCCESS;

					auto copy_device_ptr =
						[](const void *ptr)
						-> CUdeviceptr {
						return static_cast<CUdeviceptr>(
							reinterpret_cast<
								uintptr_t>(
								ptr));
					};
					switch (kind) {
					case cudaMemcpyDeviceToHost:
					case cudaMemcpyDefault:
						status =
							async ? cuMemcpyDtoHAsync(
									dst,
									src,
									bytes_to_copy,
									cu_stream) :
								cuMemcpyDtoH(
									dst,
									src,
									bytes_to_copy);
						break;
					case cudaMemcpyDeviceToDevice:
						status =
							async ? cuMemcpyDtoDAsync(
									copy_device_ptr(
										dst),
									src,
									bytes_to_copy,
									cu_stream) :
								cuMemcpyDtoD(
									copy_device_ptr(
										dst),
									src,
									bytes_to_copy);
						break;
					default:
						return cudaErrorUnknown;
					}
					if (status != CUDA_SUCCESS)
						return cudaErrorUnknown;
					return cudaSuccess;
				}
			}
		}

		SPDLOG_DEBUG(
			"In mirror_cuda_memcpy_from_symbol: calling original cudaMemcpyFromSymbol");
		if (async) {
			if (!original_async) {
				return cudaErrorUnknown;
			}
			return original_async(dst, symbol, count, offset, kind,
					      stream);
		} else {
			if (!original_sync) {
				return cudaErrorUnknown;
			}
			return original_sync(dst, symbol, count, offset, kind);
		}
		return cudaErrorUnknown;
	}
	auto &record = *record_itr->second;
	auto var_itr = record.variable_addr_to_symbol.find((void *)symbol);
	if (var_itr == record.variable_addr_to_symbol.end()) {
		SPDLOG_DEBUG(
			"mirror_cuda_memcpy_from_symbol: no variable info for symbol pointer {:x}",
			(uintptr_t)symbol);
		return cudaErrorUnknown;
	}
	auto &var_info = var_itr->second;
	if (offset >= var_info.size) {
		SPDLOG_WARN(
			"mirror_cuda_memcpy_from_symbol: offset {} exceeds size {} for symbol {}",
			offset, var_info.size, var_info.symbol_name);
		return cudaErrorUnknown;
	}
	size_t writable = var_info.size - offset;
	size_t bytes_to_copy = std::min(count, writable);
	if (bytes_to_copy == 0)
		return cudaErrorUnknown;
	if (bytes_to_copy != count) {
		SPDLOG_WARN(
			"mirror_cuda_memcpy_from_symbol: truncating copy for symbol {} (requested={}, allowed={})",
			var_info.symbol_name, count, bytes_to_copy);
	}
	CUdeviceptr src = var_info.ptr + offset;
	CUstream cu_stream = reinterpret_cast<CUstream>(stream);
	CUresult status = CUDA_SUCCESS;

	auto copy_device_ptr = [](const void *ptr) -> CUdeviceptr {
		return static_cast<CUdeviceptr>(
			reinterpret_cast<uintptr_t>(ptr));
	};

	switch (kind) {
	case cudaMemcpyDeviceToHost:
	case cudaMemcpyDefault:
		status = async ? cuMemcpyDtoHAsync(dst, src, bytes_to_copy,
						   cu_stream) :
				 cuMemcpyDtoH(dst, src, bytes_to_copy);
		break;
	case cudaMemcpyDeviceToDevice:
		status = async ? cuMemcpyDtoDAsync(copy_device_ptr(dst), src,
						   bytes_to_copy, cu_stream) :
				 cuMemcpyDtoD(copy_device_ptr(dst), src,
					      bytes_to_copy);
		break;
	default:
		SPDLOG_DEBUG(
			"mirror_cuda_memcpy_from_symbol: unsupported memcpy kind {} for symbol {}",
			(int)kind, var_info.symbol_name);
		return cudaErrorUnknown;
	}
	if (status != CUDA_SUCCESS) {
		SPDLOG_WARN(
			"mirror_cuda_memcpy_from_symbol: failed to copy symbol {} (err={})",
			var_info.symbol_name, (int)status);
		return cudaErrorUnknown;
	}
	return cudaSuccess;
}

extern "C" CUresult cuda_driver_function__cuLibraryLoadData(
	CUlibrary *library, const void *code, CUjit_option *jitOptions,
	void **jitOptionsValues, unsigned int numJitOptions,
	CUlibraryOption *libraryOptions, void **libraryOptionValues,
	unsigned int numLibraryOptions)
{
	using load_fn_t = CUresult (*)(CUlibrary *, const void *,
				       CUjit_option *, void **, unsigned int,
				       CUlibraryOption *, void **, unsigned int);
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	void *original =
		state->orig_cu_library_load_data.load(std::memory_order_acquire);
	if (original == nullptr)
		return CUDA_ERROR_NOT_INITIALIZED;
	const auto load_original = [&]() {
		return reinterpret_cast<load_fn_t>(original)(
			library, code, jitOptions, jitOptionsValues,
			numJitOptions, libraryOptions, libraryOptionValues,
			numLibraryOptions);
	};
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	static thread_local bool inside = false;
	if (impl == nullptr || inside)
		return load_original();
	inside = true;
	CUresult result;
	try {
		result = impl->load_library_with_probes(
			original, library, code, jitOptions, jitOptionsValues,
			numJitOptions, libraryOptions, libraryOptionValues,
			numLibraryOptions);
	} catch (...) {
		// Nothing may unwind into cudart.
		result = load_original();
	}
	inside = false;
	return result;
}

extern "C" cudaError_t cuda_runtime_function__cudaMemcpyFromSymbol(
	void *dst, const void *symbol, size_t count, size_t offset = 0,
	cudaMemcpyKind kind = cudaMemcpyDeviceToHost)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original_sync = reinterpret_cast<cuda_memcpy_from_symbol_fn_t>(
		state->orig_cuda_memcpy_from_symbol.load(
			std::memory_order_acquire));
	auto original_async =
		reinterpret_cast<cuda_memcpy_from_symbol_async_fn_t>(
			state->orig_cuda_memcpy_from_symbol_async.load(
				std::memory_order_acquire));
	if (impl == nullptr || !impl->is_enabled() ||
	    !impl->late_path_active()) {
		if (!original_sync)
			return cudaErrorUnknown;
		return original_sync(dst, symbol, count, offset, kind);
	}
	SPDLOG_DEBUG(
		"call cudaMemcpyFromSymbol with args: {:x}, {:x}, {}, {}, {}",
		(uintptr_t)dst, (uintptr_t)symbol, count, offset, (int)kind);
	return mirror_cuda_memcpy_from_symbol(impl, false, dst, symbol, count,
					      offset, kind, 0, original_sync,
					      original_async);
}

extern "C" cudaError_t cuda_runtime_function__cudaMemcpyFromSymbolAsync(
	void *dst, const void *symbol, size_t count, size_t offset,
	cudaMemcpyKind kind, cudaStream_t stream = 0)
{
	auto gum_ctx = gum_interceptor_get_current_invocation();
	auto *state = (nv_attach_hook_state *)
		gum_invocation_context_get_replacement_data(gum_ctx);
	if (state == nullptr) {
		state = &nv_attach_get_hook_state();
	}
	auto *impl = state->active_impl.load(std::memory_order_acquire);
	auto original_sync = reinterpret_cast<cuda_memcpy_from_symbol_fn_t>(
		state->orig_cuda_memcpy_from_symbol.load(
			std::memory_order_acquire));
	auto original_async =
		reinterpret_cast<cuda_memcpy_from_symbol_async_fn_t>(
			state->orig_cuda_memcpy_from_symbol_async.load(
				std::memory_order_acquire));
	if (impl == nullptr || !impl->is_enabled() ||
	    !impl->late_path_active()) {
		if (!original_async)
			return cudaErrorUnknown;
		return original_async(dst, symbol, count, offset, kind, stream);
	}
	SPDLOG_DEBUG(
		"call cudaMemcpyFromSymbolAsync with args: {:x}, {:x}, {}, {}, {}, {:x}",
		(uintptr_t)dst, (uintptr_t)symbol, count, offset, (int)kind,
		(uintptr_t)stream);
	return mirror_cuda_memcpy_from_symbol(impl, true, dst, symbol, count,
					      offset, kind, stream,
					      original_sync, original_async);
}
