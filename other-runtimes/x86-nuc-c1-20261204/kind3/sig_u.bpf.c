// Kind-3 safety probe (12-08): uprobe on victim's target(p); bpf_probe_read_user(&w, 8, p); record kind 3,
// a0 = return value, a1 = the word read (0 on a fault), a2 = p. Record layout of e5/harm/src/harm.h.
#include <vmlinux.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
#include "../../bpftime-x86-runs/paper-20261124/e5/harm/src/harm.h"
struct { __uint(type, BPF_MAP_TYPE_HASH); __uint(max_entries, HARM_MAX); __type(key, struct rkey); __type(value, struct rrec); } recs SEC(".maps");
struct { __uint(type, BPF_MAP_TYPE_ARRAY); __uint(max_entries, 2); __type(key, __u32); __type(value, __u64); } stats SEC(".maps");
SEC("uprobe")
int BPF_UPROBE(probe_sig, __u64 p)
{
	struct rrec r = {};
	struct rkey k = {};
	__u64 w = 0;
	long ret = bpf_probe_read_user(&w, 8, (void *)p);
	r.t = bpf_ktime_get_ns();
	r.pid_tgid = bpf_get_current_pid_tgid();
	r.kind = 3;
	r.a0 = (__u64)ret;
	r.a1 = w;
	r.a2 = p;
	k.t = r.t;
	k.pid_tgid = r.pid_tgid;
	__u32 z = 0;
	__u64 *c = bpf_map_lookup_elem(&stats, &z);
	if (c)
		__sync_fetch_and_add(c, 1);
	bpf_map_update_elem(&recs, &k, &r, BPF_ANY);
	return 0;
}
char LICENSE[] SEC("license") = "GPL";
