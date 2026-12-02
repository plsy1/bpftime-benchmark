#ifndef BPFTIME_SHM_CPP_H
#define BPFTIME_SHM_CPP_H

#include "bpftime_config.hpp"
#include <boost/interprocess/interprocess_fwd.hpp>
#include <cstddef>
#include <boost/interprocess/containers/vector.hpp>
#include <boost/interprocess/allocators/allocator.hpp>
#include <boost/interprocess/managed_shared_memory.hpp>
#include <boost/interprocess/smart_ptr/unique_ptr.hpp>
#include <boost/interprocess/containers/string.hpp>
#include <cstdint>
#include <functional>
#if __linux__
#include <linux/types.h>
#include <sys/epoll.h>
#elif __APPLE__
#include "bpftime_epoll.h"
#endif

extern "C" {
struct ebpf_inst;
}

namespace bpftime
{

struct bpf_map_attr {
	int type = 0;
	uint32_t key_size = 0;
	uint32_t value_size = 0;
	uint32_t max_ents = 0;
	uint64_t flags = 0;
	uint32_t ifindex = 0;
	uint32_t btf_vmlinux_value_type_id = 0;
	uint32_t btf_id = 0;
	uint32_t btf_key_type_id = 0;
	uint32_t btf_value_type_id = 0;
	uint64_t map_extra = 0;

	// additional fields for bpftime only
	uint32_t kernel_bpf_map_id = 0;
	// Default maximum GPU "thread" count used when sizing GPU maps.
	// A smaller default keeps shared memory usage reasonable; users can
	// override via BPFTIME_MAP_GPU_THREAD_COUNT when needed.
	uint64_t gpu_thread_count = 1024;
};

enum class bpf_event_type {
	PERF_TYPE_HARDWARE = 0,
	PERF_TYPE_SOFTWARE = 1,
	PERF_TYPE_TRACEPOINT = 2,
	PERF_TYPE_HW_CACHE = 3,
	PERF_TYPE_RAW = 4,
	PERF_TYPE_BREAKPOINT = 5,

	// custom types
	BPF_TYPE_UPROBE = 6,
	BPF_TYPE_URETPROBE = 7,
	BPF_TYPE_KPROBE = 8,
	BPF_TYPE_KRETPROBE = 9,

	BPF_TYPE_UPROBE_OVERRIDE = 1008,
	BPF_TYPE_UREPLACE = 1009,
};

#define KERNEL_USER_MAP_OFFSET 1000

const int GPU_MAP_OFFSET = 1500;

enum class bpf_map_type {
	BPF_MAP_TYPE_UNSPEC,
	BPF_MAP_TYPE_HASH,
	BPF_MAP_TYPE_ARRAY,
	BPF_MAP_TYPE_PROG_ARRAY,
	BPF_MAP_TYPE_PERF_EVENT_ARRAY,
	BPF_MAP_TYPE_PERCPU_HASH,
	BPF_MAP_TYPE_PERCPU_ARRAY,
	BPF_MAP_TYPE_STACK_TRACE,
	BPF_MAP_TYPE_CGROUP_ARRAY,
	BPF_MAP_TYPE_LRU_HASH,
	BPF_MAP_TYPE_LRU_PERCPU_HASH,
	BPF_MAP_TYPE_LPM_TRIE,
	BPF_MAP_TYPE_ARRAY_OF_MAPS,
	BPF_MAP_TYPE_HASH_OF_MAPS,
	BPF_MAP_TYPE_DEVMAP,
	BPF_MAP_TYPE_SOCKMAP,
	BPF_MAP_TYPE_CPUMAP,
	BPF_MAP_TYPE_XSKMAP,
	BPF_MAP_TYPE_SOCKHASH,
	BPF_MAP_TYPE_CGROUP_STORAGE_DEPRECATED,
	/* BPF_MAP_TYPE_CGROUP_STORAGE is available to bpf programs
	 * attaching to a cgroup. The newer BPF_MAP_TYPE_CGRP_STORAGE is
	 * available to both cgroup-attached and other progs and
	 * supports all functionality provided by
	 * BPF_MAP_TYPE_CGROUP_STORAGE. So mark
	 * BPF_MAP_TYPE_CGROUP_STORAGE deprecated.
	 */
	BPF_MAP_TYPE_CGROUP_STORAGE = BPF_MAP_TYPE_CGROUP_STORAGE_DEPRECATED,
	BPF_MAP_TYPE_REUSEPORT_SOCKARRAY,
	BPF_MAP_TYPE_PERCPU_CGROUP_STORAGE,
	BPF_MAP_TYPE_QUEUE,
	BPF_MAP_TYPE_STACK,
	BPF_MAP_TYPE_SK_STORAGE,
	BPF_MAP_TYPE_DEVMAP_HASH,
	BPF_MAP_TYPE_STRUCT_OPS,
	BPF_MAP_TYPE_RINGBUF,
	BPF_MAP_TYPE_INODE_STORAGE,
	BPF_MAP_TYPE_TASK_STORAGE,
	BPF_MAP_TYPE_BLOOM_FILTER,
	BPF_MAP_TYPE_USER_RINGBUF,
	BPF_MAP_TYPE_CGRP_STORAGE,

	BPF_MAP_TYPE_KERNEL_USER_HASH =
		KERNEL_USER_MAP_OFFSET + BPF_MAP_TYPE_HASH,
	BPF_MAP_TYPE_KERNEL_USER_ARRAY =
		KERNEL_USER_MAP_OFFSET + BPF_MAP_TYPE_ARRAY,
	BPF_MAP_TYPE_KERNEL_USER_PERCPU_ARRAY =
		KERNEL_USER_MAP_OFFSET + BPF_MAP_TYPE_PERCPU_ARRAY,
	BPF_MAP_TYPE_KERNEL_USER_PERF_EVENT_ARRAY =
		KERNEL_USER_MAP_OFFSET + BPF_MAP_TYPE_PERF_EVENT_ARRAY,

	BPF_MAP_TYPE_GPU_HASH_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_HASH,
	// GPU maps using cuMemAlloc + CUDA IPC (for x86 with IPC support)
	BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY,
	BPF_MAP_TYPE_GPU_ARRAY_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 1,
	BPF_MAP_TYPE_GPU_KERNEL_SHARED_ARRAY_MAP =
		GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 2,
	BPF_MAP_TYPE_GPU_RINGBUF_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_RINGBUF,

	// GPU maps using boost::interprocess + cudaHostRegister (for Tegra/platforms without IPC)
	BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 10,
	BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 11,

	// Per-thread map model (prototype, proto/map-model). Correctness rests
	// on documented guarantees only: local memory is the thread's own for
	// the kernel's run, atomics are atomic, a kernel's writes are visible
	// after its completion.
	// 1530: each GPU thread's own copy, in its local memory, zeroed when the
	// kernel starts and gone when the thread ends. The CPU sees nothing.
	BPF_MAP_TYPE_GPU_THREAD_LOCAL_ARRAY_MAP =
		GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 28,
	// 1531: u64 counters in device memory, changed by GPU programs with
	// atomic adds only, spread over (SM, lane) shards; the CPU sees each
	// word summed over the shards, delivered by the agent.
	BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 29,
	// 1532: a value per key and thread index (as 1502) in device memory,
	// changed with atomic adds only; the CPU sees the agent's copy.
	BPF_MAP_TYPE_GPU_DEVICE_PER_THREAD_ARRAY_MAP =
		GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 30,
	// 1533: a hash of u32 keys and u64 values that GPU programs look up,
	// add to and insert into (BPF_NOEXIST) without host calls: a key
	// directory and sharded rows in device memory; the CPU sees the
	// agent's delivered mirror (bpf_map/gpu/nv_gpu_device_hash_map.hpp).
	BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP =
		GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 31,
	// 1534: records of bpf_perf_event_output, written by GPU programs
	// into device buffers without host calls; the agent of the one
	// process that owns the map moves them into a queue in the shared
	// segment, which one consumer reads with
	// bpftime_syscall_server__poll_gpu_stream; status words through
	// lookups (bpf_map/gpu/nv_gpu_record_stream_map.hpp).
	BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP =
		GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 32,

	BPF_MAP_TYPE_MAX = 2048,
};

// On a GPU without CUDA IPC (integrated GPUs such as Jetson: cuIpcGetMemHandle
// is CUDA_ERROR_NOT_SUPPORTED), the map types that export device memory
// through it are created in host memory instead: the HOST variants, whose
// layouts the device code reads the same way, and for the GPU hash map, whose
// every device operation is a host call, an ordinary hash map.
inline int gpu_map_type_without_cuda_ipc(int type)
{
	switch ((bpf_map_type)type) {
	case bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP:
		return (int)bpf_map_type::BPF_MAP_TYPE_PERGPUTD_ARRAY_HOST_MAP;
	case bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_MAP:
		return (int)bpf_map_type::BPF_MAP_TYPE_GPU_ARRAY_HOST_MAP;
	case bpf_map_type::BPF_MAP_TYPE_GPU_HASH_MAP:
		return (int)bpf_map_type::BPF_MAP_TYPE_HASH;
	default:
		return type;
	}
}

enum class shm_open_type {
	SHM_REMOVE_AND_CREATE,
	SHM_OPEN_ONLY,
	SHM_NO_CREATE,
	SHM_CREATE_OR_OPEN,
	SHM_CREATE_ONLY,
};

enum class bpf_prog_type {
	BPF_PROG_TYPE_UNSPEC,
	BPF_PROG_TYPE_SOCKET_FILTER,
	BPF_PROG_TYPE_KPROBE,
	BPF_PROG_TYPE_SCHED_CLS,
	BPF_PROG_TYPE_SCHED_ACT,
	BPF_PROG_TYPE_TRACEPOINT,
	BPF_PROG_TYPE_XDP,
	BPF_PROG_TYPE_PERF_EVENT,
	BPF_PROG_TYPE_CGROUP_SKB,
	BPF_PROG_TYPE_CGROUP_SOCK,
	BPF_PROG_TYPE_LWT_IN,
	BPF_PROG_TYPE_LWT_OUT,
	BPF_PROG_TYPE_LWT_XMIT,
	BPF_PROG_TYPE_SOCK_OPS,
	BPF_PROG_TYPE_SK_SKB,
	BPF_PROG_TYPE_CGROUP_DEVICE,
	BPF_PROG_TYPE_SK_MSG,
	BPF_PROG_TYPE_RAW_TRACEPOINT,
	BPF_PROG_TYPE_CGROUP_SOCK_ADDR,
	BPF_PROG_TYPE_LWT_SEG6LOCAL,
	BPF_PROG_TYPE_LIRC_MODE2,
	BPF_PROG_TYPE_SK_REUSEPORT,
	BPF_PROG_TYPE_FLOW_DISSECTOR,
	BPF_PROG_TYPE_CGROUP_SYSCTL,
	BPF_PROG_TYPE_RAW_TRACEPOINT_WRITABLE,
	BPF_PROG_TYPE_CGROUP_SOCKOPT,
	BPF_PROG_TYPE_TRACING,
	BPF_PROG_TYPE_STRUCT_OPS,
	BPF_PROG_TYPE_EXT,
	BPF_PROG_TYPE_LSM,
	BPF_PROG_TYPE_SK_LOOKUP,
	BPF_PROG_TYPE_SYSCALL, /* a program that can execute syscalls */
	BPF_PROG_TYPE_NETFILTER,
};

extern const shm_open_type global_shm_open_type;

// Get the runtime config in the shared memory.
// The shared memory should be initialized before calling this function.
// This should be called by the agent side instead of the server side.
const bpftime::runtime_config &bpftime_get_runtime_config();

// Set the runtime config in the shared memory.
void bpftime_set_runtime_config(struct bpftime::runtime_config &&cfg);

// Map ops for register external map types and operations
//
// The map ops will be store in each process, it's not in global shared memory
// Once the map operates on non-builtin map type, it will find the map ops
// in the map ops table and call the corresponding functions.
struct bpftime_map_ops {
	// initialize the map
	int (*alloc_map)(int id, const char *name, bpf_map_attr attr);
	// free the map
	void (*map_free)(int id);
	// lookup the elem
	void *(*elem_lookup)(int id, const void *key, bool from_syscall);
	// update the elem
	long (*elem_update)(int id, const void *key, const void *value,
			    uint64_t flags, bool from_syscall);
	// delete the elem
	long (*elem_delete)(int id, const void *key, bool from_syscall);
	// get the next key
	int (*map_get_next_key)(int id, const void *key, void *next_key,
				bool from_syscall);
};

// register new map ops
//
// External map ops needs the syscall-server is running with the map ops
// enabled.
int bpftime_register_map_ops(int map_type, bpftime_map_ops *ops);

} // namespace bpftime

extern "C" {
// initialize the global shared memory for store bpf progs and maps
void bpftime_initialize_global_shm(bpftime::shm_open_type type);
// destroy the global shared memory data structure
//
// Note: this will NO remove the global shared memory from system
// 	 use bpftime_remove_global_shm() to remove the global shared memory
void bpftime_destroy_global_shm();
// remove the global shared memory from system
void bpftime_remove_global_shm();
// true while the global SHM segment is constructed/mapped; backed by an
// ordinary .bss flag, so it stays readable during process teardown after the
// segment itself has been unmapped. Used to make atexit cleanup teardown-safe.
bool bpftime_global_shm_is_initialized();

// Cached byte offset of the thread-pointer slot in the synthetic
// task_struct; fixed fallback when kernel BTF is unusable, -1 elsewhere.
long bpftime_get_current_task_tpbase_offset() noexcept;

// enable memory protect, e.g. mpk
void bpftime_protect_enable();
// disable memory protect
void bpftime_protect_disable();

// import the global shared memory from json file
int bpftime_import_global_shm_from_json(const char *filename);
// export the global shared memory to json file
int bpftime_export_global_shm_to_json(const char *filename);
// import a hander to global shared memory from json string
int bpftime_import_shm_handler_from_json(int fd, const char *json_string);

// Mirrors the kernel's `enum bpf_attach_type` value for BPF_PERF_EVENT.
// Defined here (rather than pulling in <linux/bpf.h>) so the value has a single
// source usable from the cross-platform shm/handler code, which also builds on
// non-Linux targets.
constexpr __u32 BPFTIME_BPF_PERF_EVENT_ATTACH_TYPE = 41;

/* struct used by BPF_LINK_CREATE command */
struct bpf_link_create_args {
	union {
		__u32 prog_fd; /* eBPF program to attach */
		__u32 map_fd; /* struct_ops to attach */
	};
	union {
		__u32 target_fd; /* object to attach to */
		__u32 target_ifindex; /* target ifindex */
	};
	__u32 attach_type; /* attach type */
	__u32 flags; /* extra flags */
	union {
		__u32 target_btf_id; /* btf_id of target to attach to */
		struct {
			__aligned_u64 iter_info; /* extra bpf_iter_link_info */
			__u32 iter_info_len; /* iter_info length */
		};
		struct {
			/* black box user-provided value passed through
			 * to BPF program at the execution time and
			 * accessible through bpf_get_attach_cookie() BPF helper
			 */
			__u64 bpf_cookie;
		} perf_event;
		struct {
			__u32 flags;
			__u32 cnt;
			__aligned_u64 syms;
			__aligned_u64 addrs;
			__aligned_u64 cookies;
		} kprobe_multi;
		struct {
			/* this is overlaid with the target_btf_id above. */
			__u32 target_btf_id;
			/* black box user-provided value passed through
			 * to BPF program at the execution time and
			 * accessible through bpf_get_attach_cookie() BPF helper
			 */
			__u64 cookie;
		} tracing;
		struct {
			__u32 pf;
			__u32 hooknum;
			__s32 priority;
			__u32 flags;
		} netfilter;
	};
};

// create a bpf link in the global shared memory
//
// @param[fd]: fd is the fd allocated by the kernel. if fd is -1, then the
// function will allocate a new perf event fd.
int bpftime_link_create(int fd, struct bpf_link_create_args *args);

// create a bpf prog in the global shared memory
//
// @param[fd]: fd is the fd allocated by the kernel. if fd is -1, then the
// function will allocate a new perf event fd.
int bpftime_progs_create(int fd, const ebpf_inst *insn, size_t insn_cnt,
			 const char *prog_name, int prog_type);

// create a bpf map in the global shared memory
//
// @param[fd]: fd is the fd allocated by the kernel. if fd is -1, then the
// function will allocate a new perf event fd.
int bpftime_maps_create(int fd, const char *name, bpftime::bpf_map_attr attr);
// duplicate a bpf map in the global shared memory
//
// @param[oldfd]: the fd of the map to be duplicated
// @param[newfd]: the fd of the new map
//
// @return: the fd of the new map
int bpftime_maps_dup(int oldfd, int newfd);
// get the bpf map info from the global shared memory
int bpftime_map_get_info(int fd, bpftime::bpf_map_attr *out_attr,
			 const char **out_name, bpftime::bpf_map_type *type);

// get the map value size from the global shared memory by fd
uint32_t bpftime_map_value_size_from_syscall(int fd);

// use from bpf syscall to get the next key
int bpftime_map_get_next_key(int fd, const void *key, void *next_key);
// use from bpf syscall to lookup the elem
const void *bpftime_map_lookup_elem(int fd, const void *key);
// use from bpf syscall to update the elem
long bpftime_map_update_elem(int fd, const void *key, const void *value,
			     uint64_t flags);
// use from bpf syscall to delete the elem
long bpftime_map_delete_elem(int fd, const void *key);
// Explicit-access-origin variants of the map element shims. from_syscall
// must be true for an intercepted bpf() syscall (subject to the
// BPF_F_RDONLY/BPF_F_WRONLY fd-mode checks) and false for a BPF program
// helper request, including GPU program requests relayed through
// cuda_shared_mem, which are not restricted by those fd flags.
const void *bpftime_map_lookup_elem_with_origin(int fd, const void *key,
						bool from_syscall);
long bpftime_map_update_elem_with_origin(int fd, const void *key,
					 const void *value, uint64_t flags,
					 bool from_syscall);
long bpftime_map_delete_elem_with_origin(int fd, const void *key,
					 bool from_syscall);

// BPF_MAP_FREEZE: 0, or -1 with errno (EBADF not a map, EBUSY frozen).
int bpftime_map_freeze(int fd);
// 1 if `fd` is a frozen map, 0 if not (or not a map).
int bpftime_is_map_frozen(int fd);

// BPF_MAP_LOOKUP_AND_DELETE_ELEM: pops a queue or stack (key unused), or
// removes key's element of a hash, per-CPU hash, LRU hash or stack trace
// map and returns its value.
long bpftime_map_lookup_and_delete_elem(int fd, const void *key, void *value);

// Queue/stack map helper functions for push/pop/peek operations
long bpftime_map_push_elem(int fd, const void *value, uint64_t flags);

long bpftime_map_pop_elem(int fd, void *value);

long bpftime_map_peek_elem(int fd, void *value);

// create uprobe in the global shared memory
//
// @param[fd]: fd is the fd allocated by the kernel. if fd is -1, then the
// function will allocate a new perf event fd.
int bpftime_uprobe_create(int fd, int pid, const char *name, uint64_t offset,
			  bool retprobe, size_t ref_ctr_off);
// create kprobe in the global shared memory
//
// @param[fd]: fd is the fd allocated by the kernel. if fd is -1, then the
// function will allocate a new perf event fd.
int bpftime_kprobe_create(int fd, const char *func_name, uint64_t addr,
			  bool retprobe, size_t ref_ctr_off);
// create tracepoint in the global shared memory
//
// @param[fd]: fd is the fd allocated by the kernel. if fd is -1, then the
// function will allocate a new perf event fd.
int bpftime_tracepoint_create(int fd, int pid, int32_t tp_id);

// enable the perf event
int bpftime_perf_event_enable(int fd);

// disable the perf event
int bpftime_perf_event_disable(int fd);

// find the minimal unused fd in shared memory
// Which is a available handler for bpf related object
int bpftime_find_minimal_unused_fd();

int bpftime_attach_perf_to_bpf(int perf_fd, int bpf_fd);
int bpftime_attach_perf_to_bpf_with_cookie(int perf_fd, int bpf_fd,
					   uint64_t cookie);

int bpftime_add_ringbuf_fd_to_epoll(int ringbuf_fd, int epoll_fd,
				    epoll_data_t extra_data);

int bpftime_add_software_perf_event_fd_to_epoll(int swpe_fd, int epoll_fd,
						epoll_data_t extra_data);

int bpftime_epoll_create();
int bpftime_epoll_create_at(int fd);
void *bpftime_get_ringbuf_consumer_page(int ringbuf_fd);
void *bpftime_get_ringbuf_producer_page(int ringbuf_fd);

int bpftime_poll_from_ringbuf(int rb_fd, void *ctx,
			      int (*cb)(void *, void *, size_t));

int bpftime_is_ringbuf_map(int fd);
int bpftime_is_array_map(int fd);
int bpftime_is_epoll_handler(int fd);
int bpftime_is_perf_event_fd(int fd);
int bpftime_is_prog_fd(int fd);
int bpftime_is_map_fd(int fd);
int bpftime_is_map_referenced_by_prog(int fd);
int bpftime_is_prog_array(int fd);

void *bpftime_get_array_map_raw_data(int fd);

void bpftime_close(int fd);

void *bpftime_ringbuf_reserve(int fd, uint64_t size);
void bpftime_ringbuf_submit(int fd, void *data, int discard);
// With bpf_ringbuf_submit's flags: BPF_RB_NO_WAKEUP, BPF_RB_FORCE_WAKEUP.
void bpftime_ringbuf_submit_flags(int fd, void *data, int discard,
				  uint64_t flags);
// The fd of the ringbuf map a reserved sample belongs to.
int bpftime_ringbuf_record_fd(const void *data);
int bpftime_epoll_wait(int fd, struct epoll_event *out_evts, int max_evt,
		       int timeout);

int bpftime_add_software_perf_event(int cpu, int32_t sample_type,
				    int64_t config);
int bpftime_add_software_perf_event_at(int fd, int cpu, int32_t sample_type,
				       int64_t config);
// The same with the consumer's wakeup settings from its perf_event_attr:
// `watermark` and `wakeup_events` (the union with `wakeup_watermark`).
int bpftime_add_software_perf_event_with_wakeup(int cpu, int32_t sample_type,
						int64_t config, bool watermark,
						uint32_t wakeup);
int bpftime_is_software_perf_event(int fd);
void *bpftime_get_software_perf_event_raw_buffer(int fd, size_t expected_size);
int bpftime_perf_event_output(int fd, const void *buf, size_t sz);
#if __linux__ && BPFTIME_BUILD_WITH_LIBBPF
int bpftime_shared_perf_event_output(int map_fd, const void *buf, size_t sz);
#endif
int bpftime_add_ureplace_or_override(int fd, int pid, const char *name,
				     uint64_t offset, bool is_replace);

int bpftime_get_current_thread_cookie(uint64_t *out);

int bpftime_add_custom_perf_event(int type, const char *attach_argument);
// A batch of the record stream (1534): count records of one epoch, one size
// and one LATE flag, consecutive in the queue; data points to the first
// entry, the entries SLOT = 8 + value_size bytes apart, each its header word
// (epoch << 33 | LATE << 32 | (words - 1) << 24 | slot index) and then the
// record. Valid until the callback returns.
#define BPFTIME_GPU_STREAM_LATE 1u
struct bpftime_gpu_stream_batch {
	uint64_t epoch; // the lap's epoch (the low 31 bits, as the entries)
	uint32_t first_idx; // slot index of the first record
	uint32_t count;
	uint32_t rec_bytes; // 8 * words
	uint32_t flags; // BPFTIME_GPU_STREAM_LATE
	const void *data;
};
#ifdef BPFTIME_ENABLE_CUDA_ATTACH
// Passes every record the GPU published in the GPU ringbuf map to the
// callback; returns the number of records, or -1 if mapfd is not one. A
// record stream map (1534): once per record, the record's own bytes.
int bpftime_poll_gpu_ringbuf_map(int mapfd, void *ctx,
				 void (*)(const void *, uint64_t, void *));
// The record stream's batch poll: the calling process takes the map's
// consumer claim, then hands over batches (at most max_records records; 0:
// no limit), releasing them after each callback (a callback that returns
// non-zero ends the call after its batch); with nothing to read and
// timeout_ms > 0 it waits for the producer's wake-up up to timeout_ms.
// Returns the records handed over, or -1 with errno EBUSY (another live
// consumer) or EINVAL (not a record stream map).
int bpftime_poll_gpu_stream(int mapfd, void *ctx,
			    int (*fn)(void *ctx,
				      const struct bpftime_gpu_stream_batch *),
			    uint64_t max_records, int timeout_ms);
// Gives the calling process's consumer claim of the map back: 0, or -1 with
// errno EINVAL (not a record stream map).
int bpftime_close_gpu_stream(int mapfd);
#endif
int bpftime_add_memfd_handler(const char *name, int flags);
int bpftime_translate_shared_map_type_to_kernel_map_type(int ty);

}

#endif // BPFTIME_SHM_CPP_H
