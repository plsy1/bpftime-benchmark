/* zpoline hook for libidc mode 4 (2026-12-08): loaded by libzpoline.so with dlmopen(LM_ID_NEWLM); sees every system call
 * issued from code that was mapped when zpoline rewrote it, and marks libidc's caches stale before an identity change
 * (same rules as mode 3's SIGSYS handler). The state lives at libidc's fixed address PS_FIXED. No kernel help. */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/sched.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#define PS_FIXED 0x6f0000002000UL
struct pstate { volatile uint64_t epoch; volatile int32_t shared_tls; volatile int32_t vfork_pending; };
typedef long (*syscall_fn_t)(long, long, long, long, long, long, long);
static syscall_fn_t next_sys_call;
static struct pstate *ps;
static volatile pid_t vfork_parent;
static long hook(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    int ident = 0;
    switch (nr) {
    case SYS_clone: case SYS_clone3: case SYS_fork: case SYS_vfork: case SYS_execve: case SYS_execveat:
    case SYS_exit: case SYS_exit_group: case SYS_setuid: case SYS_setgid: case SYS_setreuid: case SYS_setregid:
    case SYS_setresuid: case SYS_setresgid: case SYS_setfsuid: case SYS_setfsgid: case SYS_setgroups:
    case SYS_unshare: case SYS_setns: ident = 1; break;
    case SYS_prctl: ident = (a1 == PR_SET_NAME); break;
    }
    if (ident && ps) {
        uint64_t flags = 0; int vm_notls = 0, vfork_like = 0;
        if (nr == SYS_clone) flags = (uint64_t)a1;
        else if (nr == SYS_clone3) flags = *(uint64_t *)a1;
        if (nr == SYS_vfork) { vm_notls = 1; vfork_like = 1; }
        else if ((nr == SYS_clone || nr == SYS_clone3) && (flags & CLONE_VM) && !(flags & CLONE_SETTLS)) {
            vm_notls = 1; vfork_like = !!(flags & CLONE_VFORK);
        }
        pid_t me = (pid_t)next_sys_call(SYS_gettid, 0, 0, 0, 0, 0, 0);
        if (vm_notls && vfork_like) { __atomic_add_fetch(&ps->vfork_pending, 1, __ATOMIC_ACQ_REL); vfork_parent = me; }
        else if (vm_notls) ps->shared_tls = 1;
        if ((nr == SYS_execve || nr == SYS_execveat || nr == SYS_exit || nr == SYS_exit_group) && ps->vfork_pending > 0 && me != vfork_parent)
            __atomic_sub_fetch(&ps->vfork_pending, 1, __ATOMIC_ACQ_REL);
        if (nr == SYS_execve || nr == SYS_execveat) ps->shared_tls = 1;   /* a failed exec leaves the old image uncached */
        __atomic_add_fetch(&ps->epoch, 1, __ATOMIC_ACQ_REL);
    }
    return next_sys_call(nr, a1, a2, a3, a4, a5, a6);
}
int __hook_init(long placeholder __attribute__((unused)), void *sys_call_hook_ptr) {
    next_sys_call = *((syscall_fn_t *)sys_call_hook_ptr);
    void *m = mmap((void *)PS_FIXED, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m == (void *)PS_FIXED || (m == MAP_FAILED && errno == EEXIST)) ps = (struct pstate *)PS_FIXED;
    *((syscall_fn_t *)sys_call_hook_ptr) = hook;
    return 0;
}
