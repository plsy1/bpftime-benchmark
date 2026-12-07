/* Probes the optimization checks need beyond ../srec/pt_mo5.bpf.c
 * (results gpu/opt-plan-20261207, RULES-ok.md, 2026-12-07). One kernel
 * (PT_KNAME), every thread.
 *   -DOK_PROBE=1  "mo1530l": thread-local map (1530) whose exit uses the value:
 *                 the entry stores a constant 8-B value, the exit loads it and,
 *                 only if it differs, adds 1 to a check sum array (never taken
 *                 when the value is carried correctly; the check's count must
 *                 stay 0)
 *   -DOK_PROBE=2  "mo1531k": sum array (1531) of 16 entries, the exit adds 1 to
 *                 key threadIdx.x & 15 (on both kernels a warp's lanes 0-15 and
 *                 16-31 share the keys 0-15) */
#include "../tools/pt_common.h"
#ifndef OK_PROBE
#error "OK_PROBE"
#endif
#define MO_VAL 0x0123456789abcdefULL
#if OK_PROBE == 1
struct { __uint(type, MT_THREAD_LOCAL); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } m SEC(".maps");
struct { __uint(type, MT_SUM); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } m_chk SEC(".maps");
static __always_inline int on_entry(u32 k)
{
	(void)k;
	u32 k0 = 0;
	u64 *c = bpf_map_lookup_elem(&m, &k0);
	if (c)
		*c = MO_VAL;
	return 0;
}
static __always_inline int on_exit(u32 k)
{
	(void)k;
	u32 k0 = 0;
	u64 *c = bpf_map_lookup_elem(&m, &k0);
	if (!c)
		return 0;
	if (*c != MO_VAL) {
		u32 z = 0;
		u64 *e = bpf_map_lookup_elem(&m_chk, &z);
		if (e)
			__sync_fetch_and_add(e, 1);
	}
	return 0;
}
#define DEF(fn, kidx, kname) \
	SEC("kprobe/" kname) int cuda__in_##fn() { return on_entry(kidx); } \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return on_exit(kidx); }
#elif OK_PROBE == 2
struct { __uint(type, MT_SUM); __uint(max_entries, 16); __type(key, u32); __type(value, u64); } m SEC(".maps");
static __always_inline int on_exit(u32 k)
{
	(void)k;
	u64 tx, ty, tz;
	bpf_get_thread_idx(&tx, &ty, &tz);
	u32 key = (u32)(tx & 15);
	u64 *c = bpf_map_lookup_elem(&m, &key);
	if (c)
		__sync_fetch_and_add(c, 1);
	return 0;
}
#define DEF(fn, kidx, kname) \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return on_exit(kidx); }
#else
#error "OK_PROBE: 1 or 2"
#endif
PT_PAIRS(DEF)
char LICENSE[] SEC("license") = "GPL";
