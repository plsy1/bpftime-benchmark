#ifndef _BPFTIME_NV_MODULE_CACHE_HPP
#define _BPFTIME_NV_MODULE_CACHE_HPP

// A disk cache of compiled patched modules (cubins), kept across process
// starts: compiling a large patched module costs tens of seconds at every
// start (FAISS k-selection: 68 s for 5.4 MB of PTX). On by default, like the
// CUDA driver's own JIT cache. No CUDA in this unit; nothing here throws.
//
// Environment: BPFTIME_CUDA_MODULE_CACHE=0 turns it off;
// BPFTIME_CUDA_MODULE_CACHE_DIR sets the directory (default
// $XDG_CACHE_HOME/bpftime/cuda-modules, else ~/.cache/bpftime/cuda-modules);
// BPFTIME_CUDA_MODULE_CACHE_MAX_MB caps the entries' total (default 1024; a
// store that would pass it is skipped).

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bpftime
{
namespace attach
{
namespace module_cache
{

struct config {
	bool enabled = false;
	std::string dir;
	uint64_t max_bytes = 0;
};

// Reads the environment (no setenv). Disabled when the directory cannot be
// named (no HOME and no other setting).
config config_from_env();

// sha256 (hex) over everything that changes the generated code: a format
// tag, the PTX as compiled, the SM architecture, every compile option, the
// compiler's version and the compiler library's identity.
std::string key(const std::string &ptx, const std::string &sm_arch,
		const std::vector<std::string> &options, unsigned major,
		unsigned minor, const std::string &compiler_identity);

// "<path> <size> <mtime ns>" of a file, or the path alone if it cannot be
// stat'ed.
std::string file_identity(const std::string &path);

// The entry for a key, only if the directory and the file belong to the
// effective user, are not group- or other-writable, the file is a regular
// file (not a link) and its size, magic and sha256 check. Otherwise nullopt.
std::optional<std::vector<uint8_t>> lookup(const config &cfg,
					   const std::string &key);

// Writes the entry (a new file, then rename onto <key>.cubin). Creates a
// missing directory with mode 0700. False when skipped or on any error.
bool store(const config &cfg, const std::string &key,
	   const std::vector<uint8_t> &cubin);

} // namespace module_cache
} // namespace attach
} // namespace bpftime

#endif
