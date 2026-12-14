// debug (not measured): at __cudaLaunchKernel@plt of libggml-cuda, emit func_ip then arg 0
#include <vmlinux.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
struct {
	__uint(type, BPF_MAP_TYPE_RINGBUF);
	__uint(max_entries, 1 << 20);
} host_ts SEC(".maps");
SEC("uprobe")
int BPF_KPROBE(dbg_launch, const void *func)
{
	u64 ip = bpf_get_func_ip(ctx), a0 = (u64)func;
	bpf_ringbuf_output(&host_ts, &ip, 8, 0);
	bpf_ringbuf_output(&host_ts, &a0, 8, 0);
	return 0;
}
char LICENSE[] SEC("license") = "GPL";
