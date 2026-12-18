#include "nv_attach_impl.hpp"
#include "bpftime_ratelimited_log.hpp"
#include "cuda_runtime_api.h"
#include "driver_types.h"
#include "ebpf_inst.h"
#include "frida-gum.h"

#include "nvPTXCompiler.h"
#include "nv_attach_private_data.hpp"
#include "nv_attach_utils.hpp"
#include "probed_launch_activity.hpp"
#include "ptx_compiler/ptx_compiler.hpp"
#include "nv_elf_introspect.hpp"
// #include "spdlog/common.h"
#include "spdlog/spdlog.h"
#include <asm/unistd.h> // For architecture-specific syscall numbers
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <boost/process.hpp>
#include <boost/process/detail/child_decl.hpp>
#include <boost/process/env.hpp>
#include <boost/process/io.hpp>
#include <boost/process/pipe.hpp>
#include <boost/core/demangle.hpp>
#include <boost/process/start_dir.hpp>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <cassert>
#include <cstdint>
#include <cuda.h>
#include <cuda_runtime.h>
#include <dlfcn.h>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <regex>
#include "nv_thread_local_routing.hpp"
#include <sstream>
#include <stdexcept>
#include <string>
#include <fcntl.h>
#include <sys/ptrace.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <sys/uio.h>
#if __linux__
#include <spawn.h>
#endif
#include <link.h>
#include <tuple>
#include <unistd.h>
#include <variant>
#include <vector>
#include <atomic>
#include <optional>
#include <thread>
#include "ptxpass/core.hpp"
#include "ptx_pass_config.h"

#if __linux__
extern "C" char **environ;
#endif

using namespace bpftime;
using namespace attach;

namespace bpftime::attach
{
namespace
{
struct nv_attach_hook_state_holder {
	std::once_flag init_once;
	std::mutex mutex;
	std::optional<nv_attach_hook_state> state;
};

static nv_attach_hook_state_holder g_nv_attach_hook_state_holder{};
} // namespace

nv_attach_hook_state &nv_attach_get_hook_state()
{
	std::call_once(g_nv_attach_hook_state_holder.init_once, []() {
		std::lock_guard<std::mutex> guard(
			g_nv_attach_hook_state_holder.mutex);
		g_nv_attach_hook_state_holder.state.emplace();
	});
	return *g_nv_attach_hook_state_holder.state;
}

void nv_attach_set_active_impl(nv_attach_impl *impl)
{
	auto &state = nv_attach_get_hook_state();
	state.active_impl.store(impl, std::memory_order_release);
}

nv_attach_impl *nv_attach_get_active_impl()
{
	auto &state = nv_attach_get_hook_state();
	return state.active_impl.load(std::memory_order_acquire);
}
} // namespace bpftime::attach

static std::vector<std::filesystem::path> split_by_colon(const std::string &str)
{
	std::vector<std::filesystem::path> result;
	std::string_view sv(str);
	size_t pos = 0;
	while (pos <= sv.size()) {
		size_t end = sv.find(':', pos);
		if (end == std::string_view::npos)
			end = sv.size();
		auto item = sv.substr(pos, end - pos);
		if (!item.empty())
			result.emplace_back(std::string(item));
		pos = end + 1;
	}
	return result;
}
#define CUDA_DRIVER_CHECK_NO_EXCEPTION(expr, message)                          \
	do {                                                                   \
		if (auto err = expr; err != CUDA_SUCCESS) {                    \
			SPDLOG_ERROR("{}: {}", message, (int)err);             \
		}                                                              \
	} while (false)

extern GType cuda_runtime_function_hooker_get_type();

int nv_attach_impl::detach_by_id(int id)
{
	bool last = false;
	{
		std::lock_guard<std::mutex> load_guard(load_substitution_mutex);
		auto itr = hook_entries.find(id);
		if (itr == hook_entries.end()) {
			SPDLOG_WARN("nv_attach_impl: detach unknown id {}", id);
			return -ENOENT;
		}
		hook_entries.erase(itr);
		last = hook_entries.empty();
		if (last && substitutes_at_load() &&
		    !late_path_allowed.load(std::memory_order_acquire)) {
			// Without this nothing said a probe never ran.
			for (const auto &kernel : probe_kernels)
				if (!matched_probe_kernels.count(kernel))
					SPDLOG_WARN(
						"nv_attach_impl: the probe on {} never ran: no module with that kernel was loaded while it was attached",
						kernel);
		}
		if (last) {
			probe_kernels.clear();
			matched_probe_kernels.clear();
		}
	}
	if (last) {
		SPDLOG_INFO(
			"nv_attach_impl: last entry detached; disabling CUDA launch replacement");
		enabled.store(false, std::memory_order_release);
		turn_off_substituted_probes();
		// Wait for in-flight patched kernels to complete before the
		// loader exits and tears down CUDA IPC buffers.
		wait_for_patched_launch_events(std::chrono::seconds(2));
		clear_patched_state_for_next_session();
		reset_late_bootstrap_state_for_next_attach();
	} else {
		SPDLOG_INFO("nv_attach_impl: detached id {}", id);
	}
	return 0;
}

int nv_attach_impl::create_attach_with_ebpf_callback(
	ebpf_run_callback &&cb, const attach_private_data &private_data,
	int attach_type)
{
	auto data = dynamic_cast<const nv_attach_private_data &>(private_data);

	// Safely access the variant
	if (!std::holds_alternative<std::string>(data.code_addr_or_func_name)) {
		SPDLOG_ERROR(
			"code_addr_or_func_name does not hold a string value");
		return -1;
	}
	const auto &func_name =
		std::get<std::string>(data.code_addr_or_func_name);
	std::string attach_point_name;
	if (attach_type == ATTACH_CUDA_PROBE) {
		attach_point_name = "kprobe/" + func_name;
	} else if (attach_type == ATTACH_CUDA_RETPROBE) {
		attach_point_name = "kretprobe/" + func_name;
	} else {
		attach_point_name = func_name;
	}
	struct pass_cfg_with_exec_path *matched = nullptr;
	for (const auto &pd : this->pass_configurations) {
		if (pd->pass_config.attach_type != attach_type)
			continue;
		ptxpass::AttachPointMatcher matcher(
			pd->pass_config.attach_points);

		if (matcher.matches(attach_point_name)) {
			matched = pd.get();
			break; // pass_definitions is sorted deterministically
			       // by executable
		}
	}
	if (matched) {
		enabled.store(true, std::memory_order_release);
		auto id = this->allocate_id();
		nv_attach_entry entry;
		entry.instuctions = data.instructions;
		entry.kernels = data.func_names;
		entry.program_name = data.program_name;
		entry.config = matched;

		// hook_entries, map_basic_info and shared_mem_ptr are read by
		// the cuLibraryLoadData hook on application threads. Lock order:
		// late_bootstrap_mutex before load_substitution_mutex; never the
		// reverse.
		std::unique_lock<std::mutex> load_guard(load_substitution_mutex);
		for (const auto &kernel : entry.kernels)
			probe_kernels.insert(kernel);
		hook_entries[id] = std::move(entry);
		this->map_basic_info = data.map_basic_info;
		if (data.devhash_live_header)
			this->devhash_live_header = data.devhash_live_header;
		if (data.rec_wait_ctl)
			this->rec_wait_ctl = data.rec_wait_ctl;
		if (data.comm_shared_mem == 0) {
			SPDLOG_ERROR(
				"comm_shared_mem is null when creating CUDA attach for {}",
				func_name);
			return -1;
		}
		if (this->shared_mem_ptr != data.comm_shared_mem) {
			this->shared_mem_ptr = data.comm_shared_mem;
			SPDLOG_INFO("Cached shared_mem_ptr at {:x}",
				    (uintptr_t)this->shared_mem_ptr);
		}
		SPDLOG_INFO("Recorded pass {} for func {}",
			    matched->executable_path.c_str(), func_name);
		const bool loaded_already = library_loaded_through_hook.load(
			std::memory_order_acquire);
		load_guard.unlock();
		// Late bootstrap may have already patched/loaded modules for earlier
		// hooks (e.g. kprobe). If a new hook is added afterwards (e.g.
		// kretprobe), we must rerun bootstrap so the new pass is applied to
		// existing fatbins as well.
		if (late_bootstrap_done.load(std::memory_order_acquire)) {
			SPDLOG_INFO(
				"nv_attach_impl: new hook added after bootstrap; rerunning late bootstrap");
			// Drop the previous bootstrap's module set so the rerun doesn't
			// leave two sets with split device-global addresses
			// (upstream #709). It takes late_bootstrap_mutex and
			// load_substitution_mutex: after load_guard is released.
			clear_patched_state_for_next_session();
			reset_late_bootstrap_state_for_next_attach();
		}
		if (substitutes_at_load() && !loaded_already) {
			SPDLOG_INFO(
				"nv_attach_impl: {} will be patched when cudart loads its module",
				func_name);
			return id;
		}
		if (substitutes_at_load()) {
			SPDLOG_WARN(
				"nv_attach_impl: modules were loaded before the probe on {}; patching loaded modules the late way (patched copies, launches redirected by kernel name)",
				func_name);
			late_path_allowed.store(true, std::memory_order_release);
		}
		start_late_bootstrap_async();
		return id;
	}
	// No matched definition: do not create generic entry; require explicit
	// pass definition to avoid ambiguous instrumentation.
	SPDLOG_WARN(
		"No pass definition matched for function {}, attach_type {}. Skipping.",
		attach_point_name, attach_type);
	return -1;
}

extern "C" {
cudaError_t cuda_runtime_function__cudaLaunchKernel(const void *func,
						    dim3 gridDim, dim3 blockDim,
						    void **args,
						    size_t sharedMem,
						    cudaStream_t stream);
cudaError_t cuda_runtime_function__cudaLaunchKernel_ptsz(
	const void *func, dim3 gridDim, dim3 blockDim, void **args,
	size_t sharedMem, cudaStream_t stream);
CUresult cuda_driver_function__cuLaunchKernel(
	CUfunction f, unsigned int gridDimX, unsigned int gridDimY,
	unsigned int gridDimZ, unsigned int blockDimX, unsigned int blockDimY,
	unsigned int blockDimZ, unsigned int sharedMemBytes, CUstream hStream,
	void **kernelParams, void **extra);
CUresult cuda_driver_function__cuGraphAddKernelNode_v1(
	CUgraphNode *phGraphNode, CUgraph hGraph,
	const CUgraphNode *dependencies, size_t numDependencies,
	const CUDA_KERNEL_NODE_PARAMS_v1 *nodeParams);
CUresult cuda_driver_function__cuGraphAddKernelNode_v2(
	CUgraphNode *phGraphNode, CUgraph hGraph,
	const CUgraphNode *dependencies, size_t numDependencies,
	const CUDA_KERNEL_NODE_PARAMS_v2 *nodeParams);
CUresult cuda_driver_function__cuGraphExecKernelNodeSetParams_v1(
	CUgraphExec hGraphExec, CUgraphNode hNode,
	const CUDA_KERNEL_NODE_PARAMS_v1 *nodeParams);
CUresult cuda_driver_function__cuGraphExecKernelNodeSetParams_v2(
	CUgraphExec hGraphExec, CUgraphNode hNode,
	const CUDA_KERNEL_NODE_PARAMS_v2 *nodeParams);
CUresult cuda_driver_function__cuGraphKernelNodeSetParams_v1(
	CUgraphNode hNode, const CUDA_KERNEL_NODE_PARAMS_v1 *nodeParams);
CUresult cuda_driver_function__cuGraphKernelNodeSetParams_v2(
	CUgraphNode hNode, const CUDA_KERNEL_NODE_PARAMS_v2 *nodeParams);
cudaError_t cuda_runtime_function__cudaMemcpyFromSymbol(
	void *dst, const void *symbol, size_t count, size_t offset = 0,
	cudaMemcpyKind kind = cudaMemcpyDeviceToHost);
cudaError_t cuda_runtime_function__cudaMemcpyFromSymbolAsync(
	void *dst, const void *symbol, size_t count, size_t offset,
	cudaMemcpyKind kind, cudaStream_t stream = 0);
CUresult cuda_driver_function__cuLibraryLoadData(
	CUlibrary *library, const void *code, CUjit_option *jitOptions,
	void **jitOptionsValues, unsigned int numJitOptions,
	CUlibraryOption *libraryOptions, void **libraryOptionValues,
	unsigned int numLibraryOptions);
CUresult cuda_driver_function__cuStreamSynchronize(CUstream s);
CUresult cuda_driver_function__cuStreamSynchronize_ptsz(CUstream s);
CUresult cuda_driver_function__cuCtxSynchronize();
CUresult cuda_driver_function__cuCtxSynchronize_v2(CUcontext c);
CUresult cuda_driver_function__cuEventSynchronize(CUevent e);
}

nv_attach_impl::nv_attach_impl(bool substitute_at_load)
{
	SPDLOG_INFO("Starting nv_attach_impl");
	{
		bool substitute = substitute_at_load;
		if (const char *p = getenv("BPFTIME_CUDA_LOAD_SUBSTITUTION");
		    p && strcmp(p, "0") == 0)
			substitute = false;
		// Before any hook is installed: the hooks read it.
		load_substitution.store(substitute, std::memory_order_release);
		SPDLOG_INFO(
			"nv_attach_impl: {}",
			substitute ?
				"patching fatbins as cudart loads them" :
				"late attach: patched copies of loaded fatbins, launches redirected by kernel name");
	}
	// Ensure CUDA driver library is loaded before we attempt to hook driver
	// APIs such as cuGraph*.
	{
		void *handle = dlopen("libcuda.so.1", RTLD_NOW | RTLD_GLOBAL);
		if (handle == nullptr) {
			SPDLOG_DEBUG("dlopen(libcuda.so.1) failed: {}",
				     dlerror());
		}
	}
	this->module_pool = std::make_shared<
		std::map<std::string, std::shared_ptr<ptx_in_module>>>();
	this->ptx_pool =
		std::make_shared<std::map<std::string, std::vector<uint8_t>>>();

	this->shared_mem_ptr = 0;
	gum_init_embedded();
	auto interceptor = gum_interceptor_obtain();
	if (interceptor == nullptr) {
		SPDLOG_ERROR("Failed to obtain Frida interceptor");
		throw std::runtime_error(
			"Failed to initialize Frida interceptor");
	}
	auto listener =
		g_object_new(cuda_runtime_function_hooker_get_type(), nullptr);
	if (listener == nullptr) {
		SPDLOG_ERROR("Failed to create Frida listener");
		throw std::runtime_error("Failed to initialize Frida listener");
	}
	this->frida_interceptor = interceptor;
	this->frida_listener = listener;

	auto &hook_state = nv_attach_get_hook_state();
	hook_state.replacements_installed.store(false,
						std::memory_order_release);

	bool transaction_open = false;
	try {
	gum_interceptor_begin_transaction(interceptor);
	transaction_open = true;

	auto register_hook = [&](AttachedToFunction func, void *addr) {
		if (addr == nullptr) {
			SPDLOG_WARN(
				"Skipping hook registration for function {} - symbol not found",
				(int)func);
			return;
		}
		auto ctx = std::make_unique<CUDARuntimeFunctionHookerContext>();
		ctx->to_function = func;
		ctx->impl = this;
		auto ctx_ptr = ctx.get();
		this->hooker_contexts.push_back(std::move(ctx));
		if (auto result = gum_interceptor_attach(
			    interceptor, (gpointer)addr,
			    (GumInvocationListener *)listener, ctx_ptr);
		    result != GUM_ATTACH_OK) {
			SPDLOG_ERROR(
				"Unable to attach to CUDA functions: func={}, err={}",
				(int)func, (int)result);
			throw std::runtime_error(
				"Failed to attach to CUDA function");
		}
	};
	auto replace_hook_once = [&](const char *symbol_name,
				     gpointer replacement,
				     std::atomic<void *> &original_slot) {
		void *addr = GSIZE_TO_POINTER(
			gum_module_find_export_by_name(nullptr, symbol_name));
		if (addr == nullptr) {
			SPDLOG_DEBUG(
				"Skipping replace hook for {} - symbol not found",
				symbol_name);
			return;
		}
		if (original_slot.load(std::memory_order_acquire) != nullptr) {
			return;
		}
		gpointer original_tmp = nullptr;
		auto err = gum_interceptor_replace(interceptor, addr,
						   replacement, &hook_state,
						   (gpointer *)&original_tmp);
		if (err == GUM_REPLACE_OK) {
			original_slot.store(original_tmp,
					    std::memory_order_release);
			return;
		}
		SPDLOG_ERROR("Unable to replace {}: {}", symbol_name, (int)err);
	};

	{
		void *register_fatbin_addr =
			dlsym(RTLD_NEXT, "__cudaRegisterFatBinary");
		register_hook(AttachedToFunction::RegisterFatbin,
			      register_fatbin_addr);
	}
	{
		void *register_function_addr =
			GSIZE_TO_POINTER(gum_module_find_export_by_name(
				nullptr, "__cudaRegisterFunction"));
		register_hook(AttachedToFunction::RegisterFunction,
			      register_function_addr);
	}
	{
		void *register_variable_addr =
			GSIZE_TO_POINTER(gum_module_find_export_by_name(
				nullptr, "__cudaRegisterVar"));
		register_hook(AttachedToFunction::RegisterVariable,
			      register_variable_addr);
	}
	{
		void *register_fatbin_end_addr =
			GSIZE_TO_POINTER(gum_module_find_export_by_name(
				nullptr, "__cudaRegisterFatBinaryEnd"));
		register_hook(AttachedToFunction::RegisterFatbinEnd,
			      register_fatbin_end_addr);
	}

	{
		void *cuda_memcpy_to_symbol_addr =
			GSIZE_TO_POINTER(gum_module_find_export_by_name(
				nullptr, "cudaMemcpyToSymbol"));
		register_hook(AttachedToFunction::CudaMemcpyToSymbol,
			      cuda_memcpy_to_symbol_addr);
	}
	{
		void *cuda_memcpy_to_symbol_async_addr =
			GSIZE_TO_POINTER(gum_module_find_export_by_name(
				nullptr, "cudaMemcpyToSymbolAsync"));
		register_hook(AttachedToFunction::CudaMemcpyToSymbolAsync,
			      cuda_memcpy_to_symbol_async_addr);
	}
	replace_hook_once("cudaLaunchKernel",
			  (gpointer)&cuda_runtime_function__cudaLaunchKernel,
			  hook_state.orig_cuda_launch_kernel);
	replace_hook_once(
		"cudaLaunchKernel_ptsz",
		(gpointer)&cuda_runtime_function__cudaLaunchKernel_ptsz,
		hook_state.orig_cuda_launch_kernel_ptsz);
	replace_hook_once("cuLaunchKernel",
			  (gpointer)&cuda_driver_function__cuLaunchKernel,
			  hook_state.orig_cu_launch_kernel);
	replace_hook_once(
		"cuGraphAddKernelNode",
		(gpointer)&cuda_driver_function__cuGraphAddKernelNode_v1,
		hook_state.orig_cu_graph_add_kernel_node_v1);
	replace_hook_once(
		"cuGraphAddKernelNode_v2",
		(gpointer)&cuda_driver_function__cuGraphAddKernelNode_v2,
		hook_state.orig_cu_graph_add_kernel_node_v2);
	replace_hook_once(
		"cuGraphExecKernelNodeSetParams",
		(gpointer)&cuda_driver_function__cuGraphExecKernelNodeSetParams_v1,
		hook_state.orig_cu_graph_exec_kernel_node_set_params_v1);
	replace_hook_once(
		"cuGraphExecKernelNodeSetParams_v2",
		(gpointer)&cuda_driver_function__cuGraphExecKernelNodeSetParams_v2,
		hook_state.orig_cu_graph_exec_kernel_node_set_params_v2);
	replace_hook_once(
		"cuGraphKernelNodeSetParams",
		(gpointer)&cuda_driver_function__cuGraphKernelNodeSetParams_v1,
		hook_state.orig_cu_graph_kernel_node_set_params_v1);
	replace_hook_once(
		"cuGraphKernelNodeSetParams_v2",
		(gpointer)&cuda_driver_function__cuGraphKernelNodeSetParams_v2,
		hook_state.orig_cu_graph_kernel_node_set_params_v2);
	replace_hook_once(
		"cudaMemcpyFromSymbol",
		(gpointer)&cuda_runtime_function__cudaMemcpyFromSymbol,
		hook_state.orig_cuda_memcpy_from_symbol);
	replace_hook_once(
		"cudaMemcpyFromSymbolAsync",
		(gpointer)&cuda_runtime_function__cudaMemcpyFromSymbolAsync,
		hook_state.orig_cuda_memcpy_from_symbol_async);
	// The driver's: reached from static cudart as well (it finds driver
	// functions with cuGetProcAddress, past any symbol interposition).
	replace_hook_once("cuLibraryLoadData",
			  (gpointer)&cuda_driver_function__cuLibraryLoadData,
			  hook_state.orig_cu_library_load_data);
	// the application's synchronizations, for the GPU map delivery
	replace_hook_once("cuStreamSynchronize",
			  (gpointer)&cuda_driver_function__cuStreamSynchronize,
			  hook_state.orig_cu_stream_synchronize);
	replace_hook_once(
		"cuStreamSynchronize_ptsz",
		(gpointer)&cuda_driver_function__cuStreamSynchronize_ptsz,
		hook_state.orig_cu_stream_synchronize_ptsz);
	replace_hook_once("cuCtxSynchronize",
			  (gpointer)&cuda_driver_function__cuCtxSynchronize,
			  hook_state.orig_cu_ctx_synchronize);
	replace_hook_once("cuCtxSynchronize_v2",
			  (gpointer)&cuda_driver_function__cuCtxSynchronize_v2,
			  hook_state.orig_cu_ctx_synchronize_v2);
	replace_hook_once("cuEventSynchronize",
			  (gpointer)&cuda_driver_function__cuEventSynchronize,
			  hook_state.orig_cu_event_synchronize);
	// the blocking copies and frees: a pre-wait first (gpu/pw-20261218)
	{
		size_t n = 0;
		const nv_prewait_hook *hooks = nv_attach_prewait_hooks(&n);
		for (size_t i = 0; i < n; i++)
			replace_hook_once(hooks[i].symbol,
					  (gpointer)hooks[i].replacement,
					  hook_state.orig_prewait[i]);
	}
	gum_interceptor_end_transaction(interceptor);
	transaction_open = false;

	this->original_cuda_launch_kernel =
		hook_state.orig_cuda_launch_kernel.load(
			std::memory_order_acquire);
	this->original_cuda_launch_kernel_ptsz =
		hook_state.orig_cuda_launch_kernel_ptsz.load(
			std::memory_order_acquire);
	this->original_cu_launch_kernel =
		hook_state.orig_cu_launch_kernel.load(
			std::memory_order_acquire);
	this->original_cu_graph_add_kernel_node_v1 =
		hook_state.orig_cu_graph_add_kernel_node_v1.load(
			std::memory_order_acquire);
	this->original_cu_graph_add_kernel_node_v2 =
		hook_state.orig_cu_graph_add_kernel_node_v2.load(
			std::memory_order_acquire);
	this->original_cu_graph_exec_kernel_node_set_params_v1 =
		hook_state.orig_cu_graph_exec_kernel_node_set_params_v1.load(
			std::memory_order_acquire);
	this->original_cu_graph_exec_kernel_node_set_params_v2 =
		hook_state.orig_cu_graph_exec_kernel_node_set_params_v2.load(
			std::memory_order_acquire);
	this->original_cu_graph_kernel_node_set_params_v1 =
		hook_state.orig_cu_graph_kernel_node_set_params_v1.load(
			std::memory_order_acquire);
	this->original_cu_graph_kernel_node_set_params_v2 =
		hook_state.orig_cu_graph_kernel_node_set_params_v2.load(
			std::memory_order_acquire);
	this->original_cuda_memcpy_from_symbol =
		hook_state.orig_cuda_memcpy_from_symbol.load(
			std::memory_order_acquire);
	this->original_cuda_memcpy_from_symbol_async =
		hook_state.orig_cuda_memcpy_from_symbol_async.load(
			std::memory_order_acquire);

	hook_state.replacements_installed.store(true,
						std::memory_order_release);

	static const char *ptx_pass_libraries = DEFAULT_PTX_PASS_EXECUTABLE;
	std::vector<std::filesystem::path> pass_libraries;
	{
		const char *provided_libraries =
			getenv("BPFTIME_PTXPASS_LIBRARIES");
		if (provided_libraries && strlen(provided_libraries) > 0) {
			ptx_pass_libraries = provided_libraries;
			SPDLOG_INFO(
				"Parsing user provided (by BPFTIME_PTXPASS_LIBRARIES) libraries: {}",
				provided_libraries);
		} else {
			SPDLOG_INFO("Parsing bundled libraries: {}",
				    ptx_pass_libraries);
		}
	}
	auto paths = split_by_colon(ptx_pass_libraries);
	for (const auto &path : paths) {
		SPDLOG_INFO("Found path: {}, executing..", path.c_str());
		void *handle = dlmopen(LM_ID_NEWLM, path.c_str(),
				       RTLD_NOW | RTLD_LOCAL);
		if (!handle) {
			SPDLOG_ERROR(
				"Unable to load dynamic library of pass {}: {}",
				path.c_str(), dlerror());
			continue;
		}
		auto print_config =
			(print_config_fn)dlsym(handle, "print_config");
		if (!print_config) {
			SPDLOG_ERROR("Symbol print_config not found in {}",
				     path.c_str());
			continue;
		}
		auto process_input =
			(process_input_fn)dlsym(handle, "process_input");
		if (!process_input) {
			SPDLOG_ERROR("Symbol process_input not found in {}",
				     path.c_str());
			continue;
		}
		ptxpass::pass_config::PassConfig config;
		std::vector<char> buf(10 << 20);
		print_config(buf.size(), buf.data());

		auto json = nlohmann::json::parse(buf.data());
		ptxpass::pass_config::from_json(json, config);
		SPDLOG_INFO("Retrived config of {}", path.c_str());
		SPDLOG_DEBUG("Config {}", json.dump(4));
		this->pass_configurations.emplace_back(
			std::make_unique<pass_cfg_with_exec_path>(
				path, config, print_config, process_input,
				handle));
	}
	{
		const char *provided_compiler_lib =
			getenv("BPFTIME_PTX_COMPILER_LIB");
		const char *compiler_lib =
			(provided_compiler_lib &&
			 strlen(provided_compiler_lib) > 0)
				? provided_compiler_lib
				: DEFAULT_PTX_COMPILER_SHARED_LIB;
		if (provided_compiler_lib &&
		    strlen(provided_compiler_lib) > 0) {
			SPDLOG_INFO(
				"Using user provided (by BPFTIME_PTX_COMPILER_LIB) PTX compiler library: {}",
				compiler_lib);
		}
		auto compiler = load_nv_attach_impl_ptx_compiler(
			compiler_lib, this->ptx_compiler_dl_handle);
		if (!compiler)
			throw std::runtime_error("Unable to load PTX compiler");
		this->ptx_compiler = *compiler;
		this->ptx_compiler_library = compiler_lib;
	}
	nv_attach_set_active_impl(this);
	} catch (...) {
		// Initialization may fail after hooks were committed. Detach the
		// listener before constructor unwinding destroys its contexts.
		enabled.store(false, std::memory_order_release);
		try {
			if (transaction_open)
				gum_interceptor_end_transaction(interceptor);
			gum_interceptor_begin_transaction(interceptor);
			gum_interceptor_detach(
				interceptor, (GumInvocationListener *)listener);
			gum_interceptor_end_transaction(interceptor);
		} catch (...) {
		}
		g_object_unref(listener);
		frida_listener = nullptr;
		throw;
	}
}

nv_attach_impl::~nv_attach_impl()
{
	if (nv_attach_get_active_impl() == this)
		nv_attach_set_active_impl(nullptr);

	if (frida_interceptor != nullptr) {
		auto interceptor = (GumInterceptor *)frida_interceptor;
		gum_interceptor_begin_transaction(interceptor);

		if (frida_listener != nullptr) {
			gum_interceptor_detach(
				interceptor,
				(GumInvocationListener *)frida_listener);
		}

		gum_interceptor_end_transaction(interceptor);
	}

	if (frida_listener) {
		g_object_unref(frida_listener);
		frida_listener = nullptr;
	}
	if (ptx_compiler_dl_handle) {
		dlclose(ptx_compiler_dl_handle);
	}
}

void nv_attach_impl::record_patched_kernel_function(
	const std::string &kernel_name, CUfunction function)
{
	if (kernel_name.empty() || function == nullptr)
		return;
	std::lock_guard<std::mutex> guard(cuda_symbol_map_mutex);
	auto itr = patched_kernel_by_name.find(kernel_name);
	if (itr == patched_kernel_by_name.end()) {
		patched_kernel_by_name.emplace(kernel_name, function);
		return;
	}
	if (itr->second != function)
		itr->second = function;
}

std::optional<CUfunction> nv_attach_impl::find_patched_kernel_function(
	const std::string &kernel_name) const
{
	if (kernel_name.empty())
		return std::nullopt;
	std::lock_guard<std::mutex> guard(cuda_symbol_map_mutex);
	auto itr = patched_kernel_by_name.find(kernel_name);
	if (itr == patched_kernel_by_name.end())
		return std::nullopt;
	return itr->second;
}

void nv_attach_impl::record_original_cufunction_name(
	CUfunction function, const std::string &kernel_name)
{
	if (function == nullptr || kernel_name.empty())
		return;
	std::lock_guard<std::mutex> guard(cuda_symbol_map_mutex);
	auto itr = kernel_name_by_cufunction.find(function);
	if (itr == kernel_name_by_cufunction.end()) {
		kernel_name_by_cufunction.emplace(function, kernel_name);
		return;
	}
	if (itr->second != kernel_name)
		itr->second = kernel_name;
}

std::optional<std::string>
nv_attach_impl::find_original_kernel_name(CUfunction function) const
{
	if (function == nullptr)
		return std::nullopt;
	std::lock_guard<std::mutex> guard(cuda_symbol_map_mutex);
	auto itr = kernel_name_by_cufunction.find(function);
	if (itr == kernel_name_by_cufunction.end())
		return std::nullopt;
	return itr->second;
}

std::map<std::string, std::string>
nv_attach_impl::extract_ptxs(std::vector<uint8_t> &&data_vec)
{
	std::map<std::string, std::string> all_ptx;

	// Dynamic attach path: prefer externally extracted PTX files to avoid
	// spawning processes (cuobjdump) inside an already-CUDA-initialized
	// target, which is fragile and can crash.
	if (const char *dir = getenv("BPFTIME_CUDA_LATE_PTX_DIR");
	    dir && dir[0] != '\0') {
		std::error_code ec;
		std::filesystem::path p(dir);
		if (std::filesystem::exists(p, ec) &&
		    std::filesystem::is_directory(p, ec)) {
			for (const auto &entry :
			     std::filesystem::directory_iterator(p, ec)) {
				if (ec)
					break;
				if (!entry.is_regular_file())
					continue;
				if (!entry.path().string().ends_with(".ptx"))
					continue;
				std::ifstream ifs(entry.path());
				if (!ifs.is_open())
					continue;
				std::stringstream buffer;
				buffer << ifs.rdbuf();
				all_ptx[entry.path().filename()] = buffer.str();
			}
			SPDLOG_INFO(
				"Using externally extracted PTX dir {} ({} file(s))",
				p.c_str(), all_ptx.size());
			return all_ptx;
		}
		SPDLOG_WARN(
			"BPFTIME_CUDA_LATE_PTX_DIR={} is not a directory; falling back to cuobjdump",
			dir);
	}

	if (const char *dis = getenv("BPFTIME_CUDA_DISABLE_CUOBJDUMP");
	    dis && dis[0] == '1') {
		SPDLOG_WARN(
			"Skipping cuobjdump-based PTX extraction because BPFTIME_CUDA_DISABLE_CUOBJDUMP=1");
		return all_ptx;
	}

	char tmp_dir[] = "/tmp/bpftime-fatbin-work.XXXXXX";
	if (mkdtemp(tmp_dir) == nullptr) {
		SPDLOG_ERROR("mkdtemp failed for {}: {}", tmp_dir,
			     strerror(errno));
		return all_ptx;
	}
	auto working_dir = std::filesystem::path(tmp_dir);
	auto fatbin_path = working_dir / "temp.fatbin";
	{
		std::ofstream ofs(fatbin_path, std::ios::binary);
		ofs.write((const char *)data_vec.data(), data_vec.size());
		SPDLOG_INFO("Temporary fatbin written to {}",
			    fatbin_path.c_str());
	}
	SPDLOG_INFO("Extracting PTX in the fatbin...");

	const auto find_cuobjdump = []() -> std::string {
		const auto exists = [](const std::filesystem::path &p) -> bool {
			std::error_code ec;
			return std::filesystem::exists(p, ec);
		};

		// Allow overriding with either an absolute path or a
		// PATH-resolved tool name.
		if (const char *p = getenv("BPFTIME_CUOBJDUMP");
		    p && p[0] != '\0') {
			std::string s(p);
			if (s.find('/') == std::string::npos)
				return s;
			if (exists(s))
				return s;
		}

		const auto try_root =
			[&](const char *env) -> std::optional<std::string> {
			if (const char *p = getenv(env); p && p[0] != '\0') {
				auto cand = std::filesystem::path(p) / "bin" /
					    "cuobjdump";
				if (exists(cand))
					return cand.string();
			}
			return std::nullopt;
		};
		for (const char *env :
		     { "BPFTIME_CUDA_ROOT", "CUDA_HOME", "CUDA_PATH",
		       "LLVMBPF_CUDA_PATH", "CUDAToolkit_ROOT" }) {
			if (auto p = try_root(env))
				return *p;
		}

#if __linux__
		// If CUDA is installed under /usr/local/cuda-* (common on dev
		// machines), auto-detect it without hardcoding a specific
		// version.
		{
			std::error_code ec;
			const std::filesystem::path usr_local("/usr/local");
			for (const auto &entry :
			     std::filesystem::directory_iterator(usr_local,
								 ec)) {
				if (ec)
					break;
				if (!entry.is_directory())
					continue;
				auto name = entry.path().filename().string();
				if (name != "cuda" &&
				    !name.starts_with("cuda-"))
					continue;
				auto cand = entry.path() / "bin" / "cuobjdump";
				if (exists(cand))
					return cand.string();
			}
		}
#endif

		return "cuobjdump";
	};

	const auto cuobjdump = find_cuobjdump();
	SPDLOG_INFO("Calling cuobjdump: {} --extract-ptx all {}",
		    cuobjdump.c_str(), fatbin_path.c_str());

#if __linux__
	// Avoid fork() after CUDA initialization. Use posix_spawn instead of
	// boost::process (fork), otherwise the injected process may crash.
	{
		const auto sh_quote = [](const std::string &s) -> std::string {
			// Wrap in single quotes and escape embedded single
			// quotes: abc'd -> 'abc'"'"'d'
			std::string out;
			out.reserve(s.size() + 8);
			out.push_back('\'');
			for (char c : s) {
				if (c == '\'')
					out += "'\"'\"'";
				else
					out.push_back(c);
			}
			out.push_back('\'');
			return out;
		};

		// Run via /bin/sh -c "cd <tmp_dir> && <cuobjdump> --extract-ptx
		// all temp.fatbin" This avoids
		// posix_spawn_file_actions_addchdir_np (non-portable).
		std::string cmd;
		cmd.reserve(256);
		cmd += "cd -- ";
		cmd += sh_quote(std::string(tmp_dir));
		cmd += " && ";
		cmd += sh_quote(cuobjdump);
		cmd += " --extract-ptx all temp.fatbin";

		std::vector<std::string> arg_strs;
		arg_strs.emplace_back("sh");
		arg_strs.emplace_back("-c");
		arg_strs.emplace_back(std::move(cmd));
		std::vector<char *> argv;
		argv.reserve(arg_strs.size() + 1);
		for (auto &s : arg_strs)
			argv.push_back(s.data());
		argv.push_back(nullptr);

		std::vector<std::string> env_strs;
		for (char **p = ::environ; p && *p; ++p) {
			if (strncmp(*p, "LD_PRELOAD=", 11) == 0)
				continue;
			env_strs.emplace_back(*p);
		}
		env_strs.emplace_back("LD_PRELOAD=");
		std::vector<char *> envp;
		envp.reserve(env_strs.size() + 1);
		for (auto &s : env_strs)
			envp.push_back(s.data());
		envp.push_back(nullptr);

		pid_t child_pid = -1;
		int rc = posix_spawnp(&child_pid, "/bin/sh", nullptr, nullptr,
				      argv.data(), envp.data());
		if (rc != 0) {
			SPDLOG_ERROR("posix_spawnp(/bin/sh) failed: rc={}", rc);
			return all_ptx;
		}
		int status = 0;
		if (waitpid(child_pid, &status, 0) < 0) {
			SPDLOG_ERROR("waitpid(cuobjdump) failed: {}",
				     strerror(errno));
			return all_ptx;
		}
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			SPDLOG_ERROR("cuobjdump failed: status={}", status);
			return all_ptx;
		}
	}
#else
	{
		boost::process::ipstream stream;
		boost::process::environment env =
			boost::this_process::environment();
		env["LD_PRELOAD"] = "";

		auto cuobjdump_cmd_line = cuobjdump + " --extract-ptx all " +
					  fatbin_path.string();
		SPDLOG_INFO("Calling cuobjdump: {}", cuobjdump_cmd_line);

		// Execute through shell to properly use PATH
		boost::process::child child(
			"/bin/sh",
			boost::process::args({ "-c", cuobjdump_cmd_line }),
			boost::process::std_out > stream,
			boost::process::env(env),
			boost::process::start_dir = tmp_dir);

		std::string line;
		while (std::getline(stream, line)) {
			SPDLOG_DEBUG("cuobjdump output: {}", line);
		}
	}
#endif

	for (const auto &entry :
	     std::filesystem::directory_iterator(working_dir)) {
		if (entry.is_regular_file() &&
		    entry.path().string().ends_with(".ptx")) {
			// Read the PTX into memory
			std::ifstream ifs(entry.path());
			std::stringstream buffer;
			buffer << ifs.rdbuf();
			all_ptx[entry.path().filename()] = buffer.str();
		}
	}
	if (keeps_ptx_work_dirs()) {
		SPDLOG_INFO("Extracted PTX kept in {}", working_dir.c_str());
	} else {
		SPDLOG_DEBUG("Remove extracted files..");
		std::filesystem::remove_all(working_dir);
	}
	SPDLOG_INFO("Got {} PTX files", all_ptx.size());
	return all_ptx;
}
// Thread-local maps (1530): route every probed kernel of the module (see
// nv_thread_local_routing.hpp). Throws on an unexpected PTX shape: the
// module is then loaded without probes.
std::string
nv_attach_impl::route_thread_local_maps_of_module(const std::string &ptx,
						  const std::string &file_name)
{
	std::vector<thread_local_map_desc> descs;
	std::vector<sum_map_desc> sums;
	std::vector<hash_map_desc> hashes;
	std::vector<rec_stream_desc> recs;
	std::vector<device_array_desc> arrays;
	// 1532's adds must take the .global form the delivery reads with too
	// (inline: on its lookups' registers; through the trampoline: the
	// wrapper's isspacep.global branch), so its maps run the pass
	bool device_arrays = false;
	uint64_t area = 0;
	const auto &info = *this->map_basic_info;
	for (size_t i = 0; i < info.size(); i++) {
		const auto &m = info[i];
		if (m.enabled && m.map_type == 1532 /* device per-thread */) {
			// base 0 (no copy in this process): the trampoline keeps
			// the calls
			device_arrays = true;
			device_array_desc d;
			d.fd = (int)i;
			d.base = (uint64_t)(uintptr_t)m.extra_buffer;
			d.value_size = (uint64_t)(uint32_t)m.value_size;
			d.max_entries = (uint64_t)(uint32_t)m.max_entries;
			d.threads = m.max_thread_count;
			arrays.push_back(d);
			continue;
		}
		if (m.enabled && m.map_type == 1531 /* sum array */) {
			sum_map_desc d;
			d.fd = (int)i;
			d.base = (uint64_t)(uintptr_t)m.extra_buffer;
			d.value_size = (uint64_t)(uint32_t)m.value_size;
			d.max_entries = (uint64_t)(uint32_t)m.max_entries;
			d.shards = m.max_thread_count;
			sums.push_back(d);
			continue;
		}
		if (m.enabled && m.map_type == 1534 /* record stream */) {
			// base: this process's block (0: refused, the pass then
			// refuses modules that call helper 25 on it)
			rec_stream_desc d;
			d.fd = (int)i;
			d.base = (uint64_t)(uintptr_t)m.extra_buffer;
			d.packed = m.max_thread_count;
			// wait-when-full mode: the overflow channel (0: off)
			d.wait_ctl = d.base != 0 && rec_wait_ctl ? rec_wait_ctl(d.fd) : 0;
			recs.push_back(d);
			continue;
		}
		if (m.enabled && m.map_type == 1533 /* device hash */) {
			// base 0 (no copy in this process): the trampoline keeps
			// the calls
			hash_map_desc d;
			d.fd = (int)i;
			d.base = (uint64_t)(uintptr_t)m.extra_buffer;
			d.max_entries = (uint64_t)(uint32_t)m.max_entries;
			d.shards = m.max_thread_count;
			// plan step S5: the constant keys' words start bound for
			// keys live now (never fails the load: 0 on any error)
			if (devhash_live_header && d.base != 0) {
				auto query = devhash_live_header;
				const int fd = d.fd;
				const uint64_t base = d.base;
				d.live_header = [query, fd, base](uint32_t key) {
					try {
						return query(fd, base, key);
					} catch (...) {
						return (uint64_t)0;
					}
				};
			}
			hashes.push_back(d);
			continue;
		}
		if (!m.enabled || m.map_type != 1530 /* thread-local array */)
			continue;
		thread_local_map_desc d;
		d.fd = (int)i;
		d.offset = (uint64_t)(uintptr_t)m.extra_buffer;
		d.value_size = (uint64_t)m.value_size;
		d.max_entries = (uint64_t)(uint32_t)m.max_entries;
		area = std::max(area, d.offset + d.value_size * d.max_entries);
		descs.push_back(d);
	}
	if (descs.empty() && sums.empty() && hashes.empty() && recs.empty() &&
	    !device_arrays)
		return ptx;
	std::vector<std::string> kernels;
	for (const auto &[_, entry] : this->hook_entries)
		for (const auto &k : entry.kernels)
			kernels.push_back(k);
	thread_local_routing_stats st;
	auto out = route_thread_local_maps(ptx, kernels, descs, area, &st, sums,
					   hashes, recs, arrays);
	if (st.device_array_lookups > 0) {
		std::lock_guard<std::mutex> guard(device_array_mutex);
		for (const auto &d : arrays) {
			if (d.base == 0 || d.threads == 0)
				continue;
			bool known = false;
			for (const auto &e : device_array_threads)
				known = known || std::get<0>(e) == d.fd;
			if (known)
				continue;
			device_array_threads.emplace_back(d.fd, d.threads,
							  false);
			const uint64_t least = device_array_min_threads.load(
				std::memory_order_relaxed);
			if (least == 0 || d.threads < least)
				device_array_min_threads.store(
					d.threads, std::memory_order_relaxed);
		}
	}
	SPDLOG_INFO(
		"Thread-local maps in {}: {} bytes per thread, {} kernels, {} probe calls, {} probe functions given the area's address ({} lookups made direct, {} helper calls given the area), {} other probe functions, by value among them ({} helper calls given 0), {} generic atomics guarded; sum maps: {} lookups inline ({} with a constant key, one shard per SM), {} atomics on their values made global; {} lookup keys forwarded",
		file_name, area, st.kernels, st.call_sites, st.routed_functions,
		st.direct_lookups, st.helper_calls_given_area,
		st.unrouted_functions, st.helper_calls_given_zero,
		st.guarded_atomics, st.sum_lookups, st.sum_constant_keys,
		st.global_atomics, st.keys_forwarded);
	SPDLOG_INFO(
		"Thread-local area by value in {}: {} kernels ({} probe functions take it), {} lookups made constant, {} accesses made register moves; {} kernels whose probes never reach it ({} probe functions, no area); {} kernels kept the area in memory",
		file_name, st.byvalue_kernels, st.byvalue_functions,
		st.byvalue_lookups, st.byvalue_accesses,
		st.area_unused_kernels, st.area_unused_functions,
		st.byvalue_fallbacks.size());
	for (const auto &why : st.byvalue_fallbacks)
		SPDLOG_INFO("Thread-local area kept in memory: {}", why);
	SPDLOG_INFO("Special-register helpers in {}: {} calls made register reads",
		    file_name, st.special_reads);
	if (!hashes.empty())
		SPDLOG_INFO(
			"Device hash maps in {}: {} lookups inline, {} updates made insert calls, {} deletes made -22, devhash functions {}; constant keys' words: {} made, {} bound at patch time",
			file_name, st.hash_lookups, st.hash_inserts,
			st.hash_deletes,
			st.devhash_text_inserted ? "inserted" : "not needed",
			st.hash_key_words, st.hash_key_words_bound);
	if (!recs.empty())
		SPDLOG_INFO(
			"Record streams in {}: {} output calls made emit calls, {} made count calls, {} left to the trampoline, record stream functions {}",
			file_name, st.rec_emits, st.rec_counts, st.rec_unrouted,
			st.recstream_text_inserted ? "inserted" : "not needed");
	if (!arrays.empty())
		SPDLOG_INFO(
			"Device per-thread arrays in {}: {} lookups inline (warp-adjacent thread numbers)",
			file_name, st.device_array_lookups);
	return out;
}

std::optional<std::map<std::string, std::tuple<std::string, bool>>>
nv_attach_impl::hack_fatbin(std::map<std::string, std::string> all_ptx)
{
	/**
	Here we can patch the PTX.
	*/
	boost::asio::thread_pool pool(std::thread::hardware_concurrency());
	std::map<std::string, std::tuple<std::string, bool>> ptx_out;
	std::mutex map_mutex;
	std::mutex cache_mutex;
	// An exception leaving a pool task ends the process (std::terminate).
	std::string first_error;
	for (auto &[file_name, original_ptx] : all_ptx) {
		boost::asio::post(pool, [this, original_ptx, file_name, &map_mutex, &ptx_out, &cache_mutex, &first_error]() -> void {
		try {
			auto current_ptx = original_ptx;
			SPDLOG_INFO("Patching PTX: {}", file_name);
			bool should_add_trampoline = false;
			for (const auto &[_, hook_entry] : this->hook_entries) {
				const auto &kernels = hook_entry.kernels;
				for (const auto &kernel : kernels) {
					std::vector<uint64_t> ebpf_inst_words;
					ebpf_inst_words.assign(
						(uint64_t *)(uintptr_t)hook_entry
							.instuctions.data(),
						(uint64_t *)(uintptr_t)hook_entry
								.instuctions
								.data() +
							hook_entry.instuctions
								.size()

					);
					ptxpass::runtime_request::RuntimeRequest
						req;
					auto &ri = req.input;
					ri.full_ptx = current_ptx;
					ri.to_patch_kernel = kernel;
					ri.global_ebpf_map_info_symbol =
						"map_info";
					ri.ebpf_communication_data_symbol =
						"constData";

					req.set_ebpf_instructions(
						ebpf_inst_words);
					nlohmann::json in;
					ptxpass::runtime_request::to_json(in,
									  req);
					auto input_json = in.dump();
					SPDLOG_DEBUG("Input: {}", input_json);
					auto sha256_string =
						sha256(input_json.data(),
						       input_json.size());

					ptxpass::runtime_response::RuntimeResponse
						resp;

					cache_mutex.lock();
					if (auto itr = this->patch_cache.find(
						    sha256_string);
					    itr != this->patch_cache.end()) {
						SPDLOG_INFO(
							"Patching request {} found in cache",
							sha256_string);
						resp = itr->second;
						cache_mutex.unlock();
					} else {
						cache_mutex.unlock();
						SPDLOG_INFO(
							"Patching request {} not found in cache, patching..",
							sha256_string);
						bool parsed = false;
						std::string last_parse_error;
						constexpr size_t kMinBufBytes =
							1U << 20; // 1 MiB
						constexpr size_t kMaxBufBytes =
							64U << 20; // 64 MiB
						for (size_t buf_bytes =
							     kMinBufBytes;
						     buf_bytes <= kMaxBufBytes;
						     buf_bytes <<= 1) {
							try {
								std::vector<char> buf(
									buf_bytes);
								buf.back() =
									'\0';
								const int len =
									(buf_bytes >
									 (size_t)std::numeric_limits<
										 int>::
										 max()) ?
										std::numeric_limits<
											int>::
											max() :
										(int)buf_bytes;
								int err =
									hook_entry
										.config
										->process_input(
											input_json
												.c_str(),
											len,
											buf.data());
								if (err !=
								    ptxpass::ExitCode::
									    Success) {
									SPDLOG_ERROR(
										"Unable to run pass on kernel {}: {}",
										kernel,
										(int)err);
									return;
								}

								auto json = nlohmann::json::parse(
									buf.data(),
									nullptr,
									/*allow_exceptions=*/
									true,
									/*ignore_comments=*/
									true);
								using namespace ptxpass::
									runtime_response;
								from_json(json,
									  resp);
								parsed = true;
								break;
							} catch (
								const std::exception
									&e) {
								last_parse_error =
									e.what();
							}
						}
						if (!parsed) {
							SPDLOG_ERROR(
								"Unable to parse PTX pass output for kernel {} (max {} MiB), last error: {}",
								kernel,
								(kMaxBufBytes >>
								 20),
								last_parse_error);
							return;
						}
						std::lock_guard<std::mutex>
							_cache_guard(
								cache_mutex);
						patch_cache[sha256_string] =
							resp;
					}
					current_ptx = resp.output_ptx;
					should_add_trampoline =
						should_add_trampoline ||
						resp.modified;
				}
			}
			if (!should_add_trampoline)
				return;
			if (this->map_basic_info)
				current_ptx = route_thread_local_maps_of_module(
					current_ptx, file_name);
			current_ptx = ptxpass::filter_out_version_headers_ptx(
				wrap_ptx_with_trampoline(current_ptx));
			std::lock_guard<std::mutex> _guard(map_mutex);
			ptx_out["patched." + file_name] = std::make_tuple(
				current_ptx, should_add_trampoline);
		} catch (const std::exception &e) {
			std::lock_guard<std::mutex> _guard(map_mutex);
			if (first_error.empty())
				first_error = file_name + ": " + e.what();
		} catch (...) {
			std::lock_guard<std::mutex> _guard(map_mutex);
			if (first_error.empty())
				first_error = file_name + ": unknown error";
		}
		});
	}
	pool.join();
	if (!first_error.empty()) {
		SPDLOG_ERROR("PTX passes failed: {}", first_error);
		return std::nullopt;
	}
	if (keeps_ptx_work_dirs()) {
		char tmp_dir[] = "/tmp/bpftime-fatbin-work.XXXXXX";
		if (mkdtemp(tmp_dir) == nullptr) {
			SPDLOG_ERROR("mkdtemp failed for {}: {}", tmp_dir,
				     strerror(errno));
			return std::nullopt;
		}
		auto working_dir = std::filesystem::path(tmp_dir);

		SPDLOG_INFO("Writing patched PTX to {}", working_dir.c_str());
		for (const auto &[file_name, ptx] : ptx_out) {
			auto path = working_dir / (file_name);
			std::ofstream ofs(path);
			ofs << std::get<0>(ptx);
		}
	}
	return ptx_out;
}

namespace bpftime::attach
{

int nv_attach_impl::find_attach_entry_by_program_name(const char *name) const
{
	for (const auto &entry : this->hook_entries) {
		if (entry.second.program_name == name)
			return entry.first;
	}
	return -1;
}
#define NVPTXCOMPILER_SAFE_CALL(x)                                             \
	do {                                                                   \
		nvPTXCompileResult result = x;                                 \
		if (result != NVPTXCOMPILE_SUCCESS) {                          \
			SPDLOG_ERROR("{} failed with error code {}", #x,       \
				     (int)result);                             \
			return -1;                                             \
		}                                                              \
	} while (0)
#define CUDA_SAFE_CALL(x)                                                      \
	do {                                                                   \
		CUresult result = x;                                           \
		if (result != CUDA_SUCCESS) {                                  \
			const char *msg;                                       \
			cuGetErrorName(result, &msg);                          \
			SPDLOG_ERROR("{} failed with error {}", #x, msg);      \
			return -1;                                             \
		}                                                              \
	} while (0)

int nv_attach_impl::run_attach_entry_on_gpu(int attach_id, int run_count,
					    int grid_dim_x, int grid_dim_y,
					    int grid_dim_z, int block_dim_x,
					    int block_dim_y, int block_dim_z)
{
	if (this->shared_mem_ptr == 0) {
		SPDLOG_ERROR(
			"shared_mem_ptr is not initialized; cannot run attach {} on GPU",
			attach_id);
		return -1;
	}
	if (run_count < 1) {
		SPDLOG_ERROR("run_count must be greater than 0");
		return -1;
	}
	std::vector<ebpf_inst> insts;
	if (auto itr = hook_entries.find(attach_id);
	    itr != hook_entries.end()) {
		// In new flow, directly_run is not supported and should be
		// represented by a dedicated pass
		insts = itr->second.instuctions;
	} else {
		SPDLOG_ERROR("Invalid attach id {}", attach_id);
		return -1;
	}
	SPDLOG_INFO("Running program on GPU");

	// Get SM architecture (auto-detect or from BPFTIME_SM_ARCH env)
	std::string sm_arch = get_gpu_sm_arch();
	if (sm_arch.empty()) {
		SPDLOG_ERROR(
			"The GPU's SM architecture is unknown (set BPFTIME_SM_ARCH); cannot run attach {} on GPU",
			attach_id);
		return -1;
	}
	SPDLOG_INFO("Using SM architecture: {}", sm_arch);

	std::vector<uint64_t> ebpf_words;
	for (const auto &insts : insts) {
		ebpf_words.push_back(*(uint64_t *)(uintptr_t)&insts);
	}
	auto ptx = ptxpass::filter_out_version_headers_ptx(
		wrap_ptx_with_trampoline_for_sm(
			filter_compiled_ptx_for_ebpf_program(
				ptxpass::compile_ebpf_to_ptx_from_words(
					ebpf_words, sm_arch.c_str(), "bpf_main",
					false, false),
				"bpf_main"),
			sm_arch));
	// thread-local maps: bpf_main is called by no routed kernel, so its
	// map helper calls get 0 as the area (NULL for thread-local lookups)
	if (this->map_basic_info) {
		try {
			ptx = route_thread_local_maps_of_module(ptx,
								"direct run");
		} catch (const std::exception &e) {
			SPDLOG_ERROR("Thread-local routing of bpf_main: {}",
				     e.what());
			return -1;
		}
	}
	{
		const std::string to_replace = ".func bpf_main";

		// Replace ".func bpf_main" to ".visible .entry bpf_main" so it
		// can be executed
		auto bpf_main_pos = ptx.find(to_replace);
		if (bpf_main_pos == ptx.npos) {
			SPDLOG_ERROR("Cannot find '{}' in generated PTX code",
				     to_replace);
			return -1;
		}
		ptx = ptx.replace(bpf_main_pos, to_replace.size(),
				  ".visible .entry bpf_main");
	}
	if (spdlog::get_level() <= SPDLOG_LEVEL_DEBUG) {
		auto path = "/tmp/directly-run.ptx";

		std::ofstream ofs(path);
		ofs << ptx << std::endl;
		SPDLOG_DEBUG("Dumped directly run ptx to {}", path);
	}
	// Compile to ELF
	std::vector<char> output_elf;
	{
		unsigned int major_ver, minor_ver;
		NVPTXCOMPILER_SAFE_CALL(
			nvPTXCompilerGetVersion(&major_ver, &minor_ver));
		SPDLOG_INFO("PTX compiler version {}.{}", major_ver, minor_ver);
		nvPTXCompilerHandle compiler = nullptr;
		NVPTXCOMPILER_SAFE_CALL(nvPTXCompilerCreate(
			&compiler, (size_t)ptx.size(), ptx.c_str()));
		std::string gpu_name_opt = "--gpu-name=" + sm_arch;
		const char *compile_options[] = { gpu_name_opt.c_str(),
						  "--verbose" };
		auto status = nvPTXCompilerCompile(
			compiler, std::size(compile_options), compile_options);
		if (status != NVPTXCOMPILE_SUCCESS) {
			size_t error_size;

			NVPTXCOMPILER_SAFE_CALL(nvPTXCompilerGetErrorLogSize(
				compiler, &error_size));

			if (error_size != 0) {
				std::string error_log(error_size + 1, '\0');
				NVPTXCOMPILER_SAFE_CALL(
					nvPTXCompilerGetErrorLog(
						compiler, error_log.data()));
				SPDLOG_ERROR("Unable to compile: {}",
					     error_log);
			}
			return -1;
		}
		size_t compiled_size;
		NVPTXCOMPILER_SAFE_CALL(nvPTXCompilerGetCompiledProgramSize(
			compiler, &compiled_size));
		output_elf.resize(compiled_size);
		NVPTXCOMPILER_SAFE_CALL(nvPTXCompilerGetCompiledProgram(
			compiler, (void *)output_elf.data()));
		size_t info_size;
		NVPTXCOMPILER_SAFE_CALL(
			nvPTXCompilerGetInfoLogSize(compiler, &info_size));
		std::string info_log(info_size + 1, '\0');
		NVPTXCOMPILER_SAFE_CALL(
			nvPTXCompilerGetInfoLog(compiler, info_log.data()));
		SPDLOG_INFO("{}", info_log);
	}
	SPDLOG_INFO("Compiled program size: {}", output_elf.size());
	// Load and run the program
	{
		CUdevice cuDevice;
		CUcontext context;
		CUmodule module;
		CUfunction kernel;
		CUDA_SAFE_CALL(cuInit(0));
		CUDA_SAFE_CALL(cuDeviceGet(&cuDevice, 0));

#if CUDA_VERSION >= 13000
		CUDA_SAFE_CALL(cuCtxCreate(&context, NULL, 0, cuDevice));
#else
		CUDA_SAFE_CALL(cuCtxCreate(&context, 0, cuDevice));
#endif
		CUDA_SAFE_CALL(cuModuleLoadDataEx(&module, output_elf.data(), 0,
						  0, 0));
		// fill data into it
		{
			CUdeviceptr ptr;
			size_t bytes;
			CUDA_SAFE_CALL(cuModuleGetGlobal(&ptr, &bytes, module,
							 "constData"));
			CUDA_SAFE_CALL(
				cuMemcpyHtoD(ptr, &this->shared_mem_ptr,
					     sizeof(this->shared_mem_ptr)));
			SPDLOG_INFO(
				"shared_mem_ptr copied: device ptr {:x}, device size {}",
				(uintptr_t)ptr, bytes);
		}
		{
			CUdeviceptr ptr;
			size_t bytes;
			CUDA_SAFE_CALL(cuModuleGetGlobal(&ptr, &bytes, module,
							 "map_info"));
			if (!this->map_basic_info.has_value()) {
				SPDLOG_ERROR(
					"map_basic_info is not set, cannot copy to device");
				return -1;
			}
			CUDA_SAFE_CALL(cuMemcpyHtoD(
				ptr, this->map_basic_info->data(),
				sizeof(this->map_basic_info->at(0)) *
					this->map_basic_info->size()));
			SPDLOG_INFO(
				"map_info copied: device ptr {:x}, device size {}",
				(uintptr_t)ptr, bytes);
		}
		if (!write_trampoline_pid_tgid(module))
			SPDLOG_DEBUG(
				"__bpftime_pid_tgid not written: the host answers bpf_get_current_pid_tgid");
		CUDA_SAFE_CALL(
			cuModuleGetFunction(&kernel, module, "bpf_main"));
		for (int i = 1; i <= run_count; i++) {
			SPDLOG_INFO("Run {}", i);
			CUDA_SAFE_CALL(cuLaunchKernel(
				kernel, grid_dim_x, grid_dim_y, grid_dim_z,
				block_dim_x, block_dim_y, block_dim_z, 0,
				nullptr, nullptr, 0));
			{
				// the agent's own run: not an application
				// synchronization
				probed_launch_activity::agent_sync_scope agent_call;
				CUDA_SAFE_CALL(cuCtxSynchronize());
			}
		}
	}
	return 0;
}

void nv_attach_impl::mirror_cuda_memcpy_to_symbol(
	const void *symbol, const void *src, size_t count, size_t offset,
	cudaMemcpyKind kind, cudaStream_t stream, bool async)
{
	// Substituted fatbins have one module: nothing to mirror.
	if (!is_enabled() || !late_path_active())
		return;
	bootstrap_existing_fatbins_once();

	std::optional<variable_info> resolved_var;

	if (auto record_itr = symbol_address_to_fatbin.find((void *)symbol);
	    record_itr != symbol_address_to_fatbin.end()) {
		auto &record = *record_itr->second;
		auto var_itr =
			record.variable_addr_to_symbol.find((void *)symbol);
		if (var_itr != record.variable_addr_to_symbol.end()) {
			resolved_var = var_itr->second;
		}
	}

	if (!resolved_var) {
		// Late attach fallback: resolve host symbol name and mirror to
		// any patched module that exports the same global. CUDA host
		// stubs for __constant__ / __device__ globals are Itanium
		// name-mangled (e.g. _ZL3d_N), while the device module exports
		// the plain symbol (e.g. d_N); try both.
		auto name = resolve_host_function_symbol((void *)symbol);
		if (!name) {
			BPFTIME_LOG_WARN_RATELIMITED(
				"nv_attach_impl: a cudaMemcpyToSymbol to {} could not be named; the patched module keeps its old value",
				symbol);
			return;
		}
		std::vector<std::string> candidates{ *name };
		{
			std::string demangled =
				boost::core::demangle(name->c_str());
			if (!demangled.empty() && demangled != *name)
				candidates.push_back(std::move(demangled));
		}
		for (const auto &cand : candidates) {
			{
				std::lock_guard<std::mutex> guard(
					patched_global_cache_mutex);
				auto it = patched_global_by_name.find(cand);
				if (it != patched_global_by_name.end()) {
					resolved_var = variable_info{
						.symbol_name = cand,
						.ptr = it->second.first,
						.size = it->second.second,
						.ptx = nullptr,
					};
					break;
				}
			}
			for (const auto &rec_uptr : fatbin_records) {
				auto *rec = rec_uptr.get();
				if (rec == nullptr)
					continue;
				for (const auto &ptx : rec->ptxs) {
					CUdeviceptr dptr;
					size_t sz;
					auto err = cuModuleGetGlobal(
						&dptr, &sz, ptx->module_ptr,
						cand.c_str());
					if (err == CUDA_SUCCESS) {
						{
							std::lock_guard<
								std::mutex>
								guard(patched_global_cache_mutex);
							patched_global_by_name[cand] =
								std::make_pair(
									dptr,
									sz);
						}
						resolved_var = variable_info{
							.symbol_name = cand,
							.ptr = dptr,
							.size = sz,
							.ptx = nullptr,
						};
						break;
					}
				}
				if (resolved_var)
					break;
			}
			if (resolved_var)
				break;
		}
	}

	if (!resolved_var) {
		BPFTIME_LOG_WARN_RATELIMITED(
			"nv_attach_impl: a cudaMemcpyToSymbol to {} found no patched variable; the patched module keeps its old value",
			symbol);
		return;
	}

	auto &var_info = *resolved_var;
	if (offset >= var_info.size) {
		SPDLOG_WARN(
			"mirror_cuda_memcpy_to_symbol: offset {} exceeds size {} for symbol {}",
			offset, var_info.size, var_info.symbol_name);
		return;
	}
	size_t writable = var_info.size - offset;
	size_t bytes_to_copy = std::min(count, writable);
	if (bytes_to_copy == 0)
		return;
	if (bytes_to_copy != count) {
		SPDLOG_WARN(
			"mirror_cuda_memcpy_to_symbol: truncating copy for symbol {} (requested={}, allowed={})",
			var_info.symbol_name, count, bytes_to_copy);
	}
	CUdeviceptr dst = var_info.ptr + offset;
	CUstream cu_stream = reinterpret_cast<CUstream>(stream);
	CUresult status = CUDA_SUCCESS;

	auto copy_device_ptr = [](const void *ptr) -> CUdeviceptr {
		return static_cast<CUdeviceptr>(
			reinterpret_cast<uintptr_t>(ptr));
	};

	switch (kind) {
	case cudaMemcpyHostToDevice:
	case cudaMemcpyDefault:
		status = async ? cuMemcpyHtoDAsync(dst, src, bytes_to_copy,
						   cu_stream) :
				 cuMemcpyHtoD(dst, src, bytes_to_copy);
		break;
	case cudaMemcpyDeviceToDevice:
		status = async ? cuMemcpyDtoDAsync(dst, copy_device_ptr(src),
						   bytes_to_copy, cu_stream) :
				 cuMemcpyDtoD(dst, copy_device_ptr(src),
					      bytes_to_copy);
		break;
	default:
		SPDLOG_DEBUG(
			"mirror_cuda_memcpy_to_symbol: unsupported memcpy kind {} for symbol {}",
			(int)kind, var_info.symbol_name);
		return;
	}
	if (status != CUDA_SUCCESS) {
		SPDLOG_WARN(
			"mirror_cuda_memcpy_to_symbol: failed to copy symbol {} (err={})",
			var_info.symbol_name, (int)status);
	}
}

void nv_attach_impl::record_patched_launch(cudaStream_t stream)
{
	record_patched_launch_event(reinterpret_cast<CUstream>(stream));
	launch_activity().note(reinterpret_cast<CUstream>(stream));
}

bool nv_attach_impl::runs_probed_code(CUfunction f)
{
	if (f == nullptr)
		return false;
	{
		std::lock_guard<std::mutex> guard(probed_function_mutex);
		if (auto it = probed_function_cache.find(f);
		    it != probed_function_cache.end())
			return it->second;
	}
	bool probed = false;
	CUmodule module = nullptr;
	if (cuFuncGetModule(&module, f) == CUDA_SUCCESS && module != nullptr) {
		std::lock_guard<std::mutex> guard(load_substitution_mutex);
		for (auto library : substituted_libraries) {
			CUmodule patched = nullptr;
			if (cuLibraryGetModule(&patched, library) ==
				    CUDA_SUCCESS &&
			    patched == module) {
				probed = true;
				break;
			}
		}
	}
	SPDLOG_DEBUG("nv_attach_impl: CUfunction {:x} {} probed code",
		     (uintptr_t)f, probed ? "runs" : "does not run");
	std::lock_guard<std::mutex> guard(probed_function_mutex);
	probed_function_cache.emplace(f, probed);
	return probed;
}

bool nv_attach_impl::note_launch_if_probed(CUfunction function, CUstream stream)
{
	if (!runs_probed_code(function))
		return false;
	launch_activity().note(stream);
	return true;
}

void nv_attach_impl::check_device_array_threads(uint64_t threads)
{
	const uint64_t least =
		device_array_min_threads.load(std::memory_order_relaxed);
	if (least == 0 || threads <= least)
		return;
	std::lock_guard<std::mutex> guard(device_array_mutex);
	for (auto &[fd, count, warned] : device_array_threads) {
		if (warned || threads <= count)
			continue;
		warned = true;
		SPDLOG_WARN(
			"bpftime: a launch of probed code has {} threads, more than GPU per-thread array map {} covers ({} threads): lookups of the threads past it return NULL. Set BPFTIME_MAP_GPU_THREAD_COUNT for the syscall server to cover every thread",
			threads, fd, count);
	}
}

bool nv_attach_impl::note_launch_if_probed(const void *host_function,
					   cudaStream_t stream)
{
	std::optional<bool> cached;
	{
		std::lock_guard<std::mutex> guard(probed_function_mutex);
		if (auto it = probed_host_function_cache.find(host_function);
		    it != probed_host_function_cache.end())
			cached = it->second;
	}
	if (!cached) {
		// cudaGetFuncBySymbol sets cudart's last error when it fails
		// (a CUDA 13 kernel handle): look up only without a pending
		// error of the application's, and clear ours.
		if (cudaPeekAtLastError() != cudaSuccess)
			return false;
		cudaFunction_t f = nullptr;
		bool probed = false;
		if (cudaGetFuncBySymbol(&f, host_function) == cudaSuccess)
			probed = runs_probed_code(reinterpret_cast<CUfunction>(f));
		else
			(void)cudaGetLastError();
		std::lock_guard<std::mutex> guard(probed_function_mutex);
		probed_host_function_cache.emplace(host_function, probed);
		cached = probed;
	}
	if (*cached)
		launch_activity().note(reinterpret_cast<CUstream>(stream));
	return *cached;
}

void nv_attach_impl::record_patched_launch_event(CUstream stream)
{
	// One event per stream, recorded again at each launch (a record
	// replaces the event's work with the stream's latest): detach waits for
	// the last launch. It used to create and destroy an event per launch.
	std::lock_guard<std::mutex> guard(launch_event_mutex);
	auto [it, inserted] =
		pending_launch_events_by_stream.try_emplace(stream, nullptr);
	if (it->second == nullptr &&
	    cuEventCreate(&it->second, CU_EVENT_DISABLE_TIMING) !=
		    CUDA_SUCCESS) {
		pending_launch_events_by_stream.erase(it);
		return;
	}
	if (cuEventRecord(it->second, stream) != CUDA_SUCCESS) {
		cuEventDestroy(it->second);
		pending_launch_events_by_stream.erase(it);
	}
}

void nv_attach_impl::wait_for_patched_launch_events(
	std::chrono::milliseconds timeout)
{
	// Best-effort ensure a context is current for driver event APIs.
	{
		CUcontext current = nullptr;
		if (cuCtxGetCurrent(&current) != CUDA_SUCCESS ||
		    current == nullptr) {
			cuInit(0);
			CUdevice dev = 0;
			if (cuDeviceGet(&dev, 0) == CUDA_SUCCESS) {
				cuDevicePrimaryCtxRetain(&current, dev);
				if (current)
					cuCtxSetCurrent(current);
			}
		}
	}
	auto deadline = std::chrono::steady_clock::now() + timeout;
	for (;;) {
		std::vector<std::pair<CUstream, CUevent>> batch;
		{
			std::lock_guard<std::mutex> guard(launch_event_mutex);
			batch.reserve(pending_launch_events_by_stream.size());
			for (auto &kv : pending_launch_events_by_stream)
				batch.emplace_back(kv.first, kv.second);
			pending_launch_events_by_stream.clear();
		}
		if (batch.empty())
			return;
		std::vector<std::pair<CUstream, CUevent>> not_ready;
		not_ready.reserve(batch.size());
		for (auto &kv : batch) {
			CUstream stream = kv.first;
			CUevent ev = kv.second;
			if (ev == nullptr)
				continue;
			CUresult st = cuEventQuery(ev);
			if (st == CUDA_SUCCESS) {
				cuEventDestroy(ev);
			} else if (st == CUDA_ERROR_NOT_READY) {
				not_ready.emplace_back(stream, ev);
			} else {
				cuEventDestroy(ev);
			}
		}
		if (not_ready.empty())
			return;
		if (std::chrono::steady_clock::now() >= deadline) {
			std::lock_guard<std::mutex> guard(launch_event_mutex);
			for (auto &kv : not_ready) {
				// Keep the most recent event per stream.
				auto it = pending_launch_events_by_stream.find(
					kv.first);
				if (it !=
				    pending_launch_events_by_stream.end()) {
					if (it->second)
						cuEventDestroy(it->second);
					it->second = kv.second;
				} else {
					pending_launch_events_by_stream.emplace(
						kv.first, kv.second);
				}
			}
			SPDLOG_WARN(
				"nv_attach_impl: detach timeout waiting for {} patched kernel event(s)",
				not_ready.size());
			return;
		}
		{
			std::lock_guard<std::mutex> guard(launch_event_mutex);
			for (auto &kv : not_ready) {
				auto it = pending_launch_events_by_stream.find(
					kv.first);
				if (it !=
				    pending_launch_events_by_stream.end()) {
					if (it->second)
						cuEventDestroy(it->second);
					it->second = kv.second;
				} else {
					pending_launch_events_by_stream.emplace(
						kv.first, kv.second);
				}
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
}

void nv_attach_impl::clear_patched_state_for_next_session()
{
	// Clear session-scoped state so a new trace session can bind to a new
	// shm/maps layout without stale GPU pointers.
	std::vector<std::unique_ptr<fatbin_record>> old_records;
	{
		std::lock_guard<std::mutex> guard(late_bootstrap_mutex);
		std::lock_guard<std::mutex> load_guard(load_substitution_mutex);
		// A fatbin cudart loads again (after a reset) gets this
		// session's probes; loaded images stay (preserved_images).
		image_by_fatbin.clear();
		old_records.swap(fatbin_records);
		current_fatbin = nullptr;
		symbol_address_to_fatbin.clear();
		patch_cache.clear();
		{
			std::lock_guard<std::mutex> g(cuda_symbol_map_mutex);
			patched_kernel_by_name.clear();
			kernel_name_by_cufunction.clear();
		}
		{
			std::lock_guard<std::mutex> g(
				patched_global_cache_mutex);
			patched_global_by_name.clear();
		}
		if (module_pool)
			module_pool->clear();
		if (ptx_pool)
			ptx_pool->clear();
		{
			std::lock_guard<std::mutex> g(launch_event_mutex);
			for (auto &kv : pending_launch_events_by_stream) {
				if (kv.second)
					cuEventDestroy(kv.second);
			}
			pending_launch_events_by_stream.clear();
		}
	}
	// Let old_records destruct (cuModuleUnload) outside locks.
	old_records.clear();
}

bool nv_attach_impl::is_enabled() const noexcept
{
	return enabled.load(std::memory_order_acquire);
}

std::vector<std::string> nv_attach_impl::collect_all_kernels_to_patch() const
{
	std::vector<std::string> kernels;
	for (const auto &[_, entry] : hook_entries) {
		for (const auto &k : entry.kernels) {
			kernels.push_back(k);
		}
	}
	std::sort(kernels.begin(), kernels.end());
	kernels.erase(std::unique(kernels.begin(), kernels.end()),
		      kernels.end());
	return kernels;
}

static std::vector<std::string>
collect_ptx_entry_functions(const std::map<std::string, std::string> &all_ptx)
{
	static const std::regex kernel_entry(
		R"((?:\.visible\s+)?\.entry\s+([A-Za-z_.$][A-Za-z0-9_.$]*)\s*\()");
	std::set<std::string> entries;
	for (const auto &[_, ptx] : all_ptx) {
		for (std::sregex_iterator it(ptx.begin(), ptx.end(),
					     kernel_entry),
		     end;
		     it != end; ++it) {
			entries.insert((*it)[1].str());
		}
	}
	return std::vector<std::string>(entries.begin(), entries.end());
}

std::optional<std::string>
nv_attach_impl::resolve_host_function_symbol(void *addr)
{
	if (addr == nullptr)
		return std::nullopt;
	const auto normalize_cuda_stub = [](std::string s) -> std::string {
		// cudaLaunchKernel receives a host-side stub function pointer,
		// whose exported symbol is often `__device_stub__Z...`. Our
		// patch map keys are device entry names like `_Z...`.
		constexpr const char *kStubPrefix = "__device_stub__";
		if (s.rfind(kStubPrefix, 0) == 0) {
			s.erase(0, strlen(kStubPrefix));
			if (!s.empty() && s[0] != '_')
				s.insert(s.begin(), '_');
		}
		return s;
	};

	Dl_info info{};
	if (dladdr(addr, &info) != 0 && info.dli_sname != nullptr &&
	    info.dli_sname[0] != '\0') {
		return normalize_cuda_stub(std::string(info.dli_sname));
	}

	if (auto name = host_symbols.resolve((std::uintptr_t)addr); name)
		return normalize_cuda_stub(*name);
	return std::nullopt;
}

void nv_attach_impl::prefill_patched_kernel_functions_from_loaded_fatbins()
{
	if (fatbin_records.empty())
		return;

	for (const auto &rec_uptr : fatbin_records) {
		auto *rec = rec_uptr.get();
		if (rec == nullptr)
			continue;
		auto kernels = collect_ptx_entry_functions(rec->original_ptx);
		if (kernels.empty())
			kernels = collect_all_kernels_to_patch();
		if (kernels.empty())
			continue;
		for (const auto &ptx : rec->ptxs) {
			for (const auto &kernel : kernels) {
				CUfunction func = nullptr;
				auto err = cuModuleGetFunction(
					&func, ptx->module_ptr, kernel.c_str());
				if (err == CUDA_SUCCESS && func != nullptr) {
					record_patched_kernel_function(kernel,
								       func);
					record_original_cufunction_name(func,
									kernel);
					SPDLOG_DEBUG(
						"Prefilled patched CUDA kernel {}",
						kernel);
				}
			}
		}
	}
}

namespace
{
struct __attribute__((__packed__)) fat_elf_header_t {
	uint32_t magic;
	uint16_t version;
	uint16_t header_size;
	uint64_t size;
};

static void ensure_cuda_context_for_current_thread()
{
	CUcontext current = nullptr;
	CUresult err = cuCtxGetCurrent(&current);
	if (err == CUDA_SUCCESS && current != nullptr)
		return;

	err = cuInit(0);
	if (err != CUDA_SUCCESS)
		return;
	int dev_index = 0;
	if (const char *p = getenv("BPFTIME_CUDA_DEVICE"); p && p[0] != '\0') {
		try {
			dev_index = std::stoi(std::string(p));
			if (dev_index < 0)
				dev_index = 0;
		} catch (...) {
			dev_index = 0;
		}
	}
	CUdevice dev = 0;
	err = cuDeviceGet(&dev, dev_index);
	if (err != CUDA_SUCCESS)
		return;
	CUcontext ctx = nullptr;
	err = cuDevicePrimaryCtxRetain(&ctx, dev);
	if (err != CUDA_SUCCESS || ctx == nullptr)
		return;
	cuCtxSetCurrent(ctx);
}

static bool is_mapped_address(const void *p)
{
#if __linux__
	if (p == nullptr)
		return false;
	long page_size = sysconf(_SC_PAGESIZE);
	if (page_size <= 0)
		return true;
	auto addr = (uintptr_t)p & ~(uintptr_t)(page_size - 1);
	unsigned char vec = 0;
	if (mincore((void *)addr, (size_t)page_size, &vec) == 0)
		return true;
	if (errno == ENOMEM)
		return false;
	return true;
#else
	(void)p;
	return true;
#endif
}

// Bytes from ptr to the end of the run of fatbins that starts there; 0 when
// ptr holds no fatbin.
static std::size_t fatbin_run_size(const void *ptr)
{
	if (ptr == nullptr)
		return 0;
	if (!is_mapped_address(ptr))
		return 0;
	const auto *data = reinterpret_cast<const char *>(ptr);
	auto *curr_header = (fat_elf_header_t *)data;
	const char *tail = reinterpret_cast<const char *>(curr_header);

	while (true) {
		if (!is_mapped_address(curr_header))
			break;
		if (curr_header->magic == 0xBA55ED50) {
			const char *next = ((const char *)curr_header) +
					   curr_header->header_size +
					   (std::size_t)curr_header->size;
			if (next <= tail)
				break;
			tail = next;
			curr_header = (fat_elf_header_t *)tail;
		} else {
			break;
		}
	}
	return tail > data ? (std::size_t)(tail - data) : 0;
}

static std::optional<std::vector<uint8_t>>
read_fatbin_bytes_from_ptr(const void *ptr)
{
	const std::size_t size = fatbin_run_size(ptr);
	constexpr std::size_t kMaxFatbinBytes = 512ull * 1024ull * 1024ull;
	if (size == 0 || size > kMaxFatbinBytes)
		return std::nullopt;
	const auto *data = reinterpret_cast<const uint8_t *>(ptr);
	return std::vector<uint8_t>(data, data + size);
}

} // namespace

bool nv_attach_impl::try_loading_or_log(fatbin_record &rec,
					const char *where)
{
	try {
		rec.try_loading_ptxs(*this);
		return true;
	} catch (const std::exception &e) {
		SPDLOG_ERROR(
			"nv_attach_impl: a fatbin of {} could not be patched ({}); its kernels run unpatched",
			where, e.what());
	}
	return false;
}

bool nv_attach_impl::keeps_ptx_work_dirs()
{
	const char *keep = std::getenv("BPFTIME_CUDA_KEEP_PTX");
	return keep != nullptr && keep[0] == '1';
}

std::vector<const void *>
nv_attach_impl::fatbins_to_read(std::vector<const void *> candidates)
{
	std::sort(candidates.begin(), candidates.end(),
		  std::less<const void *>());
	candidates.erase(std::unique(candidates.begin(), candidates.end()),
			 candidates.end());
	std::vector<const void *> out;
	// Starts ascend, so an address is inside an earlier read exactly
	// when it is below the furthest end so far.
	const char *read_end = nullptr;
	for (const void *candidate : candidates) {
		const auto *start = static_cast<const char *>(candidate);
		if (start == nullptr || (read_end != nullptr && start < read_end))
			continue;
		const std::size_t size = fatbin_run_size(candidate);
		if (size == 0)
			continue;
		out.push_back(candidate);
		read_end = std::max(read_end, start + size);
	}
	return out;
}

bool nv_attach_impl::fatbin_has_ptx(const std::vector<uint8_t> &bytes)
{
	// fatbin: u32 magic, u16 version, u16 header size, u64 size of the
	// entries; entry: u16 kind (1 PTX, 2 ELF), u16 version, u32 header
	// size, u64 payload size
	const auto read = [&](std::size_t off, auto &value) {
		memcpy(&value, bytes.data() + off, sizeof(value));
	};
	std::size_t off = 0;
	while (off + 16 <= bytes.size()) {
		uint32_t magic;
		uint16_t header_size;
		uint64_t size;
		read(off, magic);
		read(off + 6, header_size);
		read(off + 8, size);
		if (magic != 0xBA55ED50 || header_size < 16 ||
		    size > bytes.size() - off - header_size)
			return true;
		const std::size_t end = off + header_size + size;
		for (std::size_t entry = off + header_size; entry + 16 <= end;) {
			uint16_t kind;
			uint32_t entry_header_size;
			uint64_t entry_size;
			read(entry, kind);
			read(entry + 4, entry_header_size);
			read(entry + 8, entry_size);
			if (kind == 1)
				return true;
			if (entry_header_size == 0 ||
			    entry_size > end - entry - entry_header_size)
				return true;
			entry += entry_header_size + entry_size;
		}
		off = end;
	}
	return false;
}

void nv_attach_impl::bootstrap_existing_fatbins()
{
	SPDLOG_INFO("nv_attach_impl: late attach bootstrap scanning fatbins..");
	auto modules = elf_introspect::list_loaded_modules();
	std::size_t ingested = 0;

	for (const auto &mod : modules) {
		// CUDA binaries may expose fatbin bytes either directly in
		// `.nv_fatbin` (raw fatbin header 0xBA55ED50...) or as a list
		// of wrappers inside `.nvFatBinSegment` (magic 'FbC1'), whose
		// data usually point into `.nv_fatbin`: each fatbin is read
		// (and cuobjdump run on it) once.
		std::vector<const void *> candidates;
		if (auto sec = elf_introspect::find_section_in_memory(
			    mod, ".nv_fatbin");
		    sec) {
			candidates.push_back(sec->first);
		}
		if (auto sec = elf_introspect::find_section_in_memory(
			    mod, ".nvFatBinSegment");
		    sec) {
			auto [sec_addr, sec_size] = *sec;
			auto wrappers = elf_introspect::scan_fatbin_wrappers(
				sec_addr, sec_size);
			if (!wrappers.empty()) {
				SPDLOG_INFO(
					"nv_attach_impl: found {} fatbin wrapper(s) in {}",
					wrappers.size(), mod.path.c_str());
			}
			for (const auto *w : wrappers) {
				if (w != nullptr)
					candidates.push_back(w->data);
			}
		}
		for (const void *start : fatbins_to_read(std::move(candidates))) {
			auto bytes = read_fatbin_bytes_from_ptr(start);
			if (!bytes)
				continue;
			if (!fatbin_has_ptx(*bytes)) {
				SPDLOG_DEBUG(
					"nv_attach_impl: fatbin at {:p} in {} has no PTX",
					start, mod.path.c_str());
				continue;
			}
			auto extracted_ptx = extract_ptxs(std::move(*bytes));
			if (extracted_ptx.empty())
				continue;

			auto rec = std::make_unique<fatbin_record>();
			rec->original_ptx = std::move(extracted_ptx);
			rec->module_pool = module_pool;
			rec->ptx_pool = ptx_pool;
			if (!try_loading_or_log(*rec, mod.path.c_str()))
				continue;
			fatbin_records.emplace_back(std::move(rec));
			ingested++;
			SPDLOG_INFO("nv_attach_impl: ingested fatbin at {:p} in {}",
				    start, mod.path.c_str());
		}
	}

	// If ELF scanning didn't find any fatbin section but the user provided
	// an external PTX directory (dynamic attach), still allow patching to
	// proceed based solely on those PTX files.
	if (ingested == 0) {
		auto extracted_ptx = extract_ptxs({});
		if (!extracted_ptx.empty()) {
			auto rec = std::make_unique<fatbin_record>();
			rec->original_ptx = std::move(extracted_ptx);
			rec->module_pool = module_pool;
			rec->ptx_pool = ptx_pool;
			if (try_loading_or_log(*rec, "BPFTIME_CUDA_LATE_PTX_DIR")) {
				fatbin_records.emplace_back(std::move(rec));
				ingested++;
				SPDLOG_INFO(
					"nv_attach_impl: ingested fatbin via external PTX directory fallback");
			}
		}
	}

	SPDLOG_INFO(
		"nv_attach_impl: late attach bootstrap ingested {} fatbin(s)",
		ingested);
	prefill_patched_kernel_functions_from_loaded_fatbins();
}

void nv_attach_impl::bootstrap_existing_fatbins_once()
{
	if (!is_enabled() || !late_path_active())
		return;
	if (shared_mem_ptr == 0)
		return;
	if (!map_basic_info.has_value() || map_basic_info->empty())
		return;
	if (hook_entries.empty())
		return;

	std::lock_guard<std::mutex> guard(late_bootstrap_mutex);
	if (late_bootstrap_done.load(std::memory_order_acquire))
		return;
	if (!late_bootstrap_once) {
		late_bootstrap_once = std::make_unique<std::once_flag>();
	}
	bool ok = false;
	try {
		// If the bootstrap lambda throws, std::call_once will allow a
		// subsequent retry. Do not swallow exceptions inside the lambda.
		std::call_once(*late_bootstrap_once, [&]() {
			// The caches and hook entries are shared with the
			// cuLibraryLoadData hook.
			std::lock_guard<std::mutex> load_guard(
				load_substitution_mutex);
			ensure_cuda_context_for_current_thread();
			bootstrap_existing_fatbins();
		});
		ok = true;
	} catch (const std::exception &ex) {
		SPDLOG_WARN("nv_attach_impl: late bootstrap failed: {}", ex.what());
	} catch (...) {
		SPDLOG_WARN("nv_attach_impl: late bootstrap failed");
	}
	if (ok) {
		late_bootstrap_done.store(true, std::memory_order_release);
	}
}

void nv_attach_impl::reset_late_bootstrap_state_for_next_attach()
{
	std::lock_guard<std::mutex> guard(late_bootstrap_mutex);
	late_bootstrap_done.store(false, std::memory_order_release);
	late_bootstrap_started.store(false, std::memory_order_release);
	late_bootstrap_once = std::make_unique<std::once_flag>();
}

void nv_attach_impl::start_late_bootstrap_async()
{
	bool expected = false;
	if (!late_bootstrap_started.compare_exchange_strong(
		    expected, true, std::memory_order_acq_rel,
		    std::memory_order_acquire)) {
		return;
	}
	// Run bootstrap in the caller thread (typically agent init/refresh),
	// not inside cudaLaunchKernel. This avoids detached background threads
	// that can outlive the trace session and crash during teardown.
	try {
		ensure_cuda_context_for_current_thread();
		this->bootstrap_existing_fatbins_once();
		if (!this->late_bootstrap_done.load(
			    std::memory_order_acquire)) {
			this->late_bootstrap_started.store(
				false, std::memory_order_release);
		}
	} catch (const std::exception &ex) {
		SPDLOG_WARN("nv_attach_impl: bootstrap failed: {}", ex.what());
		this->late_bootstrap_started.store(false,
						   std::memory_order_release);
	} catch (...) {
		SPDLOG_WARN("nv_attach_impl: bootstrap failed");
		this->late_bootstrap_started.store(false,
						   std::memory_order_release);
	}
}

// ---------------------------------------------------------------------------
// Load-time substitution. cudart (shared or static) loads each fatbin it
// registered with cuLibraryLoadData (the image is the fatbin wrapper,
// CU_LIBRARY_BINARY_IS_PRESERVED set), at its first runtime call, and then
// asks for kernels, variables and managed variables by name. Loading the
// patched image in that call gives the process one module per fatbin: every
// launch (stub address, CUDA 13 kernel handle, graph, static cudart) runs the
// patched kernels, and every variable access sees the kernels' own storage.

namespace
{
int nv_cuda_device_ordinal()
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

int sm_number(const std::string &arch)
{
	auto pos = arch.find("sm_");
	if (pos == std::string::npos)
		return -1;
	return atoi(arch.c_str() + pos + 3);
}
} // namespace

const void *nv_attach_impl::fatbin_data_of_image(const void *image)
{
	constexpr uint32_t fatbinc_magic = 0x466243b1;
	constexpr uint32_t fatbin_magic = 0xBA55ED50;
	if (image == nullptr || !is_mapped_address(image))
		return nullptr;
	uint32_t magic = 0;
	memcpy(&magic, image, sizeof(magic));
	if (magic == fatbin_magic)
		return image;
	if (magic != fatbinc_magic)
		return nullptr;
	const auto *wrapper = static_cast<const __fatBinC_Wrapper_t *>(image);
	const void *data = wrapper->data;
	if (data == nullptr || !is_mapped_address(data))
		return nullptr;
	memcpy(&magic, data, sizeof(magic));
	return magic == fatbin_magic ? data : nullptr;
}

std::optional<std::string> nv_attach_impl::pick_patched_ptx(
	const std::map<std::string, std::tuple<std::string, bool>> &patched,
	int device_sm)
{
	std::optional<std::string> best;
	int best_sm = -1;
	for (const auto &[name, entry] : patched) {
		if (!std::get<1>(entry))
			continue; // no probed kernel in it
		int sm = 0; // no architecture in the name: lowest preference
		if (auto pos = name.rfind(".sm_"); pos != std::string::npos)
			sm = std::max(atoi(name.c_str() + pos + 4), 0);
		if (device_sm > 0 && sm > device_sm)
			continue; // PTX for a newer GPU
		if (sm > best_sm) {
			best_sm = sm;
			best = name;
		}
	}
	return best;
}

// Under load_substitution_mutex.
const std::vector<uint8_t> *
nv_attach_impl::patched_image_for_fatbin(const void *fatbin)
{
	if (auto itr = image_by_fatbin.find(fatbin);
	    itr != image_by_fatbin.end())
		return itr->second;
	const auto remember = [&](const std::vector<uint8_t> *image) {
		image_by_fatbin[fatbin] = image;
		return image;
	};
	auto bytes = read_fatbin_bytes_from_ptr(fatbin);
	if (!bytes)
		return remember(nullptr);
	auto all_ptx = extract_ptxs(std::move(*bytes));
	if (all_ptx.empty()) {
		SPDLOG_WARN(
			"nv_attach_impl: the fatbin at {} holds no PTX; its kernels cannot be patched",
			fatbin);
		return remember(nullptr);
	}
	auto patched = hack_fatbin(all_ptx);
	if (!patched)
		throw std::runtime_error("PTX passes failed");
	auto name = pick_patched_ptx(*patched, sm_number(get_gpu_sm_arch()));
	if (!name)
		return remember(nullptr); // no probed kernel in this fatbin
	fatbin_record compiler;
	compiler.module_pool = module_pool;
	compiler.ptx_pool = ptx_pool;
	auto compiled =
		compiler.compile_ptxs(*this, { { *name, patched->at(*name) } });
	preserved_images.push_back(std::move(compiled.at(*name)));
	return remember(&preserved_images.back());
}

// Under load_substitution_mutex. cudart loads before it has a context, so
// then the device's primary context (retained for the process: cudart uses
// the same one).
bool nv_attach_impl::with_cuda_context(const std::function<bool()> &fn)
{
	CUcontext current = nullptr;
	if (cuCtxGetCurrent(&current) == CUDA_SUCCESS && current != nullptr)
		return fn();
	if (retained_primary_context == nullptr) {
		CUdevice device = 0;
		if (auto err = cuDeviceGet(&device, nv_cuda_device_ordinal());
		    err != CUDA_SUCCESS) {
			SPDLOG_ERROR("nv_attach_impl: cuDeviceGet: {}", (int)err);
			return false;
		}
		if (auto err = cuDevicePrimaryCtxRetain(
			    &retained_primary_context, device);
		    err != CUDA_SUCCESS) {
			retained_primary_context = nullptr;
			SPDLOG_ERROR("nv_attach_impl: cuDevicePrimaryCtxRetain: {}",
				     (int)err);
			return false;
		}
	}
	if (auto err = cuCtxPushCurrent(retained_primary_context);
	    err != CUDA_SUCCESS) {
		SPDLOG_ERROR("nv_attach_impl: cuCtxPushCurrent: {}", (int)err);
		return false;
	}
	bool ok = fn();
	CUcontext popped = nullptr;
	cuCtxPopCurrent(&popped);
	return ok;
}

namespace
{
bool write_library_global(CUlibrary library, const char *name,
			  const void *src, size_t src_size)
{
	CUdeviceptr ptr = 0;
	size_t size = 0;
	if (auto err = cuLibraryGetGlobal(&ptr, &size, library, name);
	    err != CUDA_SUCCESS) {
		SPDLOG_ERROR("nv_attach_impl: cuLibraryGetGlobal({}): {}", name,
			     (int)err);
		return false;
	}
	if (size > src_size) {
		SPDLOG_ERROR(
			"nv_attach_impl: {} is {} bytes in the patched image, {} on the host",
			name, size, src_size);
		return false;
	}
	if (auto err = cuMemcpyHtoD(ptr, src, size); err != CUDA_SUCCESS) {
		SPDLOG_ERROR("nv_attach_impl: writing {}: {}", name, (int)err);
		return false;
	}
	return true;
}
} // namespace

// Under load_substitution_mutex: the globals the trampoline reads.
bool nv_attach_impl::write_trampoline_globals(CUlibrary library)
{
	if (!map_basic_info)
		return false;
	return with_cuda_context([&]() {
		bool ok = write_library_global(library, "constData",
					       &shared_mem_ptr,
					       sizeof(shared_mem_ptr));
		ok = write_library_global(
			     library, "map_info", map_basic_info->data(),
			     map_basic_info->size() * sizeof(MapBasicInfo)) &&
		     ok;
		// Not needed for the probes to work: unwritten, the helper asks
		// the host.
		const uint64_t pid_tgid = trampoline_pid_tgid();
		write_library_global(library, TRAMPOLINE_PID_TGID_SYMBOL,
				     &pid_tgid, sizeof(pid_tgid));
		return ok;
	});
}

// A patched image cannot be unloaded (cudart holds the library), so the
// last detach switches its probes off: kernels launched afterwards return
// from them at once. A later session's probes cannot be patched into it
// (it falls back to the late path).
void nv_attach_impl::turn_off_substituted_probes()
{
	std::lock_guard<std::mutex> guard(load_substitution_mutex);
	if (substituted_libraries.empty())
		return;
	const uint32_t off = 0;
	size_t done = 0;
	with_cuda_context([&]() {
		for (auto library : substituted_libraries)
			if (write_library_global(library,
						 "__bpftime_probes_enabled",
						 &off, sizeof(off)))
				done++;
		return true;
	});
	SPDLOG_INFO(
		"nv_attach_impl: probes switched off in {} of {} patched module(s)",
		done, substituted_libraries.size());
}

CUresult nv_attach_impl::load_library_with_probes(
	void *original_fn, CUlibrary *library, const void *code,
	CUjit_option *jit_options, void **jit_option_values,
	unsigned int num_jit_options, CUlibraryOption *library_options,
	void **library_option_values, unsigned int num_library_options)
{
	using load_fn_t = CUresult (*)(CUlibrary *, const void *,
				       CUjit_option *, void **, unsigned int,
				       CUlibraryOption *, void **, unsigned int);
	auto original = reinterpret_cast<load_fn_t>(original_fn);
	const auto load = [&](const void *image) {
		return original(library, image, jit_options, jit_option_values,
				num_jit_options, library_options,
				library_option_values, num_library_options);
	};
	if (!substitutes_at_load() || library == nullptr)
		return load(code);
	const void *fatbin = fatbin_data_of_image(code);
	if (fatbin == nullptr)
		return load(code); // a cubin or PTX: not patched here
	std::lock_guard<std::mutex> guard(load_substitution_mutex);
	library_loaded_through_hook.store(true, std::memory_order_release);
	if (!is_enabled() || hook_entries.empty() || shared_mem_ptr == 0 ||
	    !map_basic_info)
		return load(code);
	// Most fatbins hold no probed kernel (FAISS with cuBLAS: 2,992 of
	// them, compressed). Load the original and ask the driver, which reads
	// every format, before extracting anything: without a probed kernel
	// the application keeps the load it asked for. With one, unload it
	// and patch as below (one extra load of that fatbin). A fatbin seen
	// before has its answer in image_by_fatbin.
	if (image_by_fatbin.find(fatbin) == image_by_fatbin.end()) {
		if (auto err = load(code); err != CUDA_SUCCESS)
			return err;
		bool holds_probed_kernel = false;
		CUdevice device = 0;
		const bool have_device =
			cuDeviceGet(&device, nv_cuda_device_ordinal()) ==
			CUDA_SUCCESS;
		if (have_device) {
			const auto attr = [&](CUdevice_attribute a, int &v) {
				int x = 0;
				if (cuDeviceGetAttribute(&x, a, device) ==
					    CUDA_SUCCESS &&
				    x > 0)
					v = x;
			};
			auto &lim = device_sm_limits;
			attr(CU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_MULTIPROCESSOR,
			     lim.registers);
			attr(CU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_MULTIPROCESSOR,
			     lim.threads);
			attr(CU_DEVICE_ATTRIBUTE_MAX_BLOCKS_PER_MULTIPROCESSOR,
			     lim.blocks);
			attr(CU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_MULTIPROCESSOR,
			     lim.shared);
			attr(CU_DEVICE_ATTRIBUTE_RESERVED_SHARED_MEMORY_PER_BLOCK,
			     lim.shared_reserved);
		}
		for (const auto &[_, entry] : hook_entries) {
			for (const auto &kernel : entry.kernels) {
				CUkernel handle = nullptr;
				if (cuLibraryGetKernel(&handle, *library,
						       kernel.c_str()) !=
				    CUDA_SUCCESS)
					continue;
				holds_probed_kernel = true;
				// the original's register budget (R1,
				// nv_reg_cap.hpp)
				int regs = 0;
				if (have_device &&
				    cuKernelGetAttribute(
					    &regs, CU_FUNC_ATTRIBUTE_NUM_REGS,
					    handle, device) == CUDA_SUCCESS &&
				    regs > 0)
					original_registers[kernel] = regs;
			}
		}
		if (!holds_probed_kernel) {
			image_by_fatbin[fatbin] = nullptr;
			SPDLOG_DEBUG(
				"nv_attach_impl: the fatbin at {} has no probed kernel; loaded as it is, not extracted",
				fatbin);
			return CUDA_SUCCESS;
		}
		cuLibraryUnload(*library);
		*library = nullptr;
	}
	const std::vector<uint8_t> *image = nullptr;
	try {
		image = patched_image_for_fatbin(fatbin);
	} catch (const std::exception &e) {
		SPDLOG_ERROR(
			"nv_attach_impl: the fatbin at {} could not be patched ({}); its kernels run unpatched",
			fatbin, e.what());
		return load(code);
	}
	if (image == nullptr) {
		SPDLOG_DEBUG(
			"nv_attach_impl: the fatbin at {} has no probed kernel; loaded as it is",
			fatbin);
		return load(code);
	}
	if (auto err = load(image->data()); err != CUDA_SUCCESS) {
		SPDLOG_ERROR(
			"nv_attach_impl: cuLibraryLoadData refused the patched image of the fatbin at {} ({}); its kernels run unpatched",
			fatbin, (int)err);
		return load(code);
	}
	if (!write_trampoline_globals(*library)) {
		cuLibraryUnload(*library);
		SPDLOG_ERROR(
			"nv_attach_impl: the trampoline globals of the fatbin at {} could not be set; its kernels run unpatched",
			fatbin);
		return load(code);
	}
	std::string kernels;
	for (const auto &[_, entry] : hook_entries)
		for (const auto &kernel : entry.kernels) {
			CUkernel handle = nullptr;
			if (cuLibraryGetKernel(&handle, *library,
					       kernel.c_str()) != CUDA_SUCCESS)
				continue; // in another fatbin
			kernels += (kernels.empty() ? "" : ", ") + kernel;
			matched_probe_kernels.insert(kernel);
		}
	substituted_libraries.push_back(*library);
	SPDLOG_INFO(
		"nv_attach_impl: loaded the patched image of the fatbin at {} ({} bytes; probes on {})",
		fatbin, image->size(), kernels);
	return CUDA_SUCCESS;
}

} // namespace bpftime::attach
