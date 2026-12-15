/* X4 C5 (RULES-x4): one process with a sum array (1531) and a record stream (1534): the
 * block_sched port (nb/pt_bs.bpf.c) plus a warp-level count in a 1531 map, so both deliveries
 * run and must both advance SYNCS_COVERED through the layer's one sync listener. */
#include "pt_common.h"
static const u64 (*bpf_get_sm_id)(void) = (void *)509;
static const u64 (*bpf_get_lane_id)(void) = (void *)511;
struct rec {
	u64 start;
	u32 elapsed;
	u32 cuid;
};
struct { __uint(type, MT_THREAD_LOCAL); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } start SEC(".maps");
struct { __uint(type, 1534); __uint(max_entries, 1); __type(key, u32); __type(value, struct rec); } block_sched SEC(".maps");
struct { __uint(type, MT_SUM); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } cnt SEC(".maps");
SEC("kprobe/" KN)
int cuda__in()
{
	if (bpf_get_lane_id())
		return 0;
	u32 z = 0;
	u64 *s = bpf_map_lookup_elem(&start, &z);
	if (s)
		*s = bpf_get_globaltimer();
	return 0;
}
SEC("kretprobe/" KN)
int cuda__out()
{
	if (bpf_get_lane_id())
		return 0;
	u32 z = 0;
	u64 *c = bpf_map_lookup_elem(&cnt, &z);
	if (c)
		__sync_fetch_and_add(c, 1);
	u64 *s = bpf_map_lookup_elem(&start, &z);
	if (!s)
		return 0;
	struct rec r;
	r.start = *s;
	r.elapsed = (u32)(bpf_get_globaltimer() - *s);
	r.cuid = (u32)bpf_get_sm_id();
	return bpf_perf_event_output(NULL, &block_sched, 0, &r, sizeof(r));
}
char LICENSE[] SEC("license") = "GPL";
