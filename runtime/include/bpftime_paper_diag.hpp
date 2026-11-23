// Paper diagnostics (ladder/odiag-4708f409). Each switch is read once from the
// environment; with every switch unset the runtime behaves exactly as stock
// official bpftime. Counters record how often a new path ran and are printed at
// exit when BPFTIME_DIAG_REPORT=1.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

namespace bpftime::paper_diag
{
struct flags_t {
	bool no_pin, cache_uidgid, cache_pidtid, noop_output, report;
};

inline bool env_on(const char *name)
{
	const char *v = std::getenv(name);
	return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
}

inline const flags_t &flags()
{
	static const flags_t f = { env_on("BPFTIME_DIAG_NO_PIN"),
				   env_on("BPFTIME_DIAG_CACHE_UIDGID"),
				   env_on("BPFTIME_DIAG_CACHE_PIDTID"),
				   env_on("BPFTIME_DIAG_NOOP_OUTPUT"),
				   env_on("BPFTIME_DIAG_REPORT") };
	return f;
}

struct counters_t {
	std::atomic<uint64_t> no_pin{ 0 }, uidgid_hit{ 0 }, uidgid_fill{ 0 },
		pidtid_hit{ 0 }, pidtid_fill{ 0 }, noop_output{ 0 };
	~counters_t()
	{
		if (!flags().report)
			return;
		std::fprintf(stderr,
			     "[paper-diag] pid=%d no_pin=%lu uidgid_hit=%lu "
			     "uidgid_fill=%lu pidtid_hit=%lu pidtid_fill=%lu "
			     "noop_output=%lu flags=%d%d%d%d\n",
			     (int)getpid(), (unsigned long)no_pin.load(),
			     (unsigned long)uidgid_hit.load(),
			     (unsigned long)uidgid_fill.load(),
			     (unsigned long)pidtid_hit.load(),
			     (unsigned long)pidtid_fill.load(),
			     (unsigned long)noop_output.load(), flags().no_pin,
			     flags().cache_uidgid, flags().cache_pidtid,
			     flags().noop_output);
	}
};

inline counters_t &counters()
{
	static counters_t c;
	return c;
}
} // namespace bpftime::paper_diag
