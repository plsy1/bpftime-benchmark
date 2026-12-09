/* RULES-s5.md, commit 2's end-to-end check (2026-12-10): a 1533 probe whose exit looks key 0 up
 * and, when it is missing, inserts it (BPF_NOEXIST) and looks it up again, then adds 1. Key 0 is
 * a constant: the routing gives it a word, unbound at patch time (no prefill); the first
 * delivery after the GPU insert finds it live and binds the word. Kernel set as pt_common.h. */
#include "../tools/pt_common.h"
struct { __uint(type, MT_DEV_HASH); __uint(max_entries, 64); __type(key, u32); __type(value, u64); } m SEC(".maps");
struct { __uint(type, BPF_MAP_TYPE_ARRAY); __uint(max_entries, 16); __type(key, u32); __type(value, u64); } m_st SEC(".maps");
static __always_inline int on_exit(u32 k)
{
	(void)k;
	u32 k0 = 0;
	u64 *c = bpf_map_lookup_elem(&m, &k0);
	if (!c) {
		u64 z = 0;
		bpf_map_update_elem(&m, &k0, &z, BPF_NOEXIST);
		c = bpf_map_lookup_elem(&m, &k0);
		if (!c)
			return 0;
	}
	__sync_fetch_and_add(c, 1);
	return 0;
}
#define DEF(fn, kidx, kname) \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return on_exit(kidx); }
PT_PAIRS(DEF)
char LICENSE[] SEC("license") = "GPL";
