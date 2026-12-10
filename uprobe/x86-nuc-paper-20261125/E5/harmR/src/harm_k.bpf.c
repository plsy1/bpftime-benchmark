// E5-harm R (12-09): ancestor-cgroup filter so runc's nested container cgroups are recorded.
// E5-harm kernel side. Truth: tracepoints sys_enter_write / sys_enter_execve / sys_enter_openat. Control leg Kc:
// kernel uprobes on libc write / execve / open64. Only tasks in the cgroup whose id is cfg[0] are recorded.
#include <vmlinux.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
#include "harm.h"

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 1);
	__type(key, __u32);
	__type(value, __u64);
} cfg SEC(".maps");

struct {
	__uint(type, BPF_MAP_TYPE_HASH);
	__uint(max_entries, HARM_MAX);
	__type(key, struct rkey);
	__type(value, struct rrec);
} recs SEC(".maps");

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 2);
	__type(key, __u32);
	__type(value, __u64);
} stats SEC(".maps");

static __always_inline void bump(__u32 idx)
{
	__u64 *v = bpf_map_lookup_elem(&stats, &idx);
	if (v)
		__sync_fetch_and_add(v, 1);
}

static __always_inline int in_cgroup(void)
{
	__u32 z = 0;
	__u64 *c = bpf_map_lookup_elem(&cfg, &z);
	return c && *c && bpf_get_current_ancestor_cgroup_id(1) == *c;  /* harmR: the item cgroup is at level 1; nested runc cgroups count */
}

static __always_inline void record(__u64 kind, __u64 a0, __u64 a1, __u64 a2)
{
	struct rrec r = {};
	struct rkey k = {};
	if (!in_cgroup())
		return;
	r.t = bpf_ktime_get_ns();
	r.pid_tgid = bpf_get_current_pid_tgid();
	r.uid_gid = bpf_get_current_uid_gid();
	bpf_get_current_comm(r.comm, sizeof(r.comm));
	r.kind = kind;
	r.a0 = a0;
	r.a1 = a1;
	r.a2 = a2;
	k.t = r.t;
	k.pid_tgid = r.pid_tgid;
	bump(0);
	if (bpf_map_update_elem(&recs, &k, &r, BPF_NOEXIST) != 0)
		bump(1);
}

SEC("tracepoint/syscalls/sys_enter_write")
int truth_write(struct trace_event_raw_sys_enter *ctx)
{
	record(0, ctx->args[0], ctx->args[1], ctx->args[2]);
	return 0;
}

SEC("tracepoint/syscalls/sys_enter_execve")
int truth_exec(struct trace_event_raw_sys_enter *ctx)
{
	record(1, ctx->args[0], ctx->args[1], ctx->args[2]);
	return 0;
}

SEC("tracepoint/syscalls/sys_enter_openat")
int truth_open(struct trace_event_raw_sys_enter *ctx)
{
	record(2, ctx->args[1], ctx->args[2], 0);
	return 0;
}

SEC("uprobe")
int BPF_UPROBE(probe_k_write, __u64 a0, __u64 a1, __u64 a2)
{
	record(0, a0, a1, a2);
	return 0;
}

SEC("uprobe")
int BPF_UPROBE(probe_k_exec, __u64 a0, __u64 a1, __u64 a2)
{
	record(1, a0, a1, a2);
	return 0;
}

SEC("uprobe")
int BPF_UPROBE(probe_k_open, __u64 a0, __u64 a1)
{
	record(2, a0, a1, 0);
	return 0;
}

char LICENSE[] SEC("license") = "GPL";
