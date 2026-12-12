#ifndef _BPFTIME_NV_REG_CAP_HPP
#define _BPFTIME_NV_REG_CAP_HPP

// Register budget of probed kernels (PLAN after L3, step R1). A probe can make
// ptxas give a kernel more registers than the application's own compile did,
// and on this GPU registers are allocated in groups of 8 per thread, so one
// group more can cost a block per SM (llama.cpp tg: 56 -> 64 registers,
// 9 -> 8 blocks, about 3 points of overhead). The agent records the original
// kernel's register count, and when the patched kernel needs more groups it
// compiles the module again with `.maxnreg` on that kernel. Pure text helpers,
// no CUDA; nothing here throws.

#include <map>
#include <string>

namespace bpftime
{
namespace attach
{
namespace reg_cap
{

struct entry_usage {
	int registers = -1;
	int spill_stores = 0;
	int shared = 0; // static shared memory, bytes
};

// Per-SM limits; the agent reads them from the device (Orin's values here).
struct sm_limits {
	int registers = 65536;
	int threads = 1536;
	int blocks = 16;
	int shared = 167936;
	int shared_reserved = 1024; // per block
};

// Per entry function, from the PTX compiler's verbose info log (the text
// ptxas -v prints: "Compiling entry function '<name>'", "<n> bytes spill
// stores", "Used <n> registers, ..., <n> bytes smem").
std::map<std::string, entry_usage> parse_info_log(const std::string &log);

// Register groups of 8 per thread (the allocation unit on sm_80-sm_89).
inline int register_groups(int registers)
{
	return (registers + 7) / 8;
}

// More register groups than the original (the first form's whole test; now
// only a precondition).
inline bool needs_cap(int patched, int original)
{
	return original > 0 && patched > 0 &&
	       register_groups(patched) > register_groups(original);
}

// Resident blocks per SM for a kernel: the least of registers (allocated per
// warp in groups of 8 per thread, sm_80-sm_89), warps, blocks and shared
// memory. 0 for an unknown block size.
int blocks_per_sm(const sm_limits &lim, int registers, int threads,
		  int shared);

// The block size a kernel declares (.maxntid or .reqntid, the product of its
// dimensions); 0 when it declares none.
int declared_threads(const std::string &ptx, const std::string &kernel);

// R1b: cap only if the patched registers give fewer blocks per SM than the
// original's at the declared block size (none declared: no cap).
inline bool cap_helps(const sm_limits &lim, int patched, int original,
		      int threads, int shared)
{
	return threads > 0 && needs_cap(patched, original) &&
	       blocks_per_sm(lim, patched, threads, shared) <
		       blocks_per_sm(lim, original, threads, shared);
}

// The PTX with `.maxnreg n` on the entry `kernel` (inserted after its
// parameter list; an existing `.maxnreg` is lowered to n, never raised).
// Unchanged, and `found` false, when the entry is not there.
std::string with_maxnreg(const std::string &ptx, const std::string &kernel,
			 int n, bool *found = nullptr);

} // namespace reg_cap
} // namespace attach
} // namespace bpftime

#endif
