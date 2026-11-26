// SPDX-License-Identifier: MIT
//
// view_selftest: end-to-end test of the kernel thread view (view.bpf.c,
// tern_viewd.c) without Tern. Runs as root. It starts and stops tern_viewd
// itself under --pin-dir and reads the view through its own copy of the
// runtime's read path: BPF_OBJ_GET with BPF_F_RDONLY by raw bpf(2), a
// PROT_READ mapping, and the seqlock reader of runtime/src/kernel_view.hpp.
//
// Truth is the kernel's own answer for the calling thread: Uid/Gid (first
// column, real ids, = cred->uid/gid, what bpf_get_current_uid_gid returns) of
// /proc/thread-self/status and /proc/thread-self/comm. A read that hits must
// equal it; a miss is allowed (the runtime falls back to a syscall) but
// counted. Credential changes are raw syscalls, which change only the calling
// thread (glibc's setxid broadcast is bypassed), as in E5's W7r.
//
//   S0  (controller, a task older than the view) partial rekey: no slot, then
//       IDS|COMM after a rename, then all bits after a credential change
//   S1  main thread raw setresuid/setresgid, alternating 0 and 4242
//   S2  the same in a non-main thread; both threads check
//   S3  prctl(PR_SET_NAME) and pthread_setname_np, names of 15/16/40 chars
//   S4  write of the thread's own /proc comm (E5 W8c)
//   S5  main thread writes a worker's /proc comm (E5 W8d)
//   S6  first read of a fork child and of a new pthread (parent ids/name vary)
//   S7  a non-leader thread execs itself; the new image checks its slot and
//       that the old tid's slot was cleared
//   S8  a thread's slot is cleared at exit; then W12-style tid reuse after a
//       wrap of the pid allocator: no stale hit
//   S9  concurrency: rename and raw setresuid loops in two threads while the
//       main thread renames both through /proc; every hit is a legal value
//       (no torn comm), then an exact check at rest
//   S10 tern_viewd with 16 slots, S1-S6 again: misses expected, wrong values not
//   M0  (with S1) the PROT_READ view mapping refuses mprotect(PROT_WRITE)
//
// After each scenario the program's per-CPU counters are compared: lock_fail
// and dead_write must not grow (S10: lock_fail only reported).
//
//   view_selftest [--viewd PATH] [--pin-dir D] [--iters N] [--only S1,S9,..]
//                 [--churn-seconds S]
//   view_selftest --bench [--cpu N] [--bench-n N]     (M1)
//
// --bench pins to one CPU (pass a P core), reads the thread's own full
// snapshot (uid, gid, comm) N times in 100 batches and reports the median of
// the batch means, next to getuid()+getgid() and prctl(PR_GET_NAME).
#define _GNU_SOURCE
#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <linux/bpf.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "bpftime_view_abi.h"

#define UID_A 4242u
#define NAME_TAIL "-abcdefghijklmnopqrstuvwxyz0123456789ABCDEF"

// ---------------------------------------------------------------- config

static char g_viewd[PATH_MAX];
static char g_pin_dir[PATH_MAX] = "/sys/fs/bpf/tern_view_selftest";
static char g_self_exe[PATH_MAX];
static uint64_t g_iters = 10000;
static int g_churn_seconds = 180;
static unsigned g_only = ~0u; // bit k: scenario Sk
static pid_t g_controller;
static bool g_viewd_running;

static bool want(int k)
{
	return (g_only >> k) & 1u;
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static pid_t gettid_(void)
{
	return (pid_t)syscall(SYS_gettid);
}

// ---------------------------------------------------------------- view mapping
// Mirror of the runtime's setup (kernel_view.cpp): raw bpf(2), no libbpf.

static const struct tern_view_slot *g_slots; // index 1 of the map
static uint32_t g_mask;
static void *g_map_base;
static size_t g_map_sz;

static long sys_bpf(int cmd, union bpf_attr *a)
{
	return syscall(__NR_bpf, cmd, a, sizeof(*a));
}

static size_t view_mmap_size(uint32_t value_size, uint32_t max_entries)
{
	long page = sysconf(_SC_PAGE_SIZE);
	size_t ps = page > 0 ? (size_t)page : 4096;
	size_t sz = (((size_t)value_size + 7) / 8 * 8) * (size_t)max_entries;
	return (sz + ps - 1) / ps * ps;
}

static int g_m0_fail;

// Maps <pin_dir>/view read-only. m0: also check that the read-only fd and
// mapping cannot be made writable (the runtime relies on it: probes run
// inside the traced program).
static int view_map(const char *pin_dir, bool m0)
{
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/view", pin_dir);
	union bpf_attr a;
	memset(&a, 0, sizeof(a));
	a.pathname = (uint64_t)(uintptr_t)path;
	// Not BPF_F_RDONLY: on 6.12 a MAP_SHARED mapping of a read-only fd has
	// VM_SHARED cleared by mmap(2), and bpf_map_mmap refuses it (EINVAL).
	// The fd is used only for a PROT_READ mapping and closed at once; the
	// kernel then clears VM_MAYWRITE, so the mapping cannot be made
	// writable (mprotect refused; checked by view_selftest M0).
	a.file_flags = 0;
	int fd = (int)sys_bpf(BPF_OBJ_GET, &a);
	if (fd < 0) {
		fprintf(stderr, "view: BPF_OBJ_GET %s: %s\n", path, strerror(errno));
		return -1;
	}
	struct bpf_map_info info;
	memset(&info, 0, sizeof(info));
	memset(&a, 0, sizeof(a));
	a.info.bpf_fd = (uint32_t)fd;
	a.info.info_len = sizeof(info);
	a.info.info = (uint64_t)(uintptr_t)&info;
	if (sys_bpf(BPF_OBJ_GET_INFO_BY_FD, &a) != 0) {
		fprintf(stderr, "view: OBJ_GET_INFO: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	uint32_t n = info.max_entries - 1;
	if (info.type != BPF_MAP_TYPE_ARRAY || !(info.map_flags & BPF_F_MMAPABLE) ||
	    info.key_size != 4 || info.value_size != sizeof(struct tern_view_slot) ||
	    info.max_entries < 2 || (n & (n - 1)) != 0) {
		fprintf(stderr, "view: not a view map (type %u flags 0x%x entries %u)\n", info.type,
			info.map_flags, info.max_entries);
		close(fd);
		return -1;
	}
	size_t sz = view_mmap_size(info.value_size, info.max_entries);
	void *p = mmap(NULL, sz, PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		fprintf(stderr, "view: mmap PROT_READ: %s\n", strerror(errno));
		close(fd);
		return -1;
	}
	if (m0) {
		// The fd is RW (see above), so a PROT_WRITE mmap of it would
		// succeed; what matters is that the PROT_READ mapping the
		// runtime keeps cannot be upgraded.
		if (mprotect(p, sz, PROT_READ | PROT_WRITE) == 0) {
			printf("M0   FAIL mprotect(PROT_WRITE) on the read-only mapping succeeded\n");
			mprotect(p, sz, PROT_READ);
			g_m0_fail++;
		} else {
			printf("M0   ok   mprotect(PROT_WRITE) refused (%s)\n", strerror(errno));
		}
	}
	close(fd);
	const struct tern_view_hdr *h = p;
	uint32_t state = __atomic_load_n(&h->state, __ATOMIC_ACQUIRE);
	struct stat ns;
	const char *bad = NULL;
	if (h->magic != TERN_VIEW_MAGIC)
		bad = "magic";
	else if (h->abi != TERN_VIEW_ABI)
		bad = "abi";
	else if (h->nslots != n)
		bad = "nslots";
	else if (state != TV_STATE_LIVE)
		bad = "state";
	else if (stat("/proc/self/ns/pid", &ns) != 0 || h->pidns_ino != (uint64_t)ns.st_ino ||
		 h->pidns_dev != (uint64_t)ns.st_dev)
		bad = "pid namespace";
	if (bad) {
		fprintf(stderr, "view: header check failed: %s\n", bad);
		munmap(p, sz);
		return -1;
	}
	g_map_base = p;
	g_map_sz = sz;
	g_mask = n - 1;
	__atomic_store_n(&g_slots, (const struct tern_view_slot *)p + 1, __ATOMIC_RELEASE);
	return 0;
}

static void view_unmap(void)
{
	if (g_map_base)
		munmap(g_map_base, g_map_sz);
	g_map_base = NULL;
	g_slots = NULL;
}

static inline void cpu_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
	__builtin_ia32_pause();
#endif
}

// Copy of the runtime's reader (runtime/src/kernel_view.hpp, plan step 4):
// lock-free, no syscall, async-signal-safe.
static inline bool view_read(uint32_t tid, uint32_t tgid, uint32_t need, uint32_t *uid,
			     uint32_t *gid, char comm[16])
{
	const struct tern_view_slot *s = &g_slots[tid & g_mask];
	for (int r = 0; r < 4; r++) {
		uint32_t q = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (q & 1) {
			cpu_relax();
			continue;
		}
		uint32_t t = __atomic_load_n(&s->tid, __ATOMIC_RELAXED);
		uint32_t g = __atomic_load_n(&s->tgid, __ATOMIC_RELAXED);
		uint32_t f = __atomic_load_n(&s->flags, __ATOMIC_RELAXED);
		uint32_t u = __atomic_load_n(&s->uid, __ATOMIC_RELAXED);
		uint32_t gg = __atomic_load_n(&s->gid, __ATOMIC_RELAXED);
		uint64_t c0 = __atomic_load_n((const uint64_t *)s->comm, __ATOMIC_RELAXED);
		uint64_t c1 = __atomic_load_n((const uint64_t *)s->comm + 1, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_RELAXED) != q)
			continue;
		if (t != tid || g != tgid || (f & TV_F_STALE) || (f & need) != need)
			return false;
		if (uid) {
			*uid = u;
			*gid = gg;
		}
		if (comm) {
			memcpy(comm, &c0, 8);
			memcpy(comm + 8, &c1, 8);
		}
		return true;
	}
	return false;
}

// Consistent snapshot of a slot's key and flags whatever its owner (for the
// "slot was cleared" checks of S7/S8). false: never stable within the retries.
static bool view_peek(uint32_t tid, uint32_t *t, uint32_t *g, uint32_t *f)
{
	const struct tern_view_slot *s = &g_slots[tid & g_mask];
	for (int r = 0; r < 1000; r++) {
		uint32_t q = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (q & 1) {
			cpu_relax();
			continue;
		}
		*t = __atomic_load_n(&s->tid, __ATOMIC_RELAXED);
		*g = __atomic_load_n(&s->tgid, __ATOMIC_RELAXED);
		*f = __atomic_load_n(&s->flags, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_RELAXED) == q)
			return true;
	}
	return false;
}

// ---------------------------------------------------------------- truth and checks

struct ident {
	uint32_t uid, gid;
	char comm[16];
};

static ssize_t read_file(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return n;
}

static int truth(struct ident *id)
{
	char buf[4096];
	if (read_file("/proc/thread-self/status", buf, sizeof(buf)) < 0)
		return -1;
	const char *u = strstr(buf, "\nUid:"), *g = strstr(buf, "\nGid:");
	if (!u || !g || sscanf(u + 5, "%u", &id->uid) != 1 || sscanf(g + 5, "%u", &id->gid) != 1)
		return -1;
	char c[64];
	ssize_t n = read_file("/proc/thread-self/comm", c, sizeof(c));
	if (n < 0)
		return -1;
	if (n > 0 && c[n - 1] == '\n')
		c[--n] = 0;
	memset(id->comm, 0, sizeof(id->comm));
	memcpy(id->comm, c, n > 15 ? 15 : (size_t)n);
	return 0;
}

static void name16(char out[16], const char *s)
{
	memset(out, 0, 16);
	strncpy(out, s, 15);
}

enum chk { CHK_HIT = 0, CHK_WRONG = 1, CHK_MISS = 2, CHK_ERR = 3, CHK_OLDSLOT = 4 };

static _Atomic int g_reported;

static void report_wrong(const char *what, uint32_t tid, const struct ident *want_id, uint32_t u,
			 uint32_t g, const char c[16])
{
	if (atomic_fetch_add(&g_reported, 1) >= 20)
		return;
	char gc[17], wc[17];
	memcpy(gc, c, 16);
	gc[16] = 0;
	memcpy(wc, want_id->comm, 16);
	wc[16] = 0;
	fprintf(stderr, "WRONG %s tid %u: view uid %u gid %u comm '%s'; kernel uid %u gid %u comm '%s'\n",
		what, tid, u, g, gc, want_id->uid, want_id->gid, wc);
}

// The calling thread's full snapshot against the kernel's answer.
static enum chk check_self(const char *what)
{
	struct ident tr;
	if (truth(&tr))
		return CHK_ERR;
	uint32_t u = 0, g = 0, tid = (uint32_t)gettid_(), tgid = (uint32_t)getpid();
	char c[16];
	if (!view_read(tid, tgid, TV_F_ALL, &u, &g, c))
		return CHK_MISS;
	if (u != tr.uid || g != tr.gid || memcmp(c, tr.comm, 16) != 0) {
		report_wrong(what, tid, &tr, u, g, c);
		return CHK_WRONG;
	}
	return CHK_HIT;
}

struct tally {
	_Atomic uint64_t reads, hit, miss, wrong, err, extra_fail;
};
static struct tally T;

static void record(enum chk r)
{
	atomic_fetch_add(&T.reads, 1);
	switch (r) {
	case CHK_HIT:
		atomic_fetch_add(&T.hit, 1);
		break;
	case CHK_MISS:
		atomic_fetch_add(&T.miss, 1);
		break;
	case CHK_WRONG:
		atomic_fetch_add(&T.wrong, 1);
		break;
	case CHK_OLDSLOT:
		atomic_fetch_add(&T.wrong, 1);
		atomic_fetch_add(&T.extra_fail, 1);
		break;
	default:
		atomic_fetch_add(&T.err, 1);
		break;
	}
}

// Exit-code transport for checks done in fork children.
static enum chk code_to_chk(int status)
{
	if (!WIFEXITED(status))
		return CHK_ERR;
	int c = WEXITSTATUS(status);
	return c <= CHK_OLDSLOT ? (enum chk)c : CHK_ERR;
}

// ---------------------------------------------------------------- kernel counters

static int read_kstats(uint64_t out[TV_ST__COUNT])
{
	memset(out, 0, sizeof(uint64_t) * TV_ST__COUNT);
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/stats", g_pin_dir);
	int fd = bpf_obj_get(path);
	int ncpu = libbpf_num_possible_cpus();
	if (fd < 0 || ncpu <= 0) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	uint64_t *v = calloc((size_t)ncpu, sizeof(uint64_t));
	int rc = v ? 0 : -1;
	for (uint32_t k = 0; v && k < TV_ST__COUNT; k++) {
		if (bpf_map_lookup_elem(fd, &k, v) != 0) {
			rc = -1;
			break;
		}
		for (int c = 0; c < ncpu; c++)
			out[k] += v[c];
	}
	free(v);
	close(fd);
	return rc;
}

// ---------------------------------------------------------------- thread-local actions

static int raw_setresuid(uint32_t r, uint32_t e, uint32_t s)
{
	return (int)syscall(SYS_setresuid, r, e, s);
}

static int raw_setresgid(uint32_t r, uint32_t e, uint32_t s)
{
	return (int)syscall(SYS_setresgid, r, e, s);
}

// Raw syscalls: only the calling thread changes. The saved uid stays 0, so the
// thread can always return to root (and its capabilities with it). Each
// transition is a real change, so each syscall reaches commit_creds (setresuid
// returns early when nothing changes).
static int set_ids(uint32_t id)
{
	if (id != 0) {
		if (raw_setresgid(id, id, 0) || raw_setresuid(id, id, 0))
			return -1;
	} else {
		if (raw_setresuid(0, 0, 0) || raw_setresgid(0, 0, 0))
			return -1;
	}
	return 0;
}

static void set_name(const char *n)
{
	prctl(PR_SET_NAME, (unsigned long)n, 0, 0, 0);
}

// tid 0: the calling thread (/proc/thread-self).
static int write_comm(pid_t tid, const char *name)
{
	char path[64];
	if (tid)
		snprintf(path, sizeof(path), "/proc/self/task/%d/comm", (int)tid);
	else
		snprintf(path, sizeof(path), "/proc/thread-self/comm");
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t w = write(fd, name, strlen(name));
	close(fd);
	return w < 0 ? -1 : 0;
}

// A distinct name per iteration, cut to len characters (15, 16, 40: the
// kernel keeps 15 in each case).
static void mkname(char *out, size_t cap, const char *tag, uint64_t i, int len)
{
	char buf[96];
	snprintf(buf, sizeof(buf), "%s%07llu%s", tag, (unsigned long long)(i % 10000000ull),
		 NAME_TAIL);
	if (len < (int)strlen(buf))
		buf[len] = 0;
	snprintf(out, cap, "%s", buf);
}

static const int name_lens[3] = { 15, 16, 40 };

// ---------------------------------------------------------------- S0 (controller)

static int s0_preexisting(void)
{
	int fails = 0;
	uint32_t tid = (uint32_t)gettid_(), tgid = (uint32_t)getpid(), u, g;
	char c[16], want_c[16];
	struct ident tr;
	// (a) Older than the view, nothing done since: no slot with our key.
	if (view_read(tid, tgid, TV_F_IDS, NULL, NULL, NULL)) {
		printf("S0   FAIL a task older than the view has a slot\n");
		fails++;
	}
	// (b) A rename rekeys the slot with IDS|COMM only.
	set_name("vst-s0-renamed");
	name16(want_c, "vst-s0-renamed");
	if (!view_read(tid, tgid, TV_F_IDS | TV_F_COMM, NULL, NULL, c) || memcmp(c, want_c, 16)) {
		printf("S0   FAIL no IDS|COMM hit with the new name after rename\n");
		fails++;
	}
	if (view_read(tid, tgid, TV_F_ALL, &u, &g, c)) {
		printf("S0   FAIL rekeyed slot claims uid/gid it never received\n");
		fails++;
	}
	// (c) A credential change completes the slot.
	if (set_ids(UID_A) || set_ids(0)) {
		printf("S0   FAIL setresuid: %s\n", strerror(errno));
		fails++;
	}
	if (truth(&tr) || !view_read(tid, tgid, TV_F_ALL, &u, &g, c) || u != tr.uid ||
	    g != tr.gid || memcmp(c, tr.comm, 16)) {
		printf("S0   FAIL no exact full hit after rename + credential change\n");
		fails++;
	}
	set_name("view_selftest");
	printf("S0   %s pre-existing task: partial rekey\n", fails ? "FAIL" : "ok  ");
	return fails;
}

// ---------------------------------------------------------------- S1-S6

static void s1(void)
{
	for (uint64_t i = 0; i < g_iters; i++) {
		if (set_ids((i & 1) ? UID_A : 0)) {
			record(CHK_ERR);
			continue;
		}
		record(check_self("S1"));
	}
	set_ids(0);
}

struct pair {
	pthread_barrier_t b;
	pid_t wtid;
	uint64_t n;
};

static void *s2_worker(void *p)
{
	struct pair *x = p;
	for (uint64_t i = 0; i < x->n; i++) {
		if (set_ids((i & 1) ? UID_A : 0))
			record(CHK_ERR);
		else
			record(check_self("S2 worker"));
		pthread_barrier_wait(&x->b);
		pthread_barrier_wait(&x->b); // main checks in between
	}
	set_ids(0);
	return NULL;
}

static void s2(void)
{
	struct pair x = { .n = g_iters };
	pthread_barrier_init(&x.b, NULL, 2);
	pthread_t t;
	if (pthread_create(&t, NULL, s2_worker, &x)) {
		record(CHK_ERR);
		return;
	}
	for (uint64_t i = 0; i < x.n; i++) {
		pthread_barrier_wait(&x.b);
		// The worker's ids changed, ours must not have.
		record(check_self("S2 main"));
		pthread_barrier_wait(&x.b);
	}
	pthread_join(t, NULL);
	pthread_barrier_destroy(&x.b);
}

static void s3(void)
{
	char name[64];
	for (uint64_t i = 0; i < g_iters; i++) {
		int len = name_lens[i % 3];
		mkname(name, sizeof(name), "s3-", i, len);
		// pthread_setname_np takes at most 15 characters (ERANGE
		// otherwise) and uses PR_SET_NAME for the calling thread.
		if (len <= 15 && (i % 6) == 0)
			pthread_setname_np(pthread_self(), name);
		else
			set_name(name);
		record(check_self("S3"));
	}
	set_name("vst-child");
}

static void s4_body(uint64_t n, const char *tag)
{
	char name[64];
	for (uint64_t i = 0; i < n; i++) {
		mkname(name, sizeof(name), tag, i, name_lens[i % 3]);
		if (write_comm(0, name)) {
			record(CHK_ERR);
			continue;
		}
		record(check_self("S4"));
	}
}

static void *s4_worker(void *p)
{
	s4_body(*(uint64_t *)p, "s4w");
	return NULL;
}

static void s4(void)
{
	uint64_t half = g_iters / 2;
	s4_body(g_iters - half, "s4m");
	pthread_t t;
	if (pthread_create(&t, NULL, s4_worker, &half) == 0)
		pthread_join(t, NULL);
	else
		record(CHK_ERR);
	set_name("vst-child");
}

static void *s5_worker(void *p)
{
	struct pair *x = p;
	x->wtid = gettid_();
	pthread_barrier_wait(&x->b); // tid published
	for (uint64_t i = 0; i < x->n; i++) {
		pthread_barrier_wait(&x->b); // main renamed us
		record(check_self("S5 worker"));
		pthread_barrier_wait(&x->b);
	}
	return NULL;
}

static void s5(void)
{
	struct pair x = { .n = g_iters };
	pthread_barrier_init(&x.b, NULL, 2);
	pthread_t t;
	if (pthread_create(&t, NULL, s5_worker, &x)) {
		record(CHK_ERR);
		return;
	}
	pthread_barrier_wait(&x.b);
	char name[64];
	for (uint64_t i = 0; i < x.n; i++) {
		mkname(name, sizeof(name), "s5-", i, name_lens[i % 3]);
		if (write_comm(x.wtid, name))
			record(CHK_ERR);
		pthread_barrier_wait(&x.b);
		pthread_barrier_wait(&x.b);
		if ((i & 15) == 0)
			record(check_self("S5 main"));
	}
	pthread_join(t, NULL);
	pthread_barrier_destroy(&x.b);
}

static void *s6_thread(void *p)
{
	(void)p;
	record(check_self("S6 thread"));
	return NULL;
}

static void s6(void)
{
	char name[64];
	for (uint64_t i = 0; i < g_iters; i++) {
		// Vary what the child inherits: the forking thread's name and
		// (thread-local, raw) ids.
		mkname(name, sizeof(name), "s6p", i, 15);
		set_name(name);
		bool ids = (i % 4) == 1;
		if (ids && set_ids(UID_A)) {
			record(CHK_ERR);
			continue;
		}
		fflush(stdout);
		pid_t c = fork();
		if (c == 0)
			_exit((int)check_self("S6 child"));
		if (c < 0) {
			record(CHK_ERR);
		} else {
			int st = 0;
			waitpid(c, &st, 0);
			record(code_to_chk(st));
		}
		pthread_t t;
		if (pthread_create(&t, NULL, s6_thread, NULL) == 0)
			pthread_join(t, NULL);
		else
			record(CHK_ERR);
		if (ids)
			set_ids(0);
	}
	set_name("vst-child");
}

// ---------------------------------------------------------------- S7

static void *s7_exec_thread(void *p)
{
	(void)p;
	char tid[24];
	snprintf(tid, sizeof(tid), "%d", (int)gettid_());
	char *argv[] = { g_self_exe, "--s7-child", g_pin_dir, tid, NULL };
	execv(g_self_exe, argv);
	_exit(CHK_ERR);
}

static void s7(void)
{
	for (uint64_t i = 0; i < g_iters; i++) {
		fflush(stdout);
		pid_t c = fork();
		if (c == 0) {
			pthread_t t;
			if (pthread_create(&t, NULL, s7_exec_thread, NULL))
				_exit(CHK_ERR);
			// de_thread kills this thread when the worker execs.
			pthread_join(t, NULL);
			_exit(CHK_ERR);
		}
		if (c < 0) {
			record(CHK_ERR);
			continue;
		}
		int st = 0;
		waitpid(c, &st, 0);
		record(code_to_chk(st));
	}
}

// The new image after a non-leader exec (argv: --s7-child PIN_DIR OLD_TID).
static int s7_child(int argc, char **argv)
{
	// argv (from main, shifted by one): --s7-child PIN_DIR OLD_TID
	if (argc != 3) {
		fprintf(stderr, "S7 child: argc %d\n", argc);
		return CHK_ERR;
	}
	uint32_t old = (uint32_t)strtoul(argv[2], NULL, 10);
	if (view_map(argv[1], false)) {
		fprintf(stderr, "S7 child: view_map failed\n");
		return CHK_ERR;
	}
	// de_thread gave this thread the leader's tid.
	if (gettid_() != getpid()) {
		fprintf(stderr, "S7 child: tid %d != pid %d\n", (int)gettid_(), (int)getpid());
		return CHK_ERR;
	}
	enum chk r = check_self("S7 after exec");
	uint32_t t, g, f;
	if (!view_peek(old, &t, &g, &f)) {
		fprintf(stderr, "S7 child: old slot never stable\n");
		return CHK_ERR;
	}
	// The old tid went to the old leader, which was released without an
	// exit tracepoint: the exec hook must have cleared it. (With few slots
	// the old tid may alias our own slot: then t is our tid, not old.)
	if (t == old && g == (uint32_t)getpid() && !(f & TV_F_STALE)) {
		fprintf(stderr, "S7 old tid %u slot still holds this process\n", old);
		return CHK_OLDSLOT;
	}
	return (int)r;
}

// ---------------------------------------------------------------- S8

struct s8arg {
	uint64_t i;
	pid_t tid;
	const char *tag;
	bool dirty; // rename and switch ids before the check, and exit so
};

static void *s8_thread(void *p)
{
	struct s8arg *a = p;
	a->tid = gettid_();
	if (a->dirty) {
		char name[32];
		snprintf(name, sizeof(name), "%s%llu", a->tag, (unsigned long long)a->i);
		set_name(name);
		if (set_ids(UID_A)) {
			record(CHK_ERR);
			return NULL;
		}
	}
	record(check_self(a->tag));
	return NULL;
}

// Waits until tid's slot no longer holds (tid, our tgid). On 6.12 the exit
// tracepoint fires after exit_mm, which is where pthread_join is woken, so
// the join may return first.
static bool wait_cleared(uint32_t tid)
{
	uint32_t me = (uint32_t)getpid(), t, g, f;
	for (int k = 0; k < 20000; k++) {
		// STALE is as good as cleared for a reader (and a lock failure is
		// caught by the lock_fail counter).
		if (view_peek(tid, &t, &g, &f) && (!(t == tid && g == me) || (f & TV_F_STALE)))
			return true;
		struct timespec ts = { 0, 50000 };
		nanosleep(&ts, NULL);
	}
	return false;
}

// W12-style churn (from E5's e5target.c): spawn trivial raw threads in
// parallel until the cyclic pid allocator has wrapped around pid_max and
// stands just before t0, then serially up to t0 - 1.
#define RAW_THREAD_FLAGS                                                                    \
	(CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM | \
	 CLONE_CHILD_CLEARTID)
#define CHURN_STACK 16384
#define CHURN_MARGIN 256

static void wait_cleartid(_Atomic pid_t *ctid)
{
	pid_t v;
	while ((v = atomic_load(ctid)) != 0)
		syscall(SYS_futex, ctid, FUTEX_WAIT, v, NULL, NULL, 0);
}

static int churn_fn(void *p)
{
	(void)p;
	return 0;
}

static pid_t raw_thread(char *stack_top, _Atomic pid_t *ctid)
{
	atomic_store(ctid, 1);
	pid_t t = clone(churn_fn, stack_top, RAW_THREAD_FLAGS, NULL, NULL, NULL, ctid);
	if (t < 0) {
		atomic_store(ctid, 0);
		return -1;
	}
	wait_cleartid(ctid);
	return t;
}

struct churner {
	pthread_t th;
	char *stack;
	_Atomic pid_t ctid;
};
static _Atomic int churn_stop, churn_wrapped, churn_overshoot;
static pid_t churn_t0;
static double churn_deadline;

static void *churner_fn(void *p)
{
	struct churner *c = p;
	int wrapped_here = 0;
	pid_t prev = 0;
	uint64_t spawned = 0;
	while (!atomic_load(&churn_stop)) {
		pid_t t = raw_thread(c->stack + CHURN_STACK, &c->ctid);
		if (t < 0)
			continue;
		spawned++;
		if (prev && t < prev)
			wrapped_here = 1;
		prev = t;
		if (t < churn_t0) {
			atomic_store(&churn_wrapped, 1);
			if (t >= churn_t0 - CHURN_MARGIN)
				atomic_store(&churn_stop, 1);
		} else if (wrapped_here) {
			atomic_store(&churn_overshoot, 1);
			atomic_store(&churn_stop, 1);
		}
		if ((spawned & 1023) == 0 && now_s() > churn_deadline)
			atomic_store(&churn_stop, 1);
	}
	return NULL;
}

static int tid_in_use(pid_t t)
{
	char path[64];
	struct stat st;
	snprintf(path, sizeof(path), "/proc/%d", (int)t);
	return stat(path, &st) == 0;
}

static int churn_to(pid_t t0)
{
	enum { NCH = 6 };
	struct churner ch[NCH];
	churn_t0 = t0;
	churn_deadline = now_s() + g_churn_seconds;
	atomic_store(&churn_stop, 0);
	atomic_store(&churn_wrapped, 0);
	atomic_store(&churn_overshoot, 0);
	char *stacks = mmap(NULL, NCH * CHURN_STACK, PROT_READ | PROT_WRITE,
			    MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
	if (stacks == MAP_FAILED)
		return 0;
	int started = 0;
	for (int k = 0; k < NCH; k++) {
		ch[k].stack = stacks + k * CHURN_STACK;
		atomic_store(&ch[k].ctid, 0);
		if (pthread_create(&ch[k].th, NULL, churner_fn, &ch[k]) != 0)
			break;
		started++;
	}
	for (int k = 0; k < started; k++)
		pthread_join(ch[k].th, NULL);
	int ok = 0;
	if (atomic_load(&churn_wrapped) && !atomic_load(&churn_overshoot)) {
		_Atomic pid_t ctid = 0;
		for (;;) {
			pid_t t = raw_thread(stacks + CHURN_STACK, &ctid);
			if (t < 0)
				continue;
			if (t >= t0)
				break;
			pid_t g = t + 1;
			while (g < t0 && tid_in_use(g))
				g++;
			if (g == t0) {
				ok = 1;
				break;
			}
			if (now_s() > churn_deadline + 5)
				break;
		}
	}
	munmap(stacks, NCH * CHURN_STACK);
	return ok;
}

static void s8(void)
{
	// (a) exit clears the slot.
	uint64_t not_cleared = 0;
	for (uint64_t i = 0; i < g_iters; i++) {
		struct s8arg a = { .i = i, .tag = "s8x", .dirty = true };
		pthread_t t;
		if (pthread_create(&t, NULL, s8_thread, &a)) {
			record(CHK_ERR);
			continue;
		}
		pthread_join(t, NULL);
		if (!wait_cleared((uint32_t)a.tid))
			not_cleared++;
	}
	if (not_cleared) {
		printf("S8   %llu exited threads' slots not cleared\n", (unsigned long long)not_cleared);
		atomic_fetch_add(&T.extra_fail, not_cleared);
	}
	if (g_churn_seconds <= 0)
		return;
	// (b) tid reuse: generation 1 leaves renamed, uid-4242 threads behind;
	// after the wrap generation 2 gets their tids and must see its own
	// (inherited) name and uid 0 or miss, never generation 1's values.
	enum { N = 64 };
	pid_t g1[N], g2[N];
	for (int i = 0; i < N; i++) {
		struct s8arg a = { .i = (uint64_t)i, .tag = "s8g1-", .dirty = true };
		pthread_t t;
		if (pthread_create(&t, NULL, s8_thread, &a)) {
			record(CHK_ERR);
			return;
		}
		pthread_join(t, NULL);
		g1[i] = a.tid;
	}
	double t_start = now_s();
	int ready = churn_to(g1[0]);
	for (int i = 0; i < N; i++) {
		struct s8arg a = { .i = (uint64_t)i, .tag = "S8 gen2", .dirty = false };
		pthread_t t;
		if (pthread_create(&t, NULL, s8_thread, &a)) {
			record(CHK_ERR);
			return;
		}
		pthread_join(t, NULL);
		g2[i] = a.tid;
	}
	int reused = 0;
	for (int i = 0; i < N; i++)
		reused += g1[i] == g2[i];
	printf("S8   churn ready=%d wrapped=%d overshoot=%d seconds=%.1f tid_reused=%d/%d%s\n", ready,
	       atomic_load(&churn_wrapped), atomic_load(&churn_overshoot), now_s() - t_start,
	       reused, N, reused ? "" : " (reuse not reached: inconclusive)");
}

// ---------------------------------------------------------------- S9

static const char *const s9_a[8] = { "s9a-0", "s9a-1", "s9a-2", "s9a-3",
				     "s9a-4", "s9a-5", "s9a-6", "s9a-7" };
static const char *const s9_m[8] = { "s9m-0", "s9m-1", "s9m-2", "s9m-3",
				     "s9m-4", "s9m-5", "s9m-6", "s9m-7" };

struct s9 {
	pthread_barrier_t start, stop;
	_Atomic int done;
	pid_t tid_a, tid_b;
	uint64_t n;
};

static bool comm_is(const char c[16], const char *name)
{
	char w[16];
	name16(w, name);
	return memcmp(c, w, 16) == 0;
}

static bool comm_in_m(const char c[16])
{
	for (int k = 0; k < 8; k++)
		if (comm_is(c, s9_m[k]))
			return true;
	return false;
}

static void s9_bad(const char *who, uint32_t u, uint32_t g, const char c[16])
{
	if (atomic_fetch_add(&g_reported, 1) >= 20)
		return;
	char s[17];
	memcpy(s, c, 16);
	s[16] = 0;
	fprintf(stderr, "WRONG S9 %s: uid %u gid %u comm '%s' not a legal value\n", who, u, g, s);
}

// A: renames itself; never changes ids. Legal comm after its own prctl: that
// name, or one the main thread wrote meanwhile.
static void *s9_thread_a(void *p)
{
	struct s9 *x = p;
	x->tid_a = gettid_();
	set_name("s9a-init");
	pthread_barrier_wait(&x->start);
	uint32_t tid = (uint32_t)x->tid_a, tgid = (uint32_t)getpid(), u, g;
	char c[16];
	for (uint64_t i = 0; i < x->n; i++) {
		const char *name = s9_a[i & 7];
		set_name(name);
		if (!view_read(tid, tgid, TV_F_ALL, &u, &g, c)) {
			record(CHK_MISS);
			continue;
		}
		if (u != 0 || g != 0 || !(comm_is(c, name) || comm_in_m(c))) {
			s9_bad("A", u, g, c);
			record(CHK_WRONG);
		} else {
			record(CHK_HIT);
		}
	}
	atomic_fetch_add(&x->done, 1);
	pthread_barrier_wait(&x->stop);
	record(check_self("S9 A at rest"));
	return NULL;
}

// B: switches its own ids (only it changes them, so they are exact); its comm
// is its initial name or one the main thread wrote.
static void *s9_thread_b(void *p)
{
	struct s9 *x = p;
	x->tid_b = gettid_();
	set_name("s9b-init");
	pthread_barrier_wait(&x->start);
	uint32_t tid = (uint32_t)x->tid_b, tgid = (uint32_t)getpid(), u, g;
	char c[16];
	for (uint64_t i = 0; i < x->n; i++) {
		uint32_t id = (i & 1) ? UID_A : 0;
		if (set_ids(id)) {
			record(CHK_ERR);
			continue;
		}
		if (!view_read(tid, tgid, TV_F_ALL, &u, &g, c)) {
			record(CHK_MISS);
			continue;
		}
		if (u != id || g != id || !(comm_is(c, "s9b-init") || comm_in_m(c))) {
			s9_bad("B", u, g, c);
			record(CHK_WRONG);
		} else {
			record(CHK_HIT);
		}
	}
	set_ids(0);
	atomic_fetch_add(&x->done, 1);
	pthread_barrier_wait(&x->stop);
	record(check_self("S9 B at rest"));
	return NULL;
}

static void s9(void)
{
	struct s9 x = { .n = g_iters * 100 };
	pthread_barrier_init(&x.start, NULL, 3);
	pthread_barrier_init(&x.stop, NULL, 3);
	pthread_t a, b;
	if (pthread_create(&a, NULL, s9_thread_a, &x)) {
		record(CHK_ERR);
		return;
	}
	if (pthread_create(&b, NULL, s9_thread_b, &x)) {
		// A waits on a barrier that will never fill: end the child.
		fprintf(stderr, "S9 pthread_create: %s\n", strerror(errno));
		_exit(1);
	}
	pthread_barrier_wait(&x.start);
	uint64_t writes = 0;
	while (atomic_load(&x.done) < 2) {
		pid_t tgt = (writes & 1) ? x.tid_a : x.tid_b;
		if (write_comm(tgt, s9_m[(writes >> 1) & 7]))
			record(CHK_ERR);
		writes++;
	}
	pthread_barrier_wait(&x.stop);
	pthread_join(a, NULL);
	pthread_join(b, NULL);
	pthread_barrier_destroy(&x.start);
	pthread_barrier_destroy(&x.stop);
	printf("S9   loops=%llu cross_renames=%llu\n", (unsigned long long)x.n,
	       (unsigned long long)writes);
}

// ---------------------------------------------------------------- scenario driver

struct scen {
	int k;
	const char *name;
	void (*fn)(void);
	bool in_s10;
};

static const struct scen scens[] = {
	{ 1, "S1", s1, true }, { 2, "S2", s2, true }, { 3, "S3", s3, true },
	{ 4, "S4", s4, true }, { 5, "S5", s5, true }, { 6, "S6", s6, true },
	{ 7, "S7", s7, false }, { 8, "S8", s8, false }, { 9, "S9", s9, false },
};

// Runs in a fork child created after tern_viewd start, so the thread running
// the scenarios got its slot from task_newtask. Returns the number of failed
// scenarios.
static int run_scenarios(bool s10)
{
	if (view_map(g_pin_dir, !s10))
		return 1;
	int failed = g_m0_fail;
	set_name("vst-child");
	uint64_t total_miss = 0;
	for (size_t i = 0; i < sizeof(scens) / sizeof(scens[0]); i++) {
		const struct scen *sc = &scens[i];
		if (s10 ? !sc->in_s10 : !want(sc->k))
			continue;
		memset(&T, 0, sizeof(T));
		uint64_t k0[TV_ST__COUNT], k1[TV_ST__COUNT];
		int ks = read_kstats(k0);
		double t0 = now_s();
		sc->fn();
		double secs = now_s() - t0;
		ks |= read_kstats(k1);
		uint64_t lf = k1[TV_ST_LOCK_FAIL] - k0[TV_ST_LOCK_FAIL];
		uint64_t dw = k1[TV_ST_DEAD_WRITE] - k0[TV_ST_DEAD_WRITE];
		uint64_t col = k1[TV_ST_COLLISION] - k0[TV_ST_COLLISION];
		uint64_t rk = k1[TV_ST_REKEY] - k0[TV_ST_REKEY];
		uint64_t reads = atomic_load(&T.reads), miss = atomic_load(&T.miss),
			 wrong = atomic_load(&T.wrong), err = atomic_load(&T.err),
			 extra = atomic_load(&T.extra_fail);
		total_miss += miss;
		// Wrong values and errors always fail. lock_fail must stay 0 with
		// the default slot count (with 16 slots every thread of the
		// machine shares a few slots and contention is part of the
		// stress, so it is reported only). Misses fail nothing: with
		// 2^18 slots they are collisions and are printed as such.
		bool fail = wrong || err || extra || ks || dw || (!s10 && lf);
		printf("%s%-3s %s reads=%llu hit=%llu miss=%llu wrong=%llu err=%llu "
		       "lock_fail=%llu dead_write=%llu collision=%llu rekey=%llu secs=%.1f%s\n",
		       s10 ? "S10/" : "", sc->name, fail ? "FAIL" : "ok  ",
		       (unsigned long long)reads, (unsigned long long)atomic_load(&T.hit),
		       (unsigned long long)miss, (unsigned long long)wrong,
		       (unsigned long long)err, (unsigned long long)lf, (unsigned long long)dw,
		       (unsigned long long)col, (unsigned long long)rk, secs,
		       ks ? " (counters unreadable)" : (!s10 && miss ? " (misses: collisions?)" : ""));
		fflush(stdout);
		failed += fail;
	}
	if (s10 && total_miss == 0) {
		printf("S10  FAIL no misses with 16 slots: the test did not exercise collisions\n");
		failed++;
	}
	view_unmap();
	return failed;
}

// ---------------------------------------------------------------- tern_viewd control

static int run_viewd(const char *const argv[], char *out, size_t cap)
{
	int pfd[2];
	if (pipe(pfd))
		return -1;
	fflush(stdout);
	pid_t c = fork();
	if (c < 0)
		return -1;
	if (c == 0) {
		dup2(pfd[1], 1);
		close(pfd[0]);
		close(pfd[1]);
		execv(argv[0], (char *const *)argv);
		fprintf(stderr, "exec %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	close(pfd[1]);
	size_t n = 0;
	ssize_t r;
	while (n + 1 < cap && (r = read(pfd[0], out + n, cap - 1 - n)) > 0)
		n += (size_t)r;
	out[n] = 0;
	close(pfd[0]);
	int st = 0;
	waitpid(c, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

static void stop_viewd(void)
{
	if (!g_viewd_running || getpid() != g_controller)
		return;
	const char *argv[] = { g_viewd, "stop", "--pin-dir", g_pin_dir, NULL };
	char out[512];
	int rc = run_viewd(argv, out, sizeof(out));
	printf("viewd stop rc=%d %s", rc, out);
	g_viewd_running = false;
}

static int start_viewd(int log2)
{
	char nl[8];
	snprintf(nl, sizeof(nl), "%d", log2);
	const char *argv[] = { g_viewd, "start", "--pin-dir", g_pin_dir, "--nslots-log2", nl, NULL };
	char out[512];
	int rc = run_viewd(argv, out, sizeof(out));
	if (rc != 0 || !strstr(out, "ready")) {
		fprintf(stderr, "viewd start failed (rc %d): %s\n", rc, out);
		return -1;
	}
	g_viewd_running = true;
	printf("viewd %s", out);
	return 0;
}

static void on_signal(int sig)
{
	(void)sig;
	exit(130); // runs stop_viewd via atexit in the controller
}

// Phase: start the view, optionally S0 in this (older) process, then the
// scenarios in a fresh fork child. Returns the number of failures.
static int phase(int log2, bool s10)
{
	if (start_viewd(log2))
		return 1;
	int failed = 0;
	if (!s10 && want(0)) {
		if (view_map(g_pin_dir, false))
			failed++;
		else
			failed += s0_preexisting();
		view_unmap();
	}
	fflush(stdout);
	pid_t c = fork();
	if (c == 0) {
		int f = run_scenarios(s10);
		fflush(stdout);
		_exit(f > 100 ? 100 : f);
	}
	int st = 0;
	if (c < 0 || waitpid(c, &st, 0) < 0 || !WIFEXITED(st)) {
		printf("%s child died (status 0x%x)\n", s10 ? "S10" : "phase 1", st);
		failed++;
	} else {
		failed += WEXITSTATUS(st);
	}
	stop_viewd();
	return failed;
}

// ---------------------------------------------------------------- M1 bench

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

enum { B_VIEW, B_GETUID, B_PRCTL };
static volatile uint64_t g_sink;

static void bench_one(const char *name, int kind, uint64_t n, uint32_t tid, uint32_t tgid)
{
	enum { BATCHES = 100 };
	double v[BATCHES];
	uint64_t per = n / BATCHES ? n / BATCHES : 1, acc = 0, misses = 0;
	uint32_t u = 0, g = 0;
	char c[16] = { 0 };
	for (int b = -5; b < BATCHES; b++) { // 5 warm-up batches
		uint64_t t0 = now_ns();
		switch (kind) {
		case B_VIEW:
			for (uint64_t i = 0; i < per; i++) {
				misses += !view_read(tid, tgid, TV_F_ALL, &u, &g, c);
				acc += u + (uint8_t)c[0];
			}
			break;
		case B_GETUID:
			for (uint64_t i = 0; i < per; i++)
				acc += getuid() + getgid();
			break;
		case B_PRCTL:
			for (uint64_t i = 0; i < per; i++) {
				prctl(PR_GET_NAME, (unsigned long)c, 0, 0, 0);
				acc += (uint8_t)c[0];
			}
			break;
		}
		uint64_t t1 = now_ns();
		if (b >= 0)
			v[b] = (double)(t1 - t0) / (double)per;
	}
	g_sink = acc;
	qsort(v, BATCHES, sizeof(double), cmp_double);
	printf("{\"bench\":\"%s\",\"n\":%llu,\"batches\":%d,\"median_ns\":%.2f,\"p10_ns\":%.2f,"
	       "\"p90_ns\":%.2f,\"min_ns\":%.2f,\"misses\":%llu}\n",
	       name, (unsigned long long)(per * BATCHES), BATCHES, v[BATCHES / 2], v[BATCHES / 10],
	       v[BATCHES * 9 / 10], v[0], (unsigned long long)misses);
	fflush(stdout);
}

static int bench(int cpu, uint64_t n)
{
	if (start_viewd(TV_DEFAULT_NSLOTS_LOG2))
		return 1;
	fflush(stdout);
	pid_t c = fork();
	if (c == 0) {
		// Fresh process: its slot was filled by task_newtask.
		if (cpu >= 0) {
			cpu_set_t set;
			CPU_ZERO(&set);
			CPU_SET(cpu, &set);
			if (sched_setaffinity(0, sizeof(set), &set)) {
				fprintf(stderr, "bench: sched_setaffinity %d: %s\n", cpu, strerror(errno));
				_exit(1);
			}
		}
		if (view_map(g_pin_dir, false))
			_exit(1);
		set_name("vst-bench");
		uint32_t tid = (uint32_t)gettid_(), tgid = (uint32_t)getpid();
		if (check_self("bench") != CHK_HIT) {
			fprintf(stderr, "bench: own slot misses or is wrong\n");
			_exit(1);
		}
		printf("{\"bench_cpu\":%d}\n", cpu);
		bench_one("view_read_full", B_VIEW, n, tid, tgid);
		bench_one("getuid_getgid", B_GETUID, n, tid, tgid);
		bench_one("prctl_get_name", B_PRCTL, n, tid, tgid);
		fflush(stdout);
		_exit(0);
	}
	int st = 0;
	waitpid(c, &st, 0);
	stop_viewd();
	return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : 1;
}

// ---------------------------------------------------------------- main

static int parse_only(const char *s)
{
	g_only = 0;
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", s);
	for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
		if ((t[0] != 'S' && t[0] != 's') || !t[1])
			return -1;
		char *end;
		long k = strtol(t + 1, &end, 10);
		if (*end || k < 0 || k > 10)
			return -1;
		g_only |= 1u << k;
	}
	return 0;
}

static void usage(void)
{
	fprintf(stderr, "usage: view_selftest [--viewd PATH] [--pin-dir D] [--iters N] "
			"[--only S0,S1,..,S10] [--churn-seconds S]\n"
			"       view_selftest --bench [--cpu N] [--bench-n N] [--viewd PATH] "
			"[--pin-dir D]\n");
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "--s7-child"))
		return s7_child(argc - 1, argv + 1);

	setvbuf(stdout, NULL, _IOLBF, 0);
	ssize_t n = readlink("/proc/self/exe", g_self_exe, sizeof(g_self_exe) - 1);
	if (n <= 0)
		return fprintf(stderr, "readlink /proc/self/exe failed\n"), 1;
	g_self_exe[n] = 0;
	// Default: tern_viewd next to this binary (both land in tools/view/build).
	snprintf(g_viewd, sizeof(g_viewd), "%s", g_self_exe);
	char *slash = strrchr(g_viewd, '/');
	size_t off = slash ? (size_t)(slash + 1 - g_viewd) : 0;
	snprintf(g_viewd + off, sizeof(g_viewd) - off, "tern_viewd");

	bool do_bench = false;
	int cpu = -1;
	uint64_t bench_n = 10000000ull;
	static const struct option lo[] = {
		{ "viewd", required_argument, NULL, 'V' },
		{ "pin-dir", required_argument, NULL, 'p' },
		{ "iters", required_argument, NULL, 'n' },
		{ "only", required_argument, NULL, 'o' },
		{ "churn-seconds", required_argument, NULL, 'c' },
		{ "bench", no_argument, NULL, 'b' },
		{ "cpu", required_argument, NULL, 'C' },
		{ "bench-n", required_argument, NULL, 'N' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};
	int c;
	while ((c = getopt_long(argc, argv, "", lo, NULL)) != -1) {
		switch (c) {
		case 'V':
			snprintf(g_viewd, sizeof(g_viewd), "%s", optarg);
			break;
		case 'p':
			snprintf(g_pin_dir, sizeof(g_pin_dir), "%s", optarg);
			break;
		case 'n':
			g_iters = strtoull(optarg, NULL, 10);
			break;
		case 'o':
			if (parse_only(optarg)) {
				usage();
				return 2;
			}
			break;
		case 'c':
			g_churn_seconds = atoi(optarg);
			break;
		case 'b':
			do_bench = true;
			break;
		case 'C':
			cpu = atoi(optarg);
			break;
		case 'N':
			bench_n = strtoull(optarg, NULL, 10);
			break;
		default:
			usage();
			return 2;
		}
	}
	if (optind != argc || g_iters == 0) {
		usage();
		return 2;
	}
	if (geteuid() != 0) {
		fprintf(stderr, "view_selftest: needs root (tern_viewd, raw setresuid)\n");
		return 2;
	}
	g_controller = getpid();
	atexit(stop_viewd);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	set_name("view_selftest");

	if (do_bench)
		return bench(cpu, bench_n);

	int failed = 0;
	printf("view_selftest iters=%llu viewd=%s pin_dir=%s\n", (unsigned long long)g_iters, g_viewd,
	       g_pin_dir);
	if (g_only & 0x3ffu) // S0..S9
		failed += phase(TV_DEFAULT_NSLOTS_LOG2, false);
	if (want(10))
		failed += phase(4, true);
	printf("view_selftest %s (%d failure%s)\n", failed ? "FAIL" : "PASS", failed,
	       failed == 1 ? "" : "s");
	return failed ? 1 : 0;
}
