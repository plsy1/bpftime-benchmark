#include "producer_identity.hpp"
#include <cstdlib>
namespace bpftime
{
// Read at load: nginx clears the environment of its workers, which inherit this.
bool bpftime_diag_exact = [] {
	const char *e = std::getenv("BPFTIME_DIAG_EXACT");
	return e && e[0] == '1';
}();
} // namespace bpftime
#include "fork_handlers.hpp"
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

extern "C" {
// Bumped by the syscall-trace transformer before a clone that shares the
// calling thread's memory and TLS (vfork, posix_spawn: CLONE_VM without
// CLONE_SETTLS). Such a child runs on the parent thread's cached identity,
// and no fork handler runs for it; identities cached before the bump are
// checked again. Exported for the transformer (agent.version).
__attribute__((visibility("default"))) uint64_t bpftime_identity_epoch = 0;
__attribute__((visibility("default"), aligned(64))) bpftime_kernel_notify_state
	bpftime_kernel_notify = {};
__attribute__((visibility("default"))) bool bpftime_kernel_notify_active = false;

// Dnext careful mode switch (see producer_identity.hpp). `used`: the agent's
// vfork stub reads it from asm, which LTO does not see.
__attribute__((used)) bool bpftime_careful_mode = [] {
	const char *e = getenv("BPFTIME_CAREFUL");
	return e != nullptr && e[0] == '1';
}();
// Careful mode: nonzero while this thread is inside posix_spawn, system,
// popen or a CLONE_VFORK clone. The child shares this TLS, so a refill there
// (a signal handler or a probe between the epoch bump and the clone) must not
// cache the parent's identity or comm for it.
__thread unsigned bpftime_careful_spawning = 0;
}

namespace bpftime
{
namespace identity_detail
{
__thread identity_cache cache;
} // namespace identity_detail
using namespace identity_detail;
namespace
{
// This process's pid, refreshed in fork children only: in a vfork child it
// is still the parent's.
int process_pid = getpid();
// UINT64_MAX: not read yet.
std::atomic<uint64_t> cached_producer_namespace{ UINT64_MAX };
// Careful mode: this thread's TLS is shared with a clone (never reset), and
// "cache nothing" when the careful interposers are not bound.
__thread bool tls_shared = false;
// Careful mode caches identities only after the agent found its interposers
// bound (bpftime_identity_enable_cache); hosts without the agent never do.
std::atomic<bool> identity_cache_disabled{ bpftime_careful_mode };
// Process-wide in careful mode after a CLONE_NEWPID|CLONE_VM clone: parent
// and child share the cache but live in different pid namespaces.
std::atomic<bool> pid_namespace_cache_disabled{ false };
const int producer_identity_atfork_status =
	register_fork_handlers(nullptr, nullptr, [] {
		process_pid = getpid();
		cache.pid = -1;
		cache.tid = -1;
		cached_producer_namespace.store(UINT64_MAX,
						std::memory_order_relaxed);
	});
} // namespace

int64_t current_thread_id()
{
#if __linux__
	return (int64_t)syscall(SYS_gettid);
#elif __APPLE__
	uint64_t tid = 0;
	pthread_threadid_np(nullptr, &tid);
	return (int64_t)tid;
#else
	return 0;
#endif
}

uint64_t current_pid_namespace()
{
	return pid_namespace_id("/proc/self/ns/pid");
}

uint64_t pid_namespace_id(const char *ns_path)
{
#if __linux__
	struct stat st;
	if (stat(ns_path, &st) == 0)
		return (uint64_t)st.st_ino;
#endif
	// Unknown (no /proc): a value no other process has, so that neither
	// shards nor dead-owner recovery take another namespace's pids for
	// this one's (0 for every such process made them equal). Inode
	// numbers do not use the top bit.
	uint64_t id = 0;
#if __linux__
	if (syscall(SYS_getrandom, &id, sizeof(id), 0x1 /* GRND_NONBLOCK */) !=
	    (long)sizeof(id))
#endif
	{
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		id = ((uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec) ^
		     ((uint64_t)getpid() << 40) ^ (uint64_t)(uintptr_t)&ts;
	}
	return id | (1ull << 63);
}

bool is_thread_alive(int pid, int64_t tid)
{
#if __linux__
	if (syscall(SYS_tgkill, pid, (pid_t)tid, 0) == 0)
		return true;
	return errno == EPERM;
#else
	(void)pid;
	(void)tid;
	return true;
#endif
}

bool is_thread_gone(int pid, int64_t tid)
{
#if __linux__
	if (syscall(SYS_tgkill, pid, (pid_t)tid, 0) != 0)
		return errno == ESRCH;
	// tgkill finds a thread-group leader until its parent reaps it: a
	// main thread that exited is a zombie (Z) or dead (X).
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/task/%d/stat", pid, (int)tid);
	FILE *f = fopen(path, "re");
	if (f == nullptr)
		return false;
	char buf[512];
	const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	// "pid (comm) S ...": comm may contain spaces and parentheses.
	const char *end = strrchr(buf, ')');
	return end != nullptr && end[1] == ' ' &&
	       (end[2] == 'Z' || end[2] == 'X');
#else
	(void)pid;
	(void)tid;
	return false;
#endif
}

uint64_t producer_pid_namespace()
{
	uint64_t ns = cached_producer_namespace.load(std::memory_order_relaxed);
	if (ns == UINT64_MAX || producer_identity_atfork_status != 0 ||
	    __builtin_expect(pid_namespace_cache_disabled.load(
				     std::memory_order_relaxed),
			     0)) {
		ns = current_pid_namespace();
		cached_producer_namespace.store(ns, std::memory_order_relaxed);
	}
	return ns;
}

// The slow path of current_producer_identity: a cache miss, or registering
// the fork handler failed (then nothing is cached).
void identity_detail::read_identity(int &pid, int64_t &tid)
{
	pid = getpid();
	tid = current_thread_id();
	if (producer_identity_atfork_status != 0)
		return;
	// Careful mode: nothing is cached in a TLS block shared with a clone,
	// or when the interposers that keep the cache correct are not bound.
	if (__builtin_expect(bpftime_careful_mode, 0) &&
	    (tls_shared || bpftime_careful_spawning ||
	     identity_cache_disabled.load(std::memory_order_relaxed)))
		return;
	// Kernel notification: after a TLS-sharing clone or an execve, or
	// while a vfork-like child lives, nothing is cached.
	if (__builtin_expect(bpftime_kernel_notify_uncached(), 0))
		return;
	// Another pid than the process's: a vfork child, whose ids are not
	// this thread's. Cache only the thread's own.
	if (pid == process_pid) {
		cache.pid = pid;
		cache.tid = tid;
		cache.epoch =
			__atomic_load_n(&bpftime_identity_epoch, __ATOMIC_RELAXED) +
			bpftime_kernel_notify_epoch();
	}
}

} // namespace bpftime

using namespace bpftime;
using namespace bpftime::identity_detail;

extern "C" void bpftime_identity_bump_epoch(void)
{
	__atomic_fetch_add(&bpftime_identity_epoch, 1, __ATOMIC_SEQ_CST);
}

extern "C" void bpftime_perf_after_raw_fork_child(void);
extern "C" void bpftime_helpers_after_raw_fork_child(void);

extern "C" void bpftime_identity_after_raw_fork_child(void)
{
	process_pid = (int)syscall(SYS_getpid);
	cache.pid = -1;
	cache.tid = -1;
	bpftime_careful_spawning = 0;
	cached_producer_namespace.store(UINT64_MAX, std::memory_order_relaxed);
	// What the other fork child handlers reset that a raw child needs:
	// perf shard cache, probe_read/write target pid, host NSpid cache.
	bpftime_perf_after_raw_fork_child();
	bpftime_helpers_after_raw_fork_child();
}

extern "C" void bpftime_identity_mark_tls_shared(void)
{
	tls_shared = true;
	cache.pid = -1;
	cache.tid = -1;
}

extern "C" bool bpftime_identity_tls_shared(void)
{
	return tls_shared;
}

extern "C" void bpftime_identity_disable_pid_namespace_cache(void)
{
	pid_namespace_cache_disabled.store(true, std::memory_order_relaxed);
	cached_producer_namespace.store(UINT64_MAX, std::memory_order_relaxed);
}

extern "C" void bpftime_identity_disable_cache(void)
{
	identity_cache_disabled.store(true, std::memory_order_relaxed);
	bpftime_identity_bump_epoch();
}

extern "C" void bpftime_identity_enable_cache(void)
{
	identity_cache_disabled.store(false, std::memory_order_relaxed);
	bpftime_identity_bump_epoch();
}

extern "C" bool bpftime_identity_in_own_process(void)
{
	int pid;
	int64_t tid;
	current_producer_identity(pid, tid);
	return pid == process_pid;
}
