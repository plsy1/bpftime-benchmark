/* SPDX-License-Identifier: MIT */
#ifndef BPFTIME_VIEW_ABI_H
#define BPFTIME_VIEW_ABI_H

/*
 * Kernel thread view ("Dview"): the layout shared by the kernel eBPF writer
 * (tools/view/view.bpf.c), its privileged loader (tools/view/tern_viewd.c),
 * the standalone selftest and the runtime's read-only reader
 * (runtime/src/kernel_view.hpp).
 *
 * The view is one BPF_MAP_TYPE_ARRAY with BPF_F_MMAPABLE and 64-byte values:
 * index 0 holds a tern_view_hdr, index 1 + (tid & (nslots - 1)) the slot of
 * thread tid (init pid namespace). The kernel keeps every slot current from
 * five hooks (task_newtask, commit_creds, task_rename, sched_process_exec,
 * sched_process_exit); the runtime maps the array PROT_READ and reads its own
 * thread's slot without a syscall.
 *
 * Seqlock: seq is even when the slot is stable and odd while a writer holds
 * it. Writers take it with a compare-and-swap from an even value to value+1
 * and release it with a fetch-and-add of 1 (both full barriers), so writers
 * on different CPUs (a /proc comm write racing the target's own setresuid)
 * exclude each other. A reader loads seq (acquire), the fields, a fence and
 * seq again, and retries or falls back when seq was odd or changed. A value
 * cannot carry a bpf_spin_lock: bpf_map_mmap refuses maps whose value has a
 * BTF record (kernel/bpf/syscall.c), hence the hand-made lock.
 *
 * Validity: a reader takes a slot only when tid and tgid equal its own key,
 * TV_F_STALE is clear and every bit it needs is set; anything else is a miss
 * and the caller uses its exact syscall path. Each hook sets only the bits of
 * the fields it wrote, so a slot rekeyed by a partial hook (a thread that
 * existed before the loader, or a slot collision) never claims fields it did
 * not fill.
 *
 * Usable from BPF C (include vmlinux.h first, which defines __VMLINUX_H__ and
 * the __u32/__u64 types), from C and from C++ (via <linux/types.h>). The
 * layout is fixed: TERN_VIEW_ABI changes with any change to it.
 */

#ifndef __VMLINUX_H__
#if defined(__linux__)
#include <linux/types.h>
#else
/* The runtime also builds on darwin (compat/darwin/include has a linux/bpf.h
 * shim but no linux/types.h), and bpf_helper.cpp includes this header there
 * through kernel_view.hpp. The view itself is Linux-only; only the layout
 * has to compile. */
#include <stdint.h>
typedef uint32_t __u32;
typedef uint64_t __u64;
#endif
#endif

#define TERN_VIEW_MAGIC 0x5745495654524554ull /* "TERNVIEW" little-endian */
#define TERN_VIEW_ABI 1

/* Valid bits in tern_view_slot.flags. */
#define TV_F_IDS 1u /* tid/tgid valid */
#define TV_F_CREDS 2u /* uid/gid valid */
#define TV_F_COMM 4u /* comm valid */
#define TV_F_ALL (TV_F_IDS | TV_F_CREDS | TV_F_COMM)
/* An update was lost (a writer could not take the lock, or the view is
 * stopping): the slot must not be used until a full refresh rewrites it. */
#define TV_F_STALE 0x80000000u

/* tern_view_hdr.state. INIT until the loader has attached every hook and
 * written the header; DEAD once `tern_viewd stop` began (slots are being made
 * STALE and the hooks are about to be detached). */
enum { TV_STATE_INIT = 0, TV_STATE_LIVE = 1, TV_STATE_DEAD = 2 };

/* tern_view_hdr.hook_mode: which commit_creds program is attached. */
enum { TV_HOOK_NONE = 0, TV_HOOK_FEXIT = 1, TV_HOOK_FENTRY = 2, TV_HOOK_KPROBE = 3 };

/* tern_view_slot.writer (debugging: the hook that wrote the slot last). */
enum {
	TV_W_NEWTASK = 1,
	TV_W_CREDS = 2,
	TV_W_RENAME = 3,
	TV_W_EXEC = 4,
	TV_W_REKEY = 5,
};

/* Per-CPU counters of the view program (tv_stats map, u64 per index); the
 * loader's `status` sums them. Not part of the reader ABI. */
enum {
	TV_ST_NEWTASK = 0, /* full fill at task_newtask */
	TV_ST_CREDS, /* commit_creds update (any hook mode) */
	TV_ST_RENAME, /* task_rename update */
	TV_ST_EXEC, /* full fill at sched_process_exec */
	TV_ST_EXIT, /* slot cleared at sched_process_exit */
	TV_ST_REKEY, /* a partial hook (creds/rename) took over a slot */
	TV_ST_COLLISION, /* a slot holding another live-or-stale tid was taken over */
	TV_ST_LOCK_FAIL, /* lock not taken in the spin bound: slot made STALE */
	TV_ST_DEAD_WRITE, /* write after state DEAD: slot made STALE */
	TV_ST_EXEC_CLEAR, /* old tid of a non-leader exec cleared */
	TV_ST__COUNT,
};

/* 64 bytes, one cache line. The value area of an mmapable array starts page
 * aligned, so every slot is line aligned and comm is 8-byte aligned (a reader
 * may load it as two u64). */
struct tern_view_slot {
	__u32 seq; /* even = stable, odd = a writer holds the slot */
	__u32 tid, tgid; /* init pid namespace; tid == 0: empty */
	__u32 flags; /* TV_F_* */
	__u32 uid, gid; /* cred->uid.val / gid.val: kuid/kgid (init user ns),
			   the same values bpf_get_current_uid_gid returns */
	__u64 start_time; /* task->start_time; exit clears only on a match */
	char comm[16]; /* <= 15 chars, NUL padded (strscpy_pad semantics) */
	__u32 writer, _r; /* TV_W_* of the last writer (debugging) */
	__u64 _pad;
};

/* Index 0 of the map, 64 bytes. Written by the loader through an RW mapping;
 * state is stored last (release). */
struct tern_view_hdr {
	__u64 magic; /* TERN_VIEW_MAGIC */
	__u32 abi, nslots, state, hook_mode; /* nslots: power of two */
	__u64 pidns_ino, pidns_dev; /* stat("/proc/self/ns/pid") of the loader */
	__u32 loader_pid, _r;
	__u64 _pad[2];
};

/* Slot index of thread tid in the map (index 0 is the header). */
#define TV_SLOT_INDEX(tid, nslots) (1u + ((__u32)(tid) & ((__u32)(nslots) - 1u)))

/* Defaults shared by the loader and the runtime. 2^18 slots (16 MiB): with
 * ~1100 threads on the machine a given thread shares its slot with another
 * one with probability ~0.4% (1.7% at 2^16), so an nginx run rarely has a
 * worker that falls back for its whole life. */
#define TV_DEFAULT_NSLOTS_LOG2 18
#define TV_DEFAULT_PIN "/sys/fs/bpf/tern_view/view"

#ifdef __cplusplus
#define TV_STATIC_ASSERT(c, m) static_assert(c, m)
#else
#define TV_STATIC_ASSERT(c, m) _Static_assert(c, m)
#endif
TV_STATIC_ASSERT(sizeof(struct tern_view_slot) == 64, "tern_view_slot is 64 bytes");
TV_STATIC_ASSERT(sizeof(struct tern_view_hdr) == 64, "tern_view_hdr is 64 bytes");
TV_STATIC_ASSERT(__builtin_offsetof(struct tern_view_slot, comm) == 32,
		 "comm is 8-byte aligned at offset 32");
TV_STATIC_ASSERT(__builtin_offsetof(struct tern_view_hdr, state) == 16,
		 "hdr.state offset is part of the ABI");
#undef TV_STATIC_ASSERT

#endif /* BPFTIME_VIEW_ABI_H */
