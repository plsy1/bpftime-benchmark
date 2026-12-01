/* Minimal record probe for the map's own cost (2026-12-01, RULES-rcost.md).
 * One exit probe per kernel; a constant 16-B record built on the stack.
 *   -DRC_RATE=RC_THREAD every thread, RC_WARP lane 0 only
 *   -DRC_MODE=RC_NONE  helper 25 behind a branch never taken (lane is never 99)
 *             RC_CALL  helper 25 called on every passing thread; its body is
 *                      replaced by PTX override (make_rc_ovr.py): ret / drop /
 *                      kept1 / kept8
 * The 1527 map only gives the call a map to name: no override item writes it. */
#include "../tools/pt_common.h"

#define RC_THREAD 1
#define RC_WARP 2
#define RC_NONE 1
#define RC_CALL 2
#ifndef RC_RATE
#define RC_RATE RC_THREAD
#endif
#ifndef RC_MODE
#error "RC_MODE"
#endif

static const u64 (*bpf_get_lane_id)(void) = (void *)511;

struct rec_value { char b[16]; };
struct {
	__uint(type, 1527);
	__uint(max_entries, 16);
	__type(key, u32);
	__type(value, struct rec_value);
} rb SEC(".maps");

static __always_inline int probe(u32 k)
{
	(void)k;
	u64 lane = bpf_get_lane_id();
#if RC_RATE == RC_WARP
	if (lane != 0)
		return 0;
#endif
	u64 rec[2];
	rec[0] = 0x0123456789abcdefULL;
	rec[1] = 0x1122334455667788ULL;
	u64 ret = 0;
#if RC_MODE == RC_NONE
	if (lane == 99)
#endif
		ret = bpf_perf_event_output(NULL, &rb, 0, rec, sizeof(rec));
	return (int)ret;
}

#define DEF(fn, kidx, kname) \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return probe(kidx); }
PT_PAIRS(DEF)
char LICENSE[] SEC("license") = "GPL";
