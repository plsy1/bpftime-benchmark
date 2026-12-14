#define BPF_NO_GLOBAL_DATA
#include <vmlinux.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>

#define BPF_MAP_TYPE_GPU_ARRAY_MAP 1503
#define BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP 1513

static const u64 (*bpf_get_globaltimer)(void) = (void *)502;
static const u64 (*bpf_get_block_idx)(u64 *x, u64 *y, u64 *z) = (void *)503;
static const u64 (*bpf_get_thread_idx)(u64 *x, u64 *y, u64 *z) = (void *)505;

// ll-port: the host writes each launch time into a CPU ring buffer; the device writes each
// start time (globaltimer) into the record stream (1534). The loader pairs them in order.
struct {
	__uint(type, BPF_MAP_TYPE_RINGBUF);
	__uint(max_entries, 1 << 20);
} host_ts SEC(".maps");

struct {
	__uint(type, 1534); /* our record stream */
	__uint(max_entries, 1);
	__type(key, u32);
	__type(value, u64);
} dev_start SEC(".maps");

// clock_offset[0] = globaltimer - CLOCK_MONOTONIC, written by the loader.
struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 32);
	__type(key, u32);
	__type(value, s64);
} clock_offset SEC(".maps");

struct host_target {
	u64 launch_vaddr;
	u64 kernel_vaddr;
	u64 valid;
	u64 handle; /* A2 */
};

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 1);
	__type(key, u32);
	__type(value, struct host_target);
} host_target SEC(".maps");

// The same filter as gpu_ext's (host_target is written by the loader).
SEC("uprobe")
int BPF_KPROBE(uprobe_cuda_launch, const void *func)
{
	u32 target_key = 0;
	struct host_target *target;
	u64 launch_ip, delta, expected;

	target = bpf_map_lookup_elem(&host_target, &target_key);
	launch_ip = bpf_get_func_ip(ctx);
	if (!target || !target->valid || !launch_ip)
		return 0;
	if (target->kernel_vaddr >= target->launch_vaddr) {
		delta = target->kernel_vaddr - target->launch_vaddr;
		if (delta > ~launch_ip)
			return 0;
		expected = launch_ip + delta;
	} else {
		delta = target->launch_vaddr - target->kernel_vaddr;
		if (launch_ip < delta)
			return 0;
		expected = launch_ip - delta;
	}
	// A2: CUDA 13 passes the stub's kernel handle (its static __handle) as arg 0; expected is
	// the address of __handle, its value is read once and kept in the map.
	if (!target->handle) {
		u64 handle = 0;
		if (bpf_probe_read_user(&handle, sizeof(handle), (const void *)expected) || !handle)
			return 0;
		target->handle = handle;
	}
	if ((u64)func != target->handle)
		return 0;

	u32 key = 0;
	u64 ts = bpf_ktime_get_ns();
	s64 *offset_ptr = bpf_map_lookup_elem(&clock_offset, &key);
	if (offset_ptr)
		ts = ts + (u64)*offset_ptr;
	bpf_ringbuf_output(&host_ts, &ts, sizeof(ts), 0);
	return 0;
}
SEC("kprobe/_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib")
int cuda__probe()
{
	u64 block_x, block_y, block_z;
	u64 thread_x, thread_y, thread_z;

	bpf_get_block_idx(&block_x, &block_y, &block_z);
	bpf_get_thread_idx(&thread_x, &thread_y, &thread_z);
	if (block_x || block_y || block_z || thread_x || thread_y || thread_z)
		return 0;
	u64 gpu_ts = bpf_get_globaltimer();
	bpf_perf_event_output(NULL, &dev_start, 0, &gpu_ts, sizeof(gpu_ts));
	return 0;
}

char LICENSE[] SEC("license") = "GPL";
