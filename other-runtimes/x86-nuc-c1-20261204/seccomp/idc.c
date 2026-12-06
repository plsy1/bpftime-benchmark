/* Identity cache with three ways to keep it right, selected by IDC_MODE:
 *   0: cache, invalidated by a fork handler and libc set*id wrappers (as Tern and LTTng-UST do)
 *   1: cache, invalidated by the kernel: a seccomp filter sends the rare calls that change identity
 *      (clone*, fork, vfork, exec*, exit*, set*id, setgroups, prctl(PR_SET_NAME), unshare, setns)
 *      to a supervisor process (SECCOMP_RET_USER_NOTIF), which marks the caller's caches stale
 *      and lets the call continue (SECCOMP_USER_NOTIF_FLAG_CONTINUE)
 *   2: a system call per query (exact reference)
 *   3: cache, invalidated in-process: the same calls hit SECCOMP_RET_TRAP unless issued from a trampoline page at a
 *      fixed address (instruction-pointer allowlist); the SIGSYS handler marks the caches stale and resumes the
 *      thread at a per-call-site trampoline (syscall; jmp back) that the filter allows. No supervisor process.
 *      rt_sigprocmask is trapped too, to keep SIGSYS deliverable (glibc blocks all signals around clone).
 * Per-thread cache; per-process state written by the supervisor with process_vm_writev. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <spawn.h>
#ifndef SECCOMP_FILTER_FLAG_TSYNC_ESRCH
#define SECCOMP_FILTER_FLAG_TSYNC_ESRCH (1UL << 4)
#endif

struct pstate { volatile uint64_t epoch; volatile int32_t shared_tls; volatile int32_t vfork_pending; };
static struct pstate ps __attribute__((aligned(64)));   /* private per process; forks inherit it */
static int mode;
static __thread struct { uint64_t epoch; int valid; int tid, pid, uid, gid; char comm[16]; } tc;

static void fill(void) {
    tc.epoch = __atomic_load_n(&ps.epoch, __ATOMIC_ACQUIRE);
    tc.tid = syscall(SYS_gettid); tc.pid = syscall(SYS_getpid);
    tc.uid = syscall(SYS_getuid); tc.gid = syscall(SYS_getgid);
    syscall(SYS_prctl, PR_GET_NAME, tc.comm, 0, 0, 0);
    tc.valid = 1;
}
static inline int fresh(void) {
    if (mode == 2) return 0;
    if ((mode == 1 || mode == 3) && (ps.shared_tls | ps.vfork_pending)) return 0;
    return tc.valid && tc.epoch == __atomic_load_n(&ps.epoch, __ATOMIC_ACQUIRE);
}
int idc_tid(void) { if (!fresh()) { if (mode == 2 || ((mode == 1 || mode == 3) && (ps.shared_tls | ps.vfork_pending))) return syscall(SYS_gettid); fill(); } return tc.tid; }
int idc_pid(void) { if (!fresh()) { if (mode == 2 || ((mode == 1 || mode == 3) && (ps.shared_tls | ps.vfork_pending))) return syscall(SYS_getpid); fill(); } return tc.pid; }
int idc_uid(void) { if (!fresh()) { if (mode == 2 || ((mode == 1 || mode == 3) && (ps.shared_tls | ps.vfork_pending))) return syscall(SYS_getuid); fill(); } return tc.uid; }
void idc_comm(char *out) {
    if (!fresh()) { if (mode == 2 || ((mode == 1 || mode == 3) && (ps.shared_tls | ps.vfork_pending))) { syscall(SYS_prctl, PR_GET_NAME, out, 0, 0, 0); return; } fill(); }
    memcpy(out, tc.comm, 16);
}
static void bump_local(void) { __atomic_add_fetch(&ps.epoch, 1, __ATOMIC_RELEASE); }

/* ---- mode 0: libc interposition ---- */
static void atfork_child(void) { bump_local(); }
#define WRAP(name, proto, args) int name proto { static int (*real) proto; if (!real) real = dlsym(RTLD_NEXT, #name); \
    int r = real args; if (mode == 0) bump_local(); return r; }
WRAP(setuid, (uid_t a), (a))
WRAP(setgid, (gid_t a), (a))
WRAP(setreuid, (uid_t a, uid_t b), (a, b))
WRAP(setregid, (gid_t a, gid_t b), (a, b))
WRAP(setresuid, (uid_t a, uid_t b, uid_t c), (a, b, c))
WRAP(setresgid, (gid_t a, gid_t b, gid_t c), (a, b, c))

/* ---- mode 1: seccomp user notification ---- */
static const int trapped[] = { SYS_clone, SYS_clone3, SYS_fork, SYS_vfork, SYS_execve, SYS_execveat, SYS_exit, SYS_exit_group,
    SYS_setuid, SYS_setgid, SYS_setreuid, SYS_setregid, SYS_setresuid, SYS_setresgid, SYS_setfsuid, SYS_setfsgid,
    SYS_setgroups, SYS_unshare, SYS_setns };
static int install_filter(void) {
    struct sock_filter f[64]; int n = 0, nt = sizeof trapped / sizeof trapped[0];
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
    /* layout after this point: nt trapped checks, prctl check, ALLOW, prctl arg check, NOTIF */
    for (int i = 0; i < nt; i++)   /* jump to NOTIF: skip remaining checks + prctl check + ALLOW + 2 prctl-arg insns */
        f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, trapped[i], (nt - 1 - i) + 1 + 1 + 2, 0);
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_prctl, 1, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]));
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, PR_SET_NAME, 0, 1);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_USER_NOTIF);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    /* fix: the trapped-number jumps must land on the USER_NOTIF return (index n-2) */
    for (int i = 0; i < nt; i++) f[4 + i].jt = (n - 2) - (4 + i) - 1;
    struct sock_fprog prog = { .len = n, .filter = f };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return -1;
    return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER | SECCOMP_FILTER_FLAG_TSYNC | SECCOMP_FILTER_FLAG_TSYNC_ESRCH, &prog);
}
static void wr(pid_t tid, void *addr, const void *val, size_t len) {
    struct iovec l = { (void *)val, len }, r = { addr, len };
    process_vm_writev(tid, &l, 1, &r, 1, 0);
}
static long rd64(pid_t tid, uint64_t addr) {
    uint64_t v = 0; struct iovec l = { &v, 8 }, r = { (void *)addr, 8 };
    return process_vm_readv(tid, &l, 1, &r, 1, 0) == 8 ? (long)v : -1;
}
static void supervise(int nfd) {
    struct seccomp_notif *req = calloc(1, 4096); struct seccomp_notif_resp *resp = calloc(1, 4096);
    long count = 0; pid_t vfork_parent = 0; const char *log = getenv("IDC_SUPLOG");
    for (;;) {
        struct pollfd p = { nfd, POLLIN, 0 };
        if (poll(&p, 1, -1) < 0) { if (errno == EINTR) continue; break; }
        if (p.revents & (POLLHUP | POLLERR | POLLNVAL)) break;
        memset(req, 0, sizeof *req);
        if (ioctl(nfd, SECCOMP_IOCTL_NOTIF_RECV, req)) { if (errno == EINTR || errno == ENOENT) continue; break; }
        pid_t t = req->pid; int nr = req->data.nr; count++;
        struct pstate cur; struct iovec l = { &cur, sizeof cur }, r = { &ps, sizeof cur };
        int have = process_vm_readv(t, &l, 1, &r, 1, 0) == sizeof cur;
        if (have) {
            uint64_t flags = 0; int clone_vm_notls = 0, is_vfork = 0;
            if (nr == SYS_clone) flags = req->data.args[0];
            else if (nr == SYS_clone3) { long v = rd64(t, req->data.args[0]); flags = v < 0 ? (CLONE_VM) : (uint64_t)v; }
            if (nr == SYS_vfork) { clone_vm_notls = 1; is_vfork = 1; }
            if ((nr == SYS_clone || nr == SYS_clone3) && (flags & CLONE_VM) && !(flags & CLONE_SETTLS)) {
                clone_vm_notls = 1; is_vfork = !!(flags & CLONE_VFORK);
            }
            if (clone_vm_notls) {
                if (is_vfork) { int v = cur.vfork_pending + 1; wr(t, (void *)&ps.vfork_pending, &v, 4); vfork_parent = t; }
                else { int v = 1; wr(t, (void *)&ps.shared_tls, &v, 4); }
            }
            if ((nr == SYS_execve || nr == SYS_execveat || nr == SYS_exit || nr == SYS_exit_group) && cur.vfork_pending > 0 && t != vfork_parent) {
                int v = cur.vfork_pending - 1; wr(t, (void *)&ps.vfork_pending, &v, 4);
            }
            uint64_t e = cur.epoch + 1; wr(t, (void *)&ps.epoch, &e, 8);
        }
        if (log) dprintf(2, "SUP nr=%d tid=%d have=%d\n", nr, t, have);
        memset(resp, 0, sizeof *resp);
        resp->id = req->id; resp->flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
        ioctl(nfd, SECCOMP_IOCTL_NOTIF_SEND, resp);
    }
    if (log) dprintf(2, "SUP done, %ld notifications\n", count);
}
static void send_fd(int sock, int fd) {
    char c = 'x'; struct iovec io = { &c, 1 }; char buf[CMSG_SPACE(sizeof(int))]; memset(buf, 0, sizeof buf);
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = buf, .msg_controllen = sizeof buf };
    struct cmsghdr *cm = CMSG_FIRSTHDR(&m); cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(cm), &fd, sizeof fd); sendmsg(sock, &m, 0);
}
static int recv_fd(int sock) {
    char c; struct iovec io = { &c, 1 }; char buf[CMSG_SPACE(sizeof(int))];
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = buf, .msg_controllen = sizeof buf };
    if (recvmsg(sock, &m, 0) <= 0) return -1;
    int fd; memcpy(&fd, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof fd); return fd;
}
/* v2 (12-04): the supervisor is Tern's bpftime-notify-helper, started with posix_spawn (exec at once:
 * a forked copy of a multithreaded process must not run ordinary code), the socket on fd 3; same state
 * layout (epoch, uncached = shared_tls, vfork_pending). The in-library supervise() above is unused. */
struct idc_hello { uint64_t state_addr; int32_t pid; int32_t version; };
static void send_hello(int sock, int fd) {
    struct idc_hello h = { (uint64_t)(uintptr_t)&ps, (int32_t)getpid(), 1 };
    struct iovec io = { &h, sizeof h }; char buf[CMSG_SPACE(sizeof(int))]; memset(buf, 0, sizeof buf);
    struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = buf, .msg_controllen = sizeof buf };
    struct cmsghdr *cm = CMSG_FIRSTHDR(&m); cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(cm), &fd, sizeof fd); sendmsg(sock, &m, MSG_NOSIGNAL);
}

/* ---- mode 3: SECCOMP_RET_TRAP + instruction-pointer allowlist, in-process SIGSYS handler ---- */
#include <ucontext.h>
#define TRAMP_ADDR 0x6f0000000000UL
#define TRAMP_SIZE 4096
#define NTRAMP (TRAMP_SIZE / 16)
static volatile uint64_t tramp_key[NTRAMP];          /* return address served by each 16-byte entry */
static pid_t vfork_parent3;
static __thread uint64_t sigset_copy;                /* rt_sigprocmask argument with SIGSYS removed */
static unsigned char *tramp;
static uint64_t tramp_for(uint64_t ret) {
    unsigned h = (unsigned)((ret >> 2) * 2654435761u) % NTRAMP;
    for (unsigned i = 0; i < NTRAMP; i++) {
        unsigned k = (h + i) % NTRAMP; uint64_t cur = __atomic_load_n(&tramp_key[k], __ATOMIC_ACQUIRE);
        if (cur == ret) return TRAMP_ADDR + k * 16;
        if (cur == 0) {
            uint64_t want = 0;
            if (__atomic_compare_exchange_n(&tramp_key[k], &want, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                unsigned char *e = tramp + k * 16;              /* syscall; movabs $ret,%r11; jmp *%r11 */
                e[0] = 0x0f; e[1] = 0x05; e[2] = 0x49; e[3] = 0xbb; memcpy(e + 4, &ret, 8);
                e[12] = 0x41; e[13] = 0xff; e[14] = 0xe3; e[15] = 0xcc;
                __atomic_store_n(&tramp_key[k], ret, __ATOMIC_RELEASE);
                return TRAMP_ADDR + k * 16;
            }
            while (__atomic_load_n(&tramp_key[k], __ATOMIC_ACQUIRE) == 1) ;
            if (__atomic_load_n(&tramp_key[k], __ATOMIC_ACQUIRE) == ret) return TRAMP_ADDR + k * 16;
        }
    }
    return 0;
}
static void on_sigsys(int sig, siginfo_t *si, void *ctx) {
    (void)sig;
    ucontext_t *uc = ctx; greg_t *g = uc->uc_mcontext.gregs;
    if (si->si_code != 1 /* SYS_SECCOMP */) return;
    int nr = si->si_syscall;
    if (nr == SYS_rt_sigprocmask) {
        uint64_t set = 0; struct iovec l = { &set, 8 }, r = { (void *)g[REG_RSI], 8 };
        if (process_vm_readv(getpid(), &l, 1, &r, 1, 0) == 8) {
            sigset_copy = set & ~(1ULL << (SIGSYS - 1)); g[REG_RSI] = (greg_t)&sigset_copy;
        }
    } else {
        uint64_t flags = 0; int vm_notls = 0, vfork_like = 0;
        if (nr == SYS_clone) flags = (uint64_t)g[REG_RDI];
        else if (nr == SYS_clone3) {
            struct iovec l = { &flags, 8 }, r = { (void *)g[REG_RDI], 8 };
            if (process_vm_readv(getpid(), &l, 1, &r, 1, 0) != 8) flags = CLONE_VM;
        }
        if (nr == SYS_vfork) { vm_notls = 1; vfork_like = 1; }
        else if ((nr == SYS_clone || nr == SYS_clone3) && (flags & CLONE_VM) && !(flags & CLONE_SETTLS)) {
            vm_notls = 1; vfork_like = !!(flags & CLONE_VFORK);
        }
        pid_t me = (pid_t)syscall(SYS_gettid);
        if (vm_notls && vfork_like) { __atomic_add_fetch(&ps.vfork_pending, 1, __ATOMIC_ACQ_REL); vfork_parent3 = me; }
        else if (vm_notls) ps.shared_tls = 1;
        if ((nr == SYS_execve || nr == SYS_execveat || nr == SYS_exit || nr == SYS_exit_group) && ps.vfork_pending > 0 && me != vfork_parent3)
            __atomic_sub_fetch(&ps.vfork_pending, 1, __ATOMIC_ACQ_REL);
        if (nr == SYS_execve || nr == SYS_execveat) ps.shared_tls = 1;   /* if the exec fails, the old image runs uncached */
        __atomic_add_fetch(&ps.epoch, 1, __ATOMIC_ACQ_REL);
    }
    uint64_t t = tramp_for((uint64_t)g[REG_RIP]);
    if (!t) { g[REG_RAX] = -ENOSYS; return; }                 /* table full: the call fails (counted by the caller) */
    g[REG_RIP] = (greg_t)t; g[REG_RAX] = nr;
}
static int install_trap_filter(void) {
    struct sock_filter f[64]; int n = 0, nt = sizeof trapped / sizeof trapped[0];
    const uint32_t ip_off = offsetof(struct seccomp_data, instruction_pointer);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0);
    int allow0 = n; f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
    int first = n;
    for (int i = 0; i < nt; i++) f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, trapped[i], 0, 0);
    int j_prctl = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_prctl, 0, 0);
    int j_mask = n;  f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_rt_sigprocmask, 0, 0);
    int allow = n;   f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    int prctl_blk = n;
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]));
    int j_pn = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, PR_SET_NAME, 0, 0);
    int mask_blk = n;
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]));
    int j_unb = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SIG_UNBLOCK, 0, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1]));
    int j_lo = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1]) + 4);
    int j_hi = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 0);
    int chk = n;   /* instruction pointer in [TRAMP_ADDR, TRAMP_ADDR + TRAMP_SIZE] -> allow, else trap */
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, ip_off + 4);
    int j_iph = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)(TRAMP_ADDR >> 32), 0, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, ip_off);
    int j_ipl = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, (uint32_t)TRAMP_ADDR, 0, 0);
    int j_iph2 = n; f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGT | BPF_K, (uint32_t)TRAMP_ADDR + TRAMP_SIZE, 0, 0);
    int allow2 = n; f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    int trap = n;   f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP);
#define TO(i, tgt) ((unsigned char)((tgt) - (i) - 1))
    for (int i = 0; i < nt; i++) f[first + i].jt = TO(first + i, chk);
    f[j_prctl].jt = TO(j_prctl, prctl_blk); f[j_mask].jt = TO(j_mask, mask_blk);
    f[j_pn].jt = TO(j_pn, chk); f[j_pn].jf = TO(j_pn, allow2);
    f[j_unb].jt = TO(j_unb, allow2);
    f[j_lo].jf = TO(j_lo, chk);                    /* set pointer low word != 0 -> check */
    f[j_hi].jt = TO(j_hi, allow2); f[j_hi].jf = TO(j_hi, chk);   /* NULL set -> allow */
    f[j_iph].jf = TO(j_iph, trap);
    f[j_ipl].jf = TO(j_ipl, trap);
    f[j_iph2].jt = TO(j_iph2, trap);
    (void)allow0; (void)allow;
    struct sock_fprog prog = { .len = n, .filter = f };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return -1;
    return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &prog);
}
static int setup_trap(void) {
    tramp = mmap((void *)TRAMP_ADDR, TRAMP_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (tramp != (void *)TRAMP_ADDR) return -1;
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_sigsys; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigfillset(&sa.sa_mask);
    if (sigaction(SIGSYS, &sa, NULL)) return -1;
    if (prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 2 && getenv("IDC_TRAP_ACTIVE")) return 0;   /* exec'd image: filter inherited */
    if (install_trap_filter() != 0) return -1;
    setenv("IDC_TRAP_ACTIVE", "1", 1);
    return 0;
}
__attribute__((constructor)) static void idc_init(void) {
    const char *m = getenv("IDC_MODE"); mode = m ? atoi(m) : 0;
    if (mode == 0) pthread_atfork(NULL, NULL, atfork_child);
    if (mode == 3) { if (setup_trap() != 0) mode = 2; return; }
    if (mode != 1) return;
    const char *hp = getenv("IDC_HELPER");
    if (!hp) hp = "/home/y/src/bpftime-x86-runs/paper-20261124/builds/dsec2/bpftime-notify-helper";  /* fixed helper (--detach) */
    int sv[2]; if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) { mode = 2; return; }
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa); posix_spawn_file_actions_adddup2(&fa, sv[1], 3);
    char *argv[] = { "bpftime-notify-helper", "--detach", NULL }; char *envp[] = { NULL }; pid_t hpid;
    int rc = posix_spawn(&hpid, hp, &fa, NULL, argv, envp); posix_spawn_file_actions_destroy(&fa); close(sv[1]);
    if (rc) { close(sv[0]); mode = 2; return; }          /* fail safe: exact by system calls */
    waitpid(hpid, NULL, 0);                               /* the detached supervisor is not our child */
    int nfd = install_filter();
    if (nfd < 0) { close(sv[0]); mode = 2; return; }
    send_hello(sv[0], nfd); close(nfd); close(sv[0]);
}
