// Exactness test for LTTng-UST context fields (vtid, vpid, procname, vuid).
// Each event carries the kernel's answer (raw system calls) next to LTTng's context.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/futex.h>
#include "tp.h"

static void emit(int scen) {
    char comm[17] = {0};
    syscall(SYS_prctl, PR_GET_NAME, comm, 0, 0, 0);
    lttng_ust_tracepoint(c1, ev, scen, (int)syscall(SYS_gettid), (int)syscall(SYS_getpid),
                         (int)syscall(SYS_getuid), comm);
}
static void *thr(void *a) { emit((int)(long)a); return NULL; }

static char stk[1 << 16] __attribute__((aligned(16)));
static volatile pid_t ctid;
static int rawfn(void *a) { emit((int)(long)a); return 0; }
static void raw_thread(int scen) {   // CLONE_VM thread made without pthread: shares the caller's TLS
    int fl = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM |
             CLONE_CHILD_CLEARTID | CLONE_CHILD_SETTID;
    pid_t t = clone(rawfn, stk + sizeof stk, fl, (void *)(long)scen, NULL, NULL, &ctid);
    if (t < 0) { perror("clone"); return; }
    while (ctid) syscall(SYS_futex, &ctid, FUTEX_WAIT, ctid, NULL, NULL, 0);
}
static void waitall(void) { while (wait(NULL) > 0) ; }

int main(int argc, char **argv) {
    int root = (geteuid() == 0);
    emit(1);                                                   // 1 main thread
    pthread_t t; pthread_create(&t, 0, thr, (void *)2L); pthread_join(t, 0);   // 2 pthread
    if (fork() == 0) { emit(3); _exit(0); } waitall();         // 3 glibc fork
    if (vfork() == 0) { emit(4); _exit(0); } waitall();        // 4 vfork child
    if (_Fork() == 0) { emit(5); _exit(0); } waitall();        // 5 _Fork (no fork handlers)
    if (syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0) == 0) { emit(6); _exit(0); } waitall();  // 6 raw fork-like clone
    raw_thread(7); emit(17);                                   // 7 raw CLONE_VM thread; 17 main after it
    if (fork() == 0) {                                         // 8 cold: raw thread emits before its parent ever did
        raw_thread(8); emit(18); _exit(0);
    } waitall();
    prctl(PR_SET_NAME, "renamed-prctl"); emit(9);              // 9 rename via prctl
    pthread_setname_np(pthread_self(), "renamed-pthr"); emit(10);   // 10 rename via pthread_setname_np
    { char p[64]; snprintf(p, sizeof p, "/proc/self/task/%ld/comm", syscall(SYS_gettid));
      int fd = open(p, O_WRONLY); if (fd >= 0) { write(fd, "renamed-proc", 12); close(fd); } emit(11); } // 11 /proc comm
    if (root) {
        if (fork() == 0) { emit(112); syscall(SYS_setresuid, 65534, 65534, 0); emit(12); _exit(0); } waitall(); // 12 raw setresuid (warm cache first)
        if (fork() == 0) { emit(113); setresuid(65534, 65534, 0); emit(13); _exit(0); } waitall();              // 13 libc setresuid (warm cache first)
        pthread_create(&t, 0, thr, (void *)0L); pthread_join(t, 0);
    }
    return 0;
}
