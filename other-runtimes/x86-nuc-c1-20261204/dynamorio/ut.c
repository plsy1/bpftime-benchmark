// uftrace exactness test: each scenario calls probe(scen) and prints the kernel's tid/pid.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/futex.h>
__attribute__((noinline, used)) int probe(int scen) {
    dprintf(2, "TRUTH scen=%d tid=%ld pid=%ld\n", scen, syscall(SYS_gettid), syscall(SYS_getpid));
    return scen;
}
static void *thr(void *a) { probe((int)(long)a); return NULL; }
static char stk[1 << 16] __attribute__((aligned(16)));
static volatile pid_t ctid;
static int rawfn(void *a) { probe((int)(long)a); return 0; }
static void raw_thread(int scen) {
    int fl = CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|CLONE_SYSVSEM|CLONE_CHILD_CLEARTID|CLONE_CHILD_SETTID;
    clone(rawfn, stk + sizeof stk, fl, (void *)(long)scen, NULL, NULL, &ctid);
    while (ctid) syscall(SYS_futex, &ctid, FUTEX_WAIT, ctid, NULL, NULL, 0);
}
static void waitall(void) { while (wait(NULL) > 0) ; }
int main(void) {
    probe(1);
    pthread_t t; pthread_create(&t, 0, thr, (void *)2L); pthread_join(t, 0);
    if (fork() == 0) { probe(3); _exit(0); } waitall();
    if (vfork() == 0) { probe(4); _exit(0); } waitall();
    if (_Fork() == 0) { probe(5); _exit(0); } waitall();
    if (syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0) == 0) { probe(6); _exit(0); } waitall();
    raw_thread(7); probe(17);
    if (fork() == 0) { raw_thread(8); probe(18); _exit(0); } waitall();
    return 0;
}
