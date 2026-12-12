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
};

// Per entry function, from the PTX compiler's verbose info log (the text
// ptxas -v prints: "Compiling entry function '<name>'", "<n> bytes spill
// stores", "Used <n> registers").
std::map<std::string, entry_usage> parse_info_log(const std::string &log);

// Register groups of 8 per thread (the allocation unit on sm_80-sm_89).
inline int register_groups(int registers)
{
	return (registers + 7) / 8;
}

// A patched kernel needs a cap when it takes more groups than the original.
inline bool needs_cap(int patched, int original)
{
	return original > 0 && patched > 0 &&
	       register_groups(patched) > register_groups(original);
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
