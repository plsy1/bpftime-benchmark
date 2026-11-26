// SPDX-License-Identifier: (MIT OR GPL-2.0)
//
// Kernel thread view writer (Dview). Keeps one tern_view_slot per thread,
// {tid, tgid, kuid, kgid, comm}, in a BPF_F_MMAPABLE array that the runtime maps
// read-only (layout and seqlock protocol: runtime/include/bpftime_view_abi.h).
//
// Hooks (6.12 BTF prototypes checked against the BTF dump of this machine):
//   tp_btf/task_newtask(task, clone_flags)        full fill of the new task
//   fexit|fentry|kprobe commit_creds(new)          uid/gid of current
//   tp_btf/task_rename(task, comm)                 comm (task may not be current)
//   tp_btf/sched_process_exec(p, old_pid, bprm)    full fill after exec
//   tp_btf/sched_process_exit(task)                clear (6.12: one argument)
// The loader (tern_viewd.c) picks exactly one commit_creds program: fexit, else
// fentry, else kprobe (the other two are not loaded).
//
// Invariants (spike record):
//  I-a  Every task passes task_newtask before it runs any user code (in
//       copy_process the hook fires after attach_pid and before
//       wake_up_new_task), and that hook rewrites the whole slot of its tid.
//       So a stale slot left behind by a missed exit (the old tid of a
//       non-leader exec, a copy_process that fails after the hook) can only
//       be read by a live task holding the same tid, and that task passed the
//       hook after the stale entry was written: the slot was overwritten.
//  I-b  Each hook writes only the fields it is responsible for and sets only
//       their valid bits (creds: uid/gid, rename: comm). On a key mismatch
//       (slot collision, or a task that existed before the loader) it rekeys
//       the slot: tid/tgid/start_time are rewritten and the valid bits start
//       over from TV_F_IDS plus its own bit. A reader needs
//       (flags & need) == need, so a half-filled slot never answers for the
//       fields it lacks.
//
// Declared residual races (observed through the selftest S9 and counters):
//  1. A sibling renames a new thread through /proc between attach_pid and
//     task_newtask: the rename hook writes the new name, then newtask copies
//     p->comm, which the rename may not have reached yet. A window of a few
//     instructions.
//  2. Two concurrent renames of one task: on 6.12 trace_task_rename runs under
//     task_lock together with the copy, so the order of slot writes is the
//     order of copies; on later kernels without the lock the last name in
//     the slot may differ from the last one copied.
#include "vmlinux.h"
#include <bpf/bpf_core_read.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>

#include "bpftime_view_abi.h"

char LICENSE[] SEC("license") = "Dual MIT/GPL";

// include/linux/sched.h; vmlinux.h carries no macros.
#define PF_KTHREAD 0x00200000

// Writers spin at most this many times for a slot lock. A holder is another
// hook on another CPU in a critical section of a few dozen instructions (one
// 16-byte probe read at most), and every failed iteration costs a cache-line
// transfer, so 64 rounds cover it many times over. On failure the slot is
// made STALE: the reader falls back to its syscall, a lost update costs time,
// never a wrong value.
#ifndef TV_LOCK_SPIN
#define TV_LOCK_SPIN 1024
#endif

#define TV_READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))

// Set by the loader before load (power of two minus one); rodata is frozen at
// load, so the verifier sees a constant and the index is bounded.
const volatile __u32 nslots_mask = (1u << TV_DEFAULT_NSLOTS_LOG2) - 1;

// Index 0: tern_view_hdr (same size as a slot), index 1 + (tid & mask): slots.
// max_entries is overridden by the loader to 1 + nslots.
struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(map_flags, BPF_F_MMAPABLE);
	__uint(max_entries, 1 + (1u << TV_DEFAULT_NSLOTS_LOG2));
	__type(key, __u32);
	__type(value, struct tern_view_slot);
} tv_slots SEC(".maps");

struct {
	__uint(type, BPF_MAP_TYPE_PERCPU_ARRAY);
	__uint(max_entries, TV_ST__COUNT);
	__type(key, __u32);
	__type(value, __u64);
} tv_stats SEC(".maps");

struct tv_key {
	__u32 tid, tgid;
	__u64 start_time;
};

static __always_inline void stat_inc(__u32 idx)
{
	__u64 *v = bpf_map_lookup_elem(&tv_stats, &idx);
	// Per-CPU and tracing programs do not nest on one CPU: no atomic needed.
	if (v)
		*v += 1;
}

static __always_inline struct tern_view_slot *slot_of(__u32 tid)
{
	__u32 k = 1 + (tid & nslots_mask);
	return bpf_map_lookup_elem(&tv_slots, &k);
}

static __always_inline bool view_dead(void)
{
	__u32 z = 0;
	struct tern_view_hdr *h = (void *)bpf_map_lookup_elem(&tv_slots, &z);
	return h && TV_READ_ONCE(h->state) == TV_STATE_DEAD;
}

// All read-modify-writes of seq and flags use the FETCH forms of the BPF
// atomics. On x86 every BPF atomic is a lock-prefixed instruction anyway; on
// arm64 the JIT gives only the FETCH forms (and xchg/cmpxchg) full ordering,
// which the unlock needs as its release. barrier_var() makes the old value
// "used", so clang (-mcpu=v3) cannot pick the non-fetch encoding.
static __always_inline void flags_or(struct tern_view_slot *s, __u32 bits)
{
	__u32 old = __sync_fetch_and_or(&s->flags, bits);
	barrier_var(old);
}

// Clears every valid bit (and STALE) at the start of a critical section that
// rewrites the slot's key or all of its fields. A writer that fails to take
// the lock during the section sets STALE with an atomic OR, which therefore
// survives: the bits of this writer are ORed in afterwards, never stored.
static __always_inline void flags_clear(struct tern_view_slot *s)
{
	__u32 old = __sync_lock_test_and_set(&s->flags, 0);
	barrier_var(old);
}

static __always_inline bool slot_lock(struct tern_view_slot *s)
{
	for (int i = 0; i < TV_LOCK_SPIN; i++) {
		__u32 v = TV_READ_ONCE(s->seq);
		if (v & 1)
			continue;
		if (__sync_val_compare_and_swap(&s->seq, v, v + 1) == v)
			return true;
	}
	// Without the lock: the holder's flag updates are atomic ORs, so this
	// STALE stays set until the next full refresh or rekey. The one way to
	// lose it is a holder whose flags_clear comes after this OR; that holder
	// rekeys or refills the slot and claims only the fields it writes
	// itself, and the update lost here is for another field (only the task
	// itself commits its creds; on 6.12 renames of one task are serialized
	// by task_lock, the tracepoint included).
	flags_or(s, TV_F_STALE);
	stat_inc(TV_ST_LOCK_FAIL);
	return false;
}

static __always_inline void slot_unlock(struct tern_view_slot *s)
{
	// `stop` stores DEAD and then takes every slot's lock to set STALE. A
	// writer that takes a slot after that sweep passed it sees DEAD here
	// (the sweep's cmpxchg orders the store before our cmpxchg), so no slot
	// written after the sweep is left without STALE.
	if (view_dead()) {
		flags_or(s, TV_F_STALE);
		stat_inc(TV_ST_DEAD_WRITE);
	}
	__u32 old = __sync_fetch_and_add(&s->seq, 1);
	barrier_var(old);
}

// Rewrites the key and clears all valid bits; the caller ORs in what it fills.
static __always_inline void set_key(struct tern_view_slot *s, const struct tv_key *k)
{
	__u32 old = s->tid;
	if (old && old != k->tid)
		stat_inc(TV_ST_COLLISION);
	flags_clear(s);
	s->tid = k->tid;
	s->tgid = k->tgid;
	s->start_time = k->start_time;
}

static __always_inline bool key_matches(const struct tern_view_slot *s, const struct tv_key *k)
{
	return s->tid == k->tid && s->tgid == k->tgid;
}

// Full refresh from a task the hook may dereference (BTF pointer): newtask
// (p not running yet) and exec (p == current, after its rename and
// commit_creds).
static __always_inline void fill_full(struct tern_view_slot *s, struct task_struct *t,
				      const struct tv_key *k)
{
	set_key(s, k);
	s->uid = BPF_CORE_READ(t, cred, uid.val);
	s->gid = BPF_CORE_READ(t, cred, gid.val);
	__builtin_memset(s->comm, 0, sizeof(s->comm));
	// task->comm is NUL padded; the _str read stops at the NUL and the
	// memset above keeps the tail zero whatever the source holds.
	bpf_probe_read_kernel_str(s->comm, sizeof(s->comm), &t->comm);
	flags_or(s, TV_F_ALL);
}

// commit_creds always acts on current. Both the fexit form (after the
// commit) and the entry forms (before it, with the `new` argument) are exact
// for the only reader of a slot, its own thread: that thread is inside the
// syscall until commit_creds has returned. 6.12 commit_creds returns 0
// unconditionally.
static __always_inline void creds_update(const struct tv_key *k, __u32 uid, __u32 gid)
{
	struct tern_view_slot *s = slot_of(k->tid);
	if (!s || !slot_lock(s))
		return;
	__u32 writer = TV_W_CREDS;
	if (!key_matches(s, k)) {
		set_key(s, k);
		stat_inc(TV_ST_REKEY);
		writer = TV_W_REKEY;
	}
	s->uid = uid;
	s->gid = gid;
	flags_or(s, TV_F_IDS | TV_F_CREDS);
	s->writer = writer;
	stat_inc(TV_ST_CREDS);
	slot_unlock(s);
}

static __always_inline struct tv_key key_of(struct task_struct *t)
{
	struct tv_key k = {
		.tid = (__u32)t->pid,
		.tgid = (__u32)t->tgid,
		.start_time = t->start_time,
	};
	return k;
}

// In copy_process after attach_pid and before wake_up_new_task: covers every
// copy_process caller (fork, vfork, clone, clone3, pthread_create, io
// workers). The child has not run, so its comm and cred are those it will
// start with.
SEC("tp_btf/task_newtask")
int BPF_PROG(on_newtask, struct task_struct *p, unsigned long clone_flags)
{
	if (p->flags & PF_KTHREAD)
		return 0;
	struct tv_key k = key_of(p);
	struct tern_view_slot *s = slot_of(k.tid);
	if (!s || !slot_lock(s))
		return 0;
	fill_full(s, p, &k);
	s->writer = TV_W_NEWTASK;
	stat_inc(TV_ST_NEWTASK);
	slot_unlock(s);
	return 0;
}

// After commit_creds: current->cred == new. Preferred mode.
SEC("fexit/commit_creds")
int BPF_PROG(on_creds_fexit, struct cred *new, int ret)
{
	struct task_struct *t = bpf_get_current_task_btf();
	if (ret != 0 || (t->flags & PF_KTHREAD))
		return 0;
	struct tv_key k = key_of(t);
	creds_update(&k, new->uid.val, new->gid.val);
	return 0;
}

// Fallback 1: entry, from the argument (see creds_update).
SEC("?fentry/commit_creds")
int BPF_PROG(on_creds_fentry, struct cred *new)
{
	struct task_struct *t = bpf_get_current_task_btf();
	if (t->flags & PF_KTHREAD)
		return 0;
	struct tv_key k = key_of(t);
	creds_update(&k, new->uid.val, new->gid.val);
	return 0;
}

// Fallback 2: kprobe at entry. No BTF pointers here: every field is read with
// bpf_probe_read_kernel (CO-RE relocated).
SEC("?kprobe/commit_creds")
int BPF_KPROBE(on_creds_kprobe, struct cred *new)
{
	struct task_struct *t = (struct task_struct *)bpf_get_current_task();
	if (BPF_CORE_READ(t, flags) & PF_KTHREAD)
		return 0;
	struct tv_key k = {
		.tid = (__u32)BPF_CORE_READ(t, pid),
		.tgid = (__u32)BPF_CORE_READ(t, tgid),
		.start_time = BPF_CORE_READ(t, start_time),
	};
	creds_update(&k, BPF_CORE_READ(new, uid.val), BPF_CORE_READ(new, gid.val));
	return 0;
}

// The tracepoint fires before the new name is copied into t->comm (on 6.12
// under task_lock, right before strscpy_pad): only the argument is the new
// name. t may be another thread of the caller (/proc/<tid>/comm write, W8d).
// Exec passes kbasename(filename), which may be longer than 15 characters;
// the _str read truncates to 15 + NUL like strscpy_pad.
SEC("tp_btf/task_rename")
int BPF_PROG(on_rename, struct task_struct *t, const char *comm)
{
	// Kernel threads are renamed too (kthread_create names every new
	// kworker), but never read the view, and newtask skipped them: without
	// this check each such rename would rekey a slot and evict the user
	// thread that shares its index.
	if (t->flags & PF_KTHREAD)
		return 0;
	struct tv_key k = key_of(t);
	struct tern_view_slot *s = slot_of(k.tid);
	if (!s || !slot_lock(s))
		return 0;
	__u32 writer = TV_W_RENAME;
	if (!key_matches(s, &k)) {
		set_key(s, &k);
		stat_inc(TV_ST_REKEY);
		writer = TV_W_REKEY;
	}
	__builtin_memset(s->comm, 0, sizeof(s->comm));
	bpf_probe_read_kernel_str(s->comm, sizeof(s->comm), comm);
	flags_or(s, TV_F_IDS | TV_F_COMM);
	s->writer = writer;
	stat_inc(TV_ST_RENAME);
	slot_unlock(s);
	return 0;
}

// At the end of a successful exec: the exec rename and commit_creds(bprm->cred)
// are done. old_pid is current->pid read before the binary handler ran, i.e.
// before de_thread: for a non-leader thread it is the thread's old tid, which
// de_thread gave to the old leader and released without an exit tracepoint.
// Clear that slot when it still holds this thread group's entry (I-a makes it
// harmless if this ever misses; clearing keeps the slot free for a collider).
SEC("tp_btf/sched_process_exec")
int BPF_PROG(on_exec, struct task_struct *p, pid_t old_pid, struct linux_binprm *bprm)
{
	struct tv_key k = key_of(p);
	if ((__u32)old_pid != k.tid) {
		struct tern_view_slot *o = slot_of((__u32)old_pid);
		if (o && TV_READ_ONCE(o->tid) == (__u32)old_pid && TV_READ_ONCE(o->tgid) == k.tgid &&
		    slot_lock(o)) {
			if (o->tid == (__u32)old_pid && o->tgid == k.tgid) {
				o->tid = 0;
				flags_clear(o);
				stat_inc(TV_ST_EXEC_CLEAR);
			}
			slot_unlock(o);
		}
	}
	struct tern_view_slot *s = slot_of(k.tid);
	if (!s || !slot_lock(s))
		return 0;
	fill_full(s, p, &k);
	s->writer = TV_W_EXEC;
	stat_inc(TV_ST_EXEC);
	slot_unlock(s);
	return 0;
}

// In do_exit, once per thread. 6.12's tracepoint has one argument (later
// kernels add group_dead; reading only the first argument works on both).
// The start_time check keeps a thread whose slot was already taken over by
// a newer task of the same tid (impossible while the tid is held, but cheap)
// from clearing it.
SEC("tp_btf/sched_process_exit")
int BPF_PROG(on_exit, struct task_struct *p)
{
	struct tv_key k = key_of(p);
	struct tern_view_slot *s = slot_of(k.tid);
	// Unlocked pre-check: most exits (kthreads, colliders, threads that
	// predate the loader) do not own their slot and skip the lock.
	if (!s || TV_READ_ONCE(s->tid) != k.tid)
		return 0;
	if (!slot_lock(s))
		return 0;
	if (s->tid == k.tid && s->start_time == k.start_time) {
		s->tid = 0;
		flags_clear(s);
		stat_inc(TV_ST_EXIT);
	}
	slot_unlock(s);
	return 0;
}
