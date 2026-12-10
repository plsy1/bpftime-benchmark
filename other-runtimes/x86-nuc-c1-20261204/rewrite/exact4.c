/* Exactness of the identity cache (libidc) in cases that bypass libc; prints kernel truth and cached answer. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdlib.h>
int idc_tid(void); int idc_pid(void); int idc_uid(void); void idc_comm(char *);
static void emit(int scen) {
    char kc[17] = {0}, cc[17] = {0};
    syscall(SYS_prctl, PR_GET_NAME, kc, 0, 0, 0);
    int ct = idc_tid(), cp = idc_pid(), cu = idc_uid(); idc_comm(cc);
    int kt = syscall(SYS_gettid), kp = syscall(SYS_getpid), ku = syscall(SYS_getuid);
    char bad[64] = "";
    if (ct != kt) strcat(bad, " tid"); if (cp != kp) strcat(bad, " pid"); if (cu != ku) strcat(bad, " uid"); if (strcmp(cc, kc)) strcat(bad, " comm");
    dprintf(1, "scen=%d %s%s\n", scen, bad[0] ? "WRONG:" : "ok", bad);
}
static void *thr(void *a) { emit((int)(long)a); return NULL; }
static char stk[1 << 16] __attribute__((aligned(16)));
static volatile pid_t ctid;
static int rawfn(void *a) { emit((int)(long)a); return 0; }
static void raw_thread(int scen) {
    int fl = CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|CLONE_SYSVSEM|CLONE_CHILD_CLEARTID|CLONE_CHILD_SETTID;
    ctid = 1; pid_t t = clone(rawfn, stk + sizeof stk, fl, (void *)(long)scen, NULL, NULL, (pid_t *)&ctid);
    if (t < 0) { perror("clone"); return; }
    while (ctid) syscall(SYS_futex, &ctid, FUTEX_WAIT, ctid, NULL, NULL, 0);
}
static void waitall(void) { while (wait(NULL) > 0) ; }
static void warm(void) { char c[16]; idc_tid(); idc_pid(); idc_uid(); idc_comm(c); }
static volatile int go;
static void *reader(void *a) { warm(); while (!go) ; emit(15); return NULL; }
int main(void) {
    int root = geteuid() == 0;
    warm(); emit(1);                                                        /* control: main */
    pthread_t t; pthread_create(&t, 0, thr, (void *)2L); pthread_join(t, 0);   /* control: pthread */
    warm(); if (fork() == 0) { emit(3); _exit(0); } waitall();              /* control: glibc fork */
    if (!getenv("SKIP_VFORK")) { warm(); if (vfork() == 0) { emit(4); _exit(0); } waitall(); emit(104); }  /* vfork child; 104 = parent after */
    warm(); if (_Fork() == 0) { emit(5); _exit(0); } waitall();
    warm(); if (syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0) == 0) { emit(6); _exit(0); } waitall();
    if (fork() == 0) { warm(); raw_thread(7); emit(107); _exit(0); } waitall();  /* raw CLONE_VM thread (own process) */
    if (fork() == 0) { raw_thread(8); emit(108); _exit(0); } waitall();          /* cold raw thread */
    if (fork() == 0) { warm(); prctl(PR_SET_NAME, "renamed-prctl"); emit(9); _exit(0); } waitall();
    if (fork() == 0) { warm(); pthread_setname_np(pthread_self(), "renamed-pthr"); emit(10); _exit(0); } waitall();
    if (fork() == 0) { warm(); char p[64]; snprintf(p, sizeof p, "/proc/self/task/%ld/comm", syscall(SYS_gettid));
        int fd = open(p, O_WRONLY); if (fd >= 0) { write(fd, "renamed-proc", 12); close(fd); } emit(11); _exit(0); } waitall();
    if (root) {
        if (fork() == 0) { warm(); syscall(SYS_setresuid, 65534, 65534, 0); emit(12); _exit(0); } waitall();   /* raw setresuid */
        if (fork() == 0) { warm(); setresuid(65534, 65534, 0); emit(13); _exit(0); } waitall();                /* control: libc */
        if (fork() == 0) { warm(); pthread_create(&t, 0, reader, 0); usleep(10000);                           /* per-thread creds */
            syscall(SYS_setresuid, 65534, 65534, 0); emit(14); go = 1; pthread_join(t, 0); _exit(0); } waitall();
    }
    return 0;
}
