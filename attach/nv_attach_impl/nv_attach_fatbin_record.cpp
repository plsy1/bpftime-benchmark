#include "nv_attach_fatbin_record.hpp"
#include "cuda.h"
#include "nvPTXCompiler.h"
#include "nv_attach_utils.hpp"
#include "nv_module_cache.hpp"
#include "spdlog/spdlog.h"
#include "nv_attach_impl.hpp"
#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <dlfcn.h>
#include <iterator>
#include <stdexcept>
#include <ptx_pass_config.h>
#include "ptx_compiler/ptx_compiler.hpp"
#include <utility>
#define CUDA_DRIVER_CHECK_NO_EXCEPTION(expr, message)                          \
	do {                                                                   \
		if (auto err = expr; err != CUDA_SUCCESS) {                    \
			SPDLOG_ERROR("{}: {}", message, (int)err);             \
		}                                                              \
	} while (false)
#define CUDA_DRIVER_CHECK_EXCEPTION(expr, message)                             \
	do {                                                                   \
		if (auto err = expr; err != CUDA_SUCCESS) {                    \
			SPDLOG_ERROR("{}: {}", message, (int)err);             \
			throw std::runtime_error(message);                     \
		}                                                              \
	} while (false)
#define NVPTXCOMPILER_CHECK_EXCEPTION(x, message)                              \
	do {                                                                   \
		nvPTXCompileResult result = x;                                 \
		if (result != NVPTXCOMPILE_SUCCESS) {                          \
			SPDLOG_ERROR("error: {} failed with error code {}\n",  \
				     #x, (int)result);                         \
			throw std::runtime_error(message);                     \
		}                                                              \
	} while (0)
namespace bpftime::attach
{
using bpftime::attach::rewrite_ptx_target;

fatbin_record::~fatbin_record()
{
}
ptx_in_module::~ptx_in_module()
{
	CUDA_DRIVER_CHECK_NO_EXCEPTION(cuModuleUnload(this->module_ptr),
				       "Unable to unload module");
}

bool fatbin_record::find_and_fill_variable_info(void *ptr,
						const char *symbol_name)
{
	for (const auto &ptx : ptxs) {
		CUdeviceptr dptr;
		size_t size;
		auto err = cuModuleGetGlobal(&dptr, &size, ptx->module_ptr,
					     symbol_name);
		if (err == CUDA_SUCCESS) {
			variable_addr_to_symbol[ptr] =
				variable_info{ .symbol_name =
						       std::string(symbol_name),
					       .ptr = dptr,
					       .size = size,
					       .ptx = ptx.get() };
			return true;
		} else if (err == CUDA_ERROR_NOT_FOUND) {
			continue;
		} else {
			SPDLOG_ERROR("Unable to lookup symbol: {}", (int)err);
			return false;
		}
	}
	return false;
}
bool fatbin_record::find_and_fill_function_info(void *ptr,
						const char *symbol_name)
{
	for (const auto &ptx : ptxs) {
		CUfunction func;
		auto err = cuModuleGetFunction(&func, ptx->module_ptr,
					       symbol_name);
		if (err == CUDA_SUCCESS) {
			function_addr_to_symbol[ptr] =
				kernel_info{ .symbol_name =
						     std::string(symbol_name),
					     .func = func,
					     .ptx = ptx.get() };
			return true;
		} else if (err == CUDA_ERROR_NOT_FOUND) {
			continue;
		} else {
			SPDLOG_ERROR("Unable to lookup function: {}", (int)err);
			return false;
		}
	}
	return false;
}


namespace
{
// Measurement aid (proto/map-model, 2026-11-17), never for production: with
// BPFTIME_CUDA_PTX_DUMP_DIR set, every patched PTX about to be compiled is
// written there as <sha256>.ptx; with BPFTIME_CUDA_PTX_OVERRIDE_DIR set, a
// file <sha256>.ptx found there is compiled instead of the generated PTX
// (and the in-memory cache is bypassed). The sha256 is the generated PTX's,
// after the target rewrite: the ptx_pool key.
void dump_patched_ptx(const std::string &sha, const std::string &ptx)
{
	const char *dir = getenv("BPFTIME_CUDA_PTX_DUMP_DIR");
	if (!dir || !*dir)
		return;
	std::string path = std::string(dir) + "/" + sha + ".ptx";
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out << ptx;
	SPDLOG_WARN("PTX dump: {} ({} bytes)", path, ptx.size());
}
bool override_patched_ptx(const std::string &sha, std::string &ptx)
{
	const char *dir = getenv("BPFTIME_CUDA_PTX_OVERRIDE_DIR");
	if (!dir || !*dir)
		return false;
	std::string path = std::string(dir) + "/" + sha + ".ptx";
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return false;
	std::stringstream buf;
	buf << in.rdbuf();
	ptx = buf.str();
	SPDLOG_WARN("PTX override: {} ({} bytes) compiled instead of the generated PTX",
		    path, ptx.size());
	return true;
}
} // namespace

std::map<std::string, std::vector<uint8_t>> fatbin_record::compile_ptxs(
	class nv_attach_impl &impl,
	std::map<std::string, std::tuple<std::string, bool>> patched_ptx)
{
	std::string sm_arch = get_gpu_sm_arch();
	if (sm_arch.empty())
		throw std::runtime_error(
			"the GPU's SM architecture is unknown (set BPFTIME_SM_ARCH)");
	SPDLOG_INFO("Compiling PTXs with sm_arch {}", sm_arch);

	unsigned major, minor;
	NVPTXCOMPILER_CHECK_EXCEPTION(nvPTXCompilerGetVersion(&major, &minor),
				      "Unable to get compiler version");
	SPDLOG_INFO("Compiler version: {}.{}", major, minor);

	std::map<std::string, std::vector<uint8_t>> compiled_ptx;
	const auto &handler = impl.ptx_compiler;
	// Compile options, also part of the module cache's key.
	const std::vector<std::string> options = { "--gpu-name=" + sm_arch,
						   "--verbose", "-O3" };
	// The disk cache of compiled modules (nv_module_cache.hpp), read after
	// the in-process ptx_pool and before the compiler.
	const auto cache_cfg = module_cache::config_from_env();
	const std::string compiler_identity =
		module_cache::file_identity(impl.ptx_compiler_library);
	boost::asio::thread_pool pool(std::thread::hardware_concurrency());
	std::mutex map_lock;
	// An exception leaving a pool task ends the process (std::terminate):
	// keep the first one and rethrow it after join, so that the caller can
	// keep the original module.
	std::string first_error;
	for (const auto &[name, ptx_and_trampoline_flag] : patched_ptx) {
		const auto &ptx = std::get<0>(ptx_and_trampoline_flag);

			boost::asio::post(
				pool,
				[&handler, ptx, name, &compiled_ptx, &map_lock, this,
				 sm_arch, &first_error, &options, &cache_cfg,
				 &compiler_identity, major, minor]() -> void {
				try {
					const auto ptx_fixed =
						rewrite_ptx_target(ptx, sm_arch);
					auto sha256_string =
						sha256(ptx_fixed.data(), ptx_fixed.size());
					dump_patched_ptx(sha256_string, ptx_fixed);
					std::string ptx_override;
					const bool overridden = override_patched_ptx(
						sha256_string, ptx_override);
					if (auto itr =
						    this->ptx_pool->find(sha256_string);
					    !overridden &&
					    itr != this->ptx_pool->end()) {
						SPDLOG_INFO(
						"PTX {} ({}) found in cache",
						name, sha256_string);
					std::lock_guard<std::mutex> _guard(
						map_lock);
					compiled_ptx[name] = itr->second;
				} else if (std::string disk_key =
						   (!overridden && cache_cfg.enabled) ?
							   module_cache::key(
								   ptx_fixed, sm_arch,
								   options, major,
								   minor,
								   compiler_identity) :
							   std::string();
					   !disk_key.empty() &&
					   [&]() {
						   auto hit = module_cache::lookup(
							   cache_cfg, disk_key);
						   if (!hit)
							   return false;
						   SPDLOG_INFO(
							   "PTX {} loaded from the module cache ({}/{}.cubin)",
							   name, cache_cfg.dir,
							   disk_key);
						   std::lock_guard<std::mutex> _guard(
							   map_lock);
						   compiled_ptx[name] = *hit;
						   this->ptx_pool->insert(
							   std::make_pair(
								   sha256_string,
								   std::move(*hit)));
						   return true;
					   }()) {
					// read from the disk cache
				} else {
					SPDLOG_INFO(
						"Start compiling {}, not found in cache",
						name);
					auto compiler = handler.create();
					if (!compiler) {
						throw std::runtime_error(
							"Unable to create nv_attach_impl_ptx_compiler");
					}
						const char *compile_options[] = {
							options[0].c_str(),
							options[1].c_str(),
							options[2].c_str()
						};
						if (auto err = handler.compile(
							    compiler,
							    overridden ?
								    ptx_override.c_str() :
								    ptx_fixed.c_str(),
							    compile_options,
							    std::size(compile_options));
						    err != 0) {
							SPDLOG_ERROR(
								"Unable to compile: {}, error = {}",
							err,
							handler.get_error_log(
								compiler));
						throw std::runtime_error(
							"Unable to compile");
					}
					SPDLOG_DEBUG(
						"Info: {}",
						handler.get_info_log(compiler));
					uint8_t *data;
					size_t size;
					handler.get_compiled_program(
						compiler, &data, &size);
					std::vector<uint8_t> compiled_program(
						data, data + size);
					handler.destroy(compiler);
					std::lock_guard<std::mutex> _guard(
						map_lock);
					compiled_ptx[name] = compiled_program;
					if (!overridden)
						this->ptx_pool->insert(std::make_pair(
							sha256_string,
							compiled_program));
					SPDLOG_INFO("Compile of {} done", name);
					if (!disk_key.empty() &&
					    module_cache::store(cache_cfg, disk_key,
								compiled_program))
						SPDLOG_INFO(
							"PTX {} stored in the module cache ({}/{}.cubin)",
							name, cache_cfg.dir,
							disk_key);
				}
				} catch (const std::exception &e) {
					std::lock_guard<std::mutex> _guard(map_lock);
					if (first_error.empty())
						first_error = name + ": " + e.what();
				} catch (...) {
					std::lock_guard<std::mutex> _guard(map_lock);
					if (first_error.empty())
						first_error = name + ": unknown error";
				}
			});
	}
	pool.join();
	if (!first_error.empty())
		throw std::runtime_error("PTX compile failed: " + first_error);
	return compiled_ptx;
}
void fatbin_record::try_loading_ptxs(class nv_attach_impl &impl)
{
	if (ptx_loaded)
		return;
	if (impl.shared_mem_ptr == 0) {
		throw std::runtime_error(
			"shared_mem_ptr is not initialized before loading PTX");
	}
	SPDLOG_INFO("Loading & patching current fatbin..");

	auto patched = impl.hack_fatbin(original_ptx);
	if (!patched)
		throw std::runtime_error("PTX passes failed");
	auto patched_ptx = std::move(*patched);

	auto compiled_ptx = compile_ptxs(impl, patched_ptx);

	for (const auto &[name, ptx_and_trampoline_flag] : patched_ptx) {
		const auto &ptx = std::get<0>(ptx_and_trampoline_flag);
		bool added_trampoline = std::get<1>(ptx_and_trampoline_flag);
		const auto &compiled_elf = compiled_ptx.at(name);
		auto sha256_string =
			sha256(compiled_elf.data(), compiled_elf.size());
		if (auto itr = module_pool->find(sha256_string);
		    itr != module_pool->end()) {
			SPDLOG_INFO("Module {} found in cache", name);
			ptxs.push_back(itr->second);
		} else {
			CUmodule module;
			SPDLOG_INFO("Loading module: {}, not found in cache",
				    name);
			char error_buf[8192] = { 0 }, info_buf[8192] = { 0 };
			CUjit_option options[] = {
				CU_JIT_INFO_LOG_BUFFER,
				CU_JIT_INFO_LOG_BUFFER_SIZE_BYTES,
				CU_JIT_ERROR_LOG_BUFFER,
				CU_JIT_ERROR_LOG_BUFFER_SIZE_BYTES
			};
			void *option_values[] = {
				(void *)info_buf, (void *)std::size(info_buf),
				(void *)error_buf, (void *)std::size(error_buf)
			};
			if (auto err = cuModuleLoadDataEx(
				    &module, compiled_elf.data(),
				    std::size(options), options, option_values);
			    err != CUDA_SUCCESS) {
				SPDLOG_ERROR("Unable to compile module {}: {}",
					     name, (int)err);
				SPDLOG_ERROR("Info: {}", info_buf);
				SPDLOG_ERROR("Error: {}", error_buf);
				throw std::runtime_error(
					"Unable to compile module");
			}
			if (added_trampoline) {
				CUdeviceptr const_data_ptr, map_basic_info_ptr;
				size_t const_data_size, map_basic_info_size;
				SPDLOG_INFO(
					"Copying trampoline data to device");
				CUDA_DRIVER_CHECK_EXCEPTION(
					cuModuleGetGlobal(&const_data_ptr,
							  &const_data_size,
							  module, "constData"),
					"Unable to get pointer of constData");
				SPDLOG_INFO(
			"constData symbol device_ptr={:x} size={} shared_mem_ptr={:x}",
			(uintptr_t)const_data_ptr, const_data_size,
			(uintptr_t)impl.shared_mem_ptr);
		CUDA_DRIVER_CHECK_EXCEPTION(
					cuModuleGetGlobal(&map_basic_info_ptr,
							  &map_basic_info_size,
							  module, "map_info"),
					"Unable to get pointer of map_info");
				SPDLOG_INFO("map_info symbol device_ptr={:x} size={}",
			    (uintptr_t)map_basic_info_ptr, map_basic_info_size);
		CUDA_DRIVER_CHECK_EXCEPTION(
					cuMemcpyHtoD(const_data_ptr,
						     &impl.shared_mem_ptr,
						     const_data_size),
					"Unable to copy constData pointer to device");
				CUDA_DRIVER_CHECK_EXCEPTION(
					cuMemcpyHtoD(map_basic_info_ptr,
						     impl.map_basic_info->data(),
						     map_basic_info_size),
					"Unable to copy constData pointer to device");
				if (!write_trampoline_pid_tgid(module))
					SPDLOG_DEBUG(
						"__bpftime_pid_tgid not written: the host answers bpf_get_current_pid_tgid");
				SPDLOG_INFO("Trampoline data copied");
			}
			auto ptr = std::make_shared<ptx_in_module>(module);
			module_pool->insert(std::make_pair(sha256_string, ptr));
			ptxs.push_back(ptr);
			SPDLOG_INFO("Loaded module: {}", name);
		}
	}
	ptx_loaded = true;
}

} // namespace bpftime::attach
