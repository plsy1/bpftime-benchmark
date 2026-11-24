#ifndef _BPFTIME_PRODUCER_IDENTITY_HPP
#define _BPFTIME_PRODUCER_IDENTITY_HPP
#include <cstdint>
#include <unistd.h>

extern "C" uint64_t bpftime_identity_epoch;

// Kernel change notification (BPFTIME_SECCOMP_NOTIFY=1 with careful mode; see
// runtime/agent/kernel_notify.c). A seccomp filter sends the calls that change
// a thread's identity, credentials or name to a supervisor process, which
// writes this block (process_vm_writev) before letting the call continue:
// `epoch` is bumped on every such call; `uncached` is set for good after a
// CLONE_VM clone without CLONE_SETTLS (TLS shared with the child) or an
// execve, and `vfork_pending` counts vfork-like children not yet gone. Only
// the supervisor writes it; zero (no effect) when the mode is off. Caches are
// valid while their stored epoch equals bpftime_identity_epoch (or the comm or
// credential generation) plus `epoch`.
struct bpftime_kernel_notify_state {
	uint64_t epoch;
	uint32_t uncached;
	uint32_t vfork_pending;
};
extern "C" bpftime_kernel_notify_state bpftime_kernel_notify;
extern "C" bool bpftime_kernel_notify_active;
static inline uint64_t bpftime_kernel_notify_epoch()
{
	return __atomic_load_n(&bpftime_kernel_notify.epoch, __ATOMIC_ACQUIRE);
}
static inline bool bpftime_kernel_notify_uncached()
{
	return __atomic_load_n(&bpftime_kernel_notify.uncached, __ATOMIC_ACQUIRE) |
	       __atomic_load_n(&bpftime_kernel_notify.vfork_pending,
			       __ATOMIC_ACQUIRE);
}

// Dnext careful mode (BPFTIME_CAREFUL=1, read once at load: nginx clears its
// workers' environment, which inherit this). Off (the default), Tern behaves
// as before and the agent's careful interposers only forward to libc. On, the
// interposers (runtime/agent/careful_hooks.c) keep the per-thread caches of
// identity (pid, tid) and comm correct across the libc calls that change them:
// vfork, _Fork, clone, posix_spawn(p), pidfd_spawn(p), system, popen;
// prctl(PR_SET_NAME), pthread_setname_np. Changes made by raw system calls
// bypassing libc (including syscall(2)), and writes to
// /proc/<pid>/task/<tid>/comm, are not observed.
extern "C" bool bpftime_careful_mode;

// Careful mode, called by the agent's interposers (careful_hooks.c; C, so
// that libc's prototypes can be redeclared as aliases) and the helpers. All
// async-signal-safe.
extern "C" {
// Makes every thread's cached identity checked again (an epoch bump).
void bpftime_identity_bump_epoch(void);
// In the child of a raw _Fork (no fork handlers run): this process's pid is
// the child's, and the caches are cleared as the fork child handler does.
void bpftime_identity_after_raw_fork_child(void);
// The calling thread's TLS is about to be shared with a clone (CLONE_VM
// without CLONE_SETTLS or CLONE_VFORK): neither may cache an identity or a
// comm in it from now on. Permanent for this TLS block.
void bpftime_identity_mark_tls_shared(void);
bool bpftime_identity_tls_shared(void);
// From now on the pid namespace is read on every call (after a
// CLONE_NEWPID|CLONE_VM clone, which shares the cache across namespaces).
void bpftime_identity_disable_pid_namespace_cache(void);
// Careful mode starts with identities uncached; the agent enables the cache
// once it found its interposers bound, or keeps it disabled.
void bpftime_identity_disable_cache(void);
void bpftime_identity_enable_cache(void);
// Nonzero while this thread spawns a child that shares its TLS.
extern __thread unsigned bpftime_careful_spawning;
// Whether the calling thread runs in this process (not in a vfork-like
// child that shares its memory).
bool bpftime_identity_in_own_process(void);
}

namespace bpftime
{
namespace identity_detail
{
// __thread, not thread_local: no TLS wrapper call from other files. One
// object: one TLS address computation in the agent (dlmopen: TLS
// descriptors) for all three fields.
struct identity_cache {
	int pid = -1;
	int64_t tid = -1;
	uint64_t epoch = 0;
};
extern __thread identity_cache cache;
void read_identity(int &pid, int64_t &tid);
} // namespace identity_detail

// The calling thread's (pid, tid): bpf_get_current_pid_tgid, perf output
// shards, ringbuf reservations. getpid() and gettid() are system calls
// (glibc caches neither), so they are kept per thread; the fork child
// handler clears them, and a vfork-like clone (bpftime_identity_epoch, bumped
// by the syscall-trace transformer) makes them checked again. If registering
// the handler failed, they are queried on every call.
// Paper diagnostic (dexact): BPFTIME_DIAG_EXACT=1, read once at load, makes every
// identity read two system calls (getpid, gettid), as official bpftime does.
extern bool bpftime_diag_exact;
int64_t current_thread_id();
inline void current_producer_identity(int &pid, int64_t &tid)
{
	if (__builtin_expect(bpftime_diag_exact, 0)) {
		pid = (int)::getpid();
		tid = current_thread_id();
		return;
	}
	const identity_detail::identity_cache &c = identity_detail::cache;
	if (__builtin_expect(c.pid != -1 &&
				     c.epoch ==
					     __atomic_load_n(&bpftime_identity_epoch,
							     __ATOMIC_RELAXED) +
						     bpftime_kernel_notify_epoch(),
			     1)) {
		pid = c.pid;
		tid = c.tid;
		return;
	}
	identity_detail::read_identity(pid, tid);
}

// The process's pid namespace (inode of /proc/self/ns/pid; unknown: a
// random id with the top bit set, equal to no other process's): pids mean
// something only within it. Cached; cleared in fork children (a child
// forked after unshare(CLONE_NEWPID) is in another one).
uint64_t producer_pid_namespace();

// Uncached.
uint64_t current_pid_namespace();
// The namespace file's inode, or a new random id with the top bit set.
uint64_t pid_namespace_id(const char *ns_path);
int64_t current_thread_id();

// tgkill(pid, tid, 0): alive unless ESRCH (EPERM: alive). Meaningful only
// for a thread of the caller's pid namespace.
bool is_thread_alive(int pid, int64_t tid);
// Exited, by tgkill (ESRCH) or, for a thread-group leader not yet reaped,
// by its state in /proc (Z, X). A file read: not for hot paths.
bool is_thread_gone(int pid, int64_t tid);
} // namespace bpftime

#endif
