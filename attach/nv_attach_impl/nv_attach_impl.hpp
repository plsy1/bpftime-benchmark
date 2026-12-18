#ifndef _BPFTIME_NV_ATTACH_IMPL_HPP
#define _BPFTIME_NV_ATTACH_IMPL_HPP
#include "ebpf_inst.h"
#include "nv_attach_utils.hpp"
#include "nv_reg_cap.hpp"
#include "ptx_compiler/ptx_compiler.hpp"
#include "ptxpass/core.hpp"
#include <base_attach_impl.hpp>
#include <chrono>
#include <cstdint>
#include <cuda_runtime.h>
#include <cuda_runtime_api.h>
#include <dlfcn.h>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <nvml.h>
#include <cuda.h>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include "nv_attach_fatbin_record.hpp"
#include "nv_elf_introspect.hpp"
#include <tuple>
#include <variant>
#include <vector>
#include <atomic>
#include <deque>
#include <functional>

namespace bpftime
{
namespace attach
{

using print_config_fn = void (*)(int length, char *out);
using process_input_fn = int (*)(const char *input, int length, char *output);

std::string filter_compiled_ptx_for_ebpf_program(std::string input,
						 std::string);

constexpr int ATTACH_CUDA_PROBE = 8;
constexpr int ATTACH_CUDA_RETPROBE = 9;
struct MapBasicInfo {
	bool enabled;
	int key_size;
	int value_size;
	int max_entries;
	int map_type;
	void *extra_buffer;
	uint64_t max_thread_count;
};
struct nv_hooker_func_t {
	void *func;
};

enum class AttachedToFunction {
	RegisterFatbin,
	RegisterFunction,
	RegisterVariable,
	RegisterFatbinEnd,
	CudaMemcpyToSymbol,
	CudaMemcpyToSymbolAsync
};
struct CUDARuntimeFunctionHookerContext {
	class nv_attach_impl *impl;
	AttachedToFunction to_function;
};

struct nv_attach_entry {
	std::vector<ebpf_inst> instuctions;
	// Kernels to be patched for this attach entry
	std::vector<std::string> kernels;
	// program name for this attach entry
	std::string program_name;
	// pass-based execution fields
	std::map<std::string, std::string> parameters; // arbitrary parameters
						       // for pass
	struct pass_cfg_with_exec_path *config;
};

struct pass_cfg_with_exec_path {
	std::filesystem::path executable_path;
	ptxpass::pass_config::PassConfig pass_config;
	print_config_fn print_config;
	process_input_fn process_input;

	void *handle;

	pass_cfg_with_exec_path(std::filesystem::path path,
				ptxpass::pass_config::PassConfig config,
				print_config_fn print_config,
				process_input_fn process_input, void *handle)
		: executable_path(path), pass_config(config),
		  print_config(print_config), process_input(process_input),
		  handle(handle)
	{
	}

	pass_cfg_with_exec_path(const pass_cfg_with_exec_path &) = delete;
	pass_cfg_with_exec_path &
	operator=(const pass_cfg_with_exec_path &) = delete;
	pass_cfg_with_exec_path(pass_cfg_with_exec_path &&) = default;
	pass_cfg_with_exec_path &
	operator=(pass_cfg_with_exec_path &&) = default;

	~pass_cfg_with_exec_path()
	{
		dlclose(handle);
	}
};

struct nv_attach_hook_state {
	// Active impl instance used by global Frida replace hooks.
	std::atomic<class nv_attach_impl *> active_impl{ nullptr };
	// Original function pointers captured by gum_interceptor_replace.
	std::atomic<void *> orig_cuda_launch_kernel{ nullptr };
	std::atomic<void *> orig_cuda_launch_kernel_ptsz{ nullptr };
	std::atomic<void *> orig_cu_launch_kernel{ nullptr };
	std::atomic<void *> orig_cu_graph_add_kernel_node_v1{ nullptr };
	std::atomic<void *> orig_cu_graph_add_kernel_node_v2{ nullptr };
	std::atomic<void *> orig_cu_graph_exec_kernel_node_set_params_v1{ nullptr };
	std::atomic<void *> orig_cu_graph_exec_kernel_node_set_params_v2{ nullptr };
	std::atomic<void *> orig_cu_graph_kernel_node_set_params_v1{ nullptr };
	std::atomic<void *> orig_cu_graph_kernel_node_set_params_v2{ nullptr };
	std::atomic<void *> orig_cuda_memcpy_from_symbol{ nullptr };
	std::atomic<void *> orig_cuda_memcpy_from_symbol_async{ nullptr };
	std::atomic<void *> orig_cu_library_load_data{ nullptr };
	// the application's synchronizations (GPU map delivery)
	std::atomic<void *> orig_cu_stream_synchronize{ nullptr };
	std::atomic<void *> orig_cu_stream_synchronize_ptsz{ nullptr };
	std::atomic<void *> orig_cu_ctx_synchronize{ nullptr };
	std::atomic<void *> orig_cu_ctx_synchronize_v2{ nullptr };
	std::atomic<void *> orig_cu_event_synchronize{ nullptr };
	// the blocking copies and frees, pre-waited (nv_attach_prewait_hooks)
	static constexpr size_t PREWAIT_HOOKS = 18;
	std::atomic<void *> orig_prewait[PREWAIT_HOOKS]{};

	// Whether Frida replace hooks have been installed in this process.
	std::atomic<bool> replacements_installed{ false };
};

// The pre-waited driver functions (symbol, replacement), in the order of
// nv_attach_hook_state::orig_prewait.
struct nv_prewait_hook {
	const char *symbol;
	void *replacement;
};
extern "C" const nv_prewait_hook *nv_attach_prewait_hooks(size_t *n);

nv_attach_hook_state &nv_attach_get_hook_state();
void nv_attach_set_active_impl(class nv_attach_impl *impl);
class nv_attach_impl *nv_attach_get_active_impl();

// Attach implementation of syscall trace
// It provides a callback to receive original syscall calls, and dispatch the
// concrete stuff to individual callbacks
class nv_attach_impl final : public base_attach_impl {
    public:
	int detach_by_id(int id) override;
	int create_attach_with_ebpf_callback(
		ebpf_run_callback &&cb, const attach_private_data &private_data,
		int attach_type) override;
	nv_attach_impl(const nv_attach_impl &) = delete;
	nv_attach_impl &operator=(const nv_attach_impl &) = delete;
	// substitute_at_load: no fatbin of the process has been loaded yet
	// (the agent saw the CUDA driver uninitialized), so every fatbin is
	// patched when cudart loads it (cuLibraryLoadData) instead of being
	// loaded a second time and redirected to (the late path).
	// BPFTIME_CUDA_LOAD_SUBSTITUTION=0 turns it off.
	explicit nv_attach_impl(bool substitute_at_load = false);
	virtual ~nv_attach_impl();
	bool substitutes_at_load() const noexcept
	{
		return load_substitution.load(std::memory_order_acquire);
	}
	// The late path (patched copies, redirected launches, mirrored
	// variables) runs without substitution, or once a probe attached
	// after a fatbin was loaded.
	bool late_path_active() const noexcept
	{
		return !substitutes_at_load() ||
		       late_path_allowed.load(std::memory_order_acquire);
	}
	// The cuLibraryLoadData hook: load the patched image of a fatbin with
	// probed kernels in its place; anything else, or any failure, loads
	// the original image.
	CUresult load_library_with_probes(
		void *original_fn, CUlibrary *library, const void *code,
		CUjit_option *jit_options, void **jit_option_values,
		unsigned int num_jit_options, CUlibraryOption *library_options,
		void **library_option_values, unsigned int num_library_options);
	// The fatbin an image passed to cuLibraryLoadData holds: a
	// __fatBinC_Wrapper_t (cudart) or a fatbin itself; nullptr for
	// anything else (cubin, PTX).
	static const void *fatbin_data_of_image(const void *image);
	// Of the patched PTX files, the modified one for the highest virtual
	// architecture not above device_sm (cuobjdump names them
	// <file>.<n>.sm_<arch>.ptx).
	static std::optional<std::string> pick_patched_ptx(
		const std::map<std::string, std::tuple<std::string, bool>>
			&patched,
		int device_sm);
	// Late path: of the fatbin addresses a module offers (its .nv_fatbin
	// section, its wrappers' data), the ones to read. A read takes every
	// fatbin from its address to the end of the run of fatbins after it,
	// so an address inside an earlier read is skipped (.nv_fatbin holds a
	// device-link fatbin and the program's, and wrappers point at both).
	static std::vector<const void *>
	fatbins_to_read(std::vector<const void *> candidates);
	// Whether the fatbins in bytes (one or more, back to back) have a PTX
	// entry; true when their layout is not understood.
	static bool fatbin_has_ptx(const std::vector<uint8_t> &bytes);
	// BPFTIME_CUDA_KEEP_PTX=1: the extracted and the patched PTX stay in
	// /tmp/bpftime-fatbin-work.* (debug logging used to keep them, one
	// directory per fatbin and run, never removed).
	static bool keeps_ptx_work_dirs();
	std::optional<std::map<std::string, std::tuple<std::string, bool>>>
		hack_fatbin(std::map<std::string, std::string>);
	// thread-local maps (1530): see nv_thread_local_routing.hpp
	std::string route_thread_local_maps_of_module(const std::string &ptx,
						      const std::string &file_name);
	std::map<std::string, std::string>
	extract_ptxs(std::vector<uint8_t> &&);
	void mirror_cuda_memcpy_to_symbol(const void *symbol, const void *src,
					  size_t count, size_t offset,
					  cudaMemcpyKind kind,
					  cudaStream_t stream, bool async);

	int find_attach_entry_by_program_name(const char *name) const;
	int run_attach_entry_on_gpu(int attach_id, int run_count = 1,
				    int grid_dim_x = 1, int grid_dim_y = 1,
				    int grid_dim_z = 1, int block_dim_x = 1,
				    int block_dim_y = 1, int block_dim_z = 1);
	void record_patched_kernel_function(const std::string &kernel_name,
					    CUfunction function);
	std::optional<CUfunction>
	find_patched_kernel_function(const std::string &kernel_name) const;
	// Notify nv_attach_impl that a patched kernel launch was enqueued on a
	// stream. Used to coordinate detach with in-flight patched kernels so we
	// don't tear down loader-owned CUDA IPC buffers prematurely.
	void record_patched_launch(cudaStream_t stream);
	// Whether f is a kernel of a patched image this agent loaded in place
	// of cudart's (load-time substitution). Cached per function.
	bool runs_probed_code(CUfunction f);
	// After a launch the substitution path passed through: if the kernel
	// (a host stub of cudaLaunchKernel, or a CUfunction) runs probed code,
	// note it in launch_activity() so the host-call watcher stays awake
	// while it may run.
	// Returns whether it does.
	bool note_launch_if_probed(const void *host_function,
				   cudaStream_t stream);
	bool note_launch_if_probed(CUfunction function, CUstream stream);
	// Tests only: holds load_substitution_mutex, as the patch and compile
	// of a fatbin does.
	std::unique_lock<std::mutex> hold_load_substitution_for_test()
	{
		return std::unique_lock<std::mutex>(load_substitution_mutex);
	}
	// 1532 (plan S1): the inline lookup gives a thread outside the map NULL
	// without a word, so a launch of probed code whose threads (grid x
	// block) exceed an enabled 1532 map's thread count is reported here,
	// once per map. Free while no launch exceeds the smallest count.
	void check_device_array_threads(uint64_t threads);
	void record_original_cufunction_name(CUfunction function,
					     const std::string &kernel_name);
	std::optional<std::string>
	find_original_kernel_name(CUfunction function) const;
			// Late attach support: attempt to discover already-loaded CUDA fatbins and
		// prefill patched kernel mappings.
		void bootstrap_existing_fatbins_once();
		void start_late_bootstrap_async();
		bool is_late_bootstrap_done() const noexcept
		{
			return late_bootstrap_done.load(std::memory_order_acquire);
		}
		// Resolve host-side kernel stub to symbol name. Uses dladdr first, then a
		// cached ELF symbol table fallback.
		std::optional<std::string> resolve_host_function_symbol(void *addr);
	// Whether nv_attach is currently enabled (can be disabled by detach).
	bool is_enabled() const noexcept;
	std::vector<std::unique_ptr<fatbin_record>> fatbin_records;
	fatbin_record *current_fatbin = nullptr;
	std::map<void *, fatbin_record *> symbol_address_to_fatbin;
	uintptr_t shared_mem_ptr;
	std::optional<std::vector<MapBasicInfo>> map_basic_info;
	// plan step S5: 1533 keys' live headers at patch time (the runtime's
	// query; empty: every constant key's word starts unbound)
	std::function<uint64_t(int fd, uint64_t base, uint32_t key)>
		devhash_live_header;
	// 1534 maps in wait-when-full mode: their overflow channel (the
	// runtime's query; empty: no map is in the mode)
	std::function<uint64_t(int fd)> rec_wait_ctl;
	void *ptx_compiler_dl_handle = nullptr;
	nv_attach_impl_ptx_compiler_handler ptx_compiler;
	// The compiler library's path (part of the module cache's key).
	std::string ptx_compiler_library;
	// Register count of each probed kernel in the application's own
	// image, recorded at the load-time check (nv_reg_cap.hpp). Written and
	// read under load_substitution_mutex.
	std::map<std::string, int> original_registers;
	// The device's per-SM limits for the R1b occupancy test, read at the
	// same check.
	reg_cap::sm_limits device_sm_limits;
	/// SHA256 of ELF -> PTX module
	std::shared_ptr<std::map<std::string, std::shared_ptr<ptx_in_module>>>
		module_pool;
	/// SHA256 of PTX -> ELF
	std::shared_ptr<std::map<std::string, std::vector<uint8_t>>> ptx_pool;

	// Original function pointers for Frida replace hooks (trampolines)
	// They are set by gum_interceptor_replace(...) and must be used to call
	// the original implementation (calling the symbol directly will
	// recurse). Which is used for cudagraph hook.
	void *original_cuda_launch_kernel = nullptr;
	void *original_cuda_launch_kernel_ptsz = nullptr;
	void *original_cu_launch_kernel = nullptr;
	void *original_cu_graph_add_kernel_node_v1 = nullptr;
	void *original_cu_graph_add_kernel_node_v2 = nullptr;
	void *original_cu_graph_exec_kernel_node_set_params_v1 = nullptr;
	void *original_cu_graph_exec_kernel_node_set_params_v2 = nullptr;
	void *original_cu_graph_kernel_node_set_params_v1 = nullptr;
	void *original_cu_graph_kernel_node_set_params_v2 = nullptr;
	void *original_cuda_memcpy_from_symbol = nullptr;
	void *original_cuda_memcpy_from_symbol_async = nullptr;

	    private:
		void record_patched_launch_event(CUstream stream);
		void wait_for_patched_launch_events(std::chrono::milliseconds timeout);
		void clear_patched_state_for_next_session();

		void bootstrap_existing_fatbins();
		const std::vector<uint8_t> *patched_image_for_fatbin(
			const void *fatbin);
		bool write_trampoline_globals(CUlibrary library);
		// Under load_substitution_mutex: run fn with a context current
		// (this thread's, else the retained primary context).
		bool with_cuda_context(const std::function<bool()> &fn);
		void turn_off_substituted_probes();
		// try_loading_ptxs; on failure log it (the fatbin stays
		// unpatched) and return false.
		bool try_loading_or_log(fatbin_record &rec, const char *where);
		void reset_late_bootstrap_state_for_next_attach();
		void prefill_patched_kernel_functions_from_loaded_fatbins();
		std::vector<std::string> collect_all_kernels_to_patch() const;

	void *frida_interceptor;
	void *frida_listener;
	std::vector<std::unique_ptr<CUDARuntimeFunctionHookerContext>>
		hooker_contexts;
	std::map<int, nv_attach_entry> hook_entries;
	// discovered pass definitions
	std::vector<std::unique_ptr<pass_cfg_with_exec_path>>
		pass_configurations;
	std::map<std::string, ptxpass::runtime_response::RuntimeResponse>
		patch_cache;
	mutable std::mutex cuda_symbol_map_mutex;
	std::unordered_map<std::string, CUfunction> patched_kernel_by_name;
	std::unordered_map<CUfunction, std::string> kernel_name_by_cufunction;

			std::atomic<bool> enabled{ true };
			std::atomic<bool> load_substitution{ false };
			std::atomic<bool> late_path_allowed{ false };
			// A fatbin went through the cuLibraryLoadData hook: a probe
			// attached after it cannot be patched in at load time.
			std::atomic<bool> library_loaded_through_hook{ false };
			std::mutex load_substitution_mutex;
			// Patched images handed to cuLibraryLoadData. cudart passes
			// CU_LIBRARY_BINARY_IS_PRESERVED, so the driver keeps
			// pointing into them: never freed.
			std::deque<std::vector<uint8_t>> preserved_images;
			// Fatbin data -> its patched image (nullptr: nothing to patch).
			std::map<const void *, const std::vector<uint8_t> *>
				image_by_fatbin;
			CUcontext retained_primary_context = nullptr;
			// Libraries loaded from patched images: their probes can
			// only be switched off (__bpftime_probes_enabled, a .const
			// word).
			std::vector<CUlibrary> substituted_libraries;
			// Kernels of the session's probes, and those found in a
			// patched image (a warning at the last detach names the rest).
			std::set<std::string> probe_kernels;
			std::set<std::string> matched_probe_kernels;
			// Late bootstrap needs to be repeatable across trace sessions.
			// Using a heap-allocated once_flag allows resetting it after detach.
			std::unique_ptr<std::once_flag> late_bootstrap_once =
				std::make_unique<std::once_flag>();
			std::atomic<bool> late_bootstrap_started{ false };
			std::atomic<bool> late_bootstrap_done{ false };
			std::mutex late_bootstrap_mutex;
	// Late path: names of host stubs and __constant__ shadows, read from
	// the module that contains the address when first asked.
	elf_introspect::host_symbol_resolver host_symbols;

		mutable std::mutex patched_global_cache_mutex;
		std::unordered_map<std::string, std::pair<CUdeviceptr, size_t>>
			patched_global_by_name;

		mutable std::mutex launch_event_mutex;
		std::unordered_map<CUstream, CUevent> pending_launch_events_by_stream;

		// runs_probed_code and note_launch_if_probed caches; taken
		// alone, or before load_substitution_mutex
		std::mutex probed_function_mutex;
		std::unordered_map<CUfunction, bool> probed_function_cache;
		std::unordered_map<const void *, bool> probed_host_function_cache;

		// 1532 maps the routing inlines (fd, thread count, warned), and
		// their smallest thread count (0: none)
		std::atomic<uint64_t> device_array_min_threads{ 0 };
		std::mutex device_array_mutex;
		std::vector<std::tuple<int, uint64_t, bool>> device_array_threads;
	};

std::string add_semicolon_for_variable_lines(std::string input);
} // namespace attach
} // namespace bpftime
#endif /* _BPFTIME_NV_ATTACH_IMPL_HPP */
