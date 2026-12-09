/* Minimal probes for the five prototype maps (RULES-srec.md part 2,
 * 2026-12-03): ../rcost/pt_mo.bpf.c plus 1534.
 *            1534 record stream: the exit writes one 8-B record
 *                 (bpf_perf_event_output, the map's value size 8)
 * Original header: minimal probes for each prototype map's own cost
 * (RULES-rcost.md addendum 3, 2026-12-02): one operation, constant key 0,
 * every thread, on one kernel.
 *   -DMO_MAP=1530 thread-local area: the entry stores a constant 8-B value, the
 *                 exit loads it and compares (entry and exit probes)
 *            1531 sum array: the exit adds 1 to key 0 (result unused)
 *            1532 device per-thread array: the exit adds 1 to the thread's own key 0
 *            1533 device hash map: the exit looks up key 0 (prefilled by the
 *                 loader) and adds 1 to its value (result unused)
 * Kernel sets as pt_common.h (PT_SET_*). */
#include "../tools/pt_common.h"
#ifndef MO_MAP
#error "MO_MAP"
#endif
#define MO_VAL 0x0123456789abcdefULL
#if MO_MAP == 1530
struct { __uint(type, MT_THREAD_LOCAL); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } m SEC(".maps");
#elif MO_MAP == 1531
struct { __uint(type, MT_SUM); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } m SEC(".maps");
#elif MO_MAP == 1532
struct { __uint(type, MT_DEV_PERTHREAD); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } m SEC(".maps");
#elif MO_MAP == 1533
struct { __uint(type, MT_DEV_HASH); __uint(max_entries, MO_HASH_MAX); __type(key, u32); __type(value, u64); } m SEC(".maps");
struct { __uint(type, BPF_MAP_TYPE_ARRAY); __uint(max_entries, 16); __type(key, u32); __type(value, u64); } m_st SEC(".maps");
#elif MO_MAP == 1534
struct { __uint(type, 1534); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } m SEC(".maps");
#else
#error "MO_MAP: 1530-1534"
#endif

static __always_inline int on_exit(u32 k)
{
	(void)k;
#if MO_MAP == 1534
	u64 v = MO_VAL;
	return (int)bpf_perf_event_output(NULL, &m, 0, &v, sizeof(v));
#endif
	u32 k0 = 0;
	u64 *c = bpf_map_lookup_elem(&m, &k0);
	if (!c)
		return 0;
#if MO_MAP == 1530
	return *c == MO_VAL ? 0 : 1;
#elif MO_MAP == 1532
	*c += 1;
	return 0;
#else
	__sync_fetch_and_add(c, 1);
	return 0;
#endif
}
#if MO_MAP == 1530
static __always_inline int on_entry(u32 k)
{
	(void)k;
	u32 k0 = 0;
	u64 *c = bpf_map_lookup_elem(&m, &k0);
	if (c)
		*c = MO_VAL;
	return 0;
}
#define DEF(fn, kidx, kname) \
	SEC("kprobe/" kname) int cuda__in_##fn() { return on_entry(kidx); } \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return on_exit(kidx); }
#else
#define DEF(fn, kidx, kname) \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return on_exit(kidx); }
#endif
PT_PAIRS(DEF)
char LICENSE[] SEC("license") = "GPL";
