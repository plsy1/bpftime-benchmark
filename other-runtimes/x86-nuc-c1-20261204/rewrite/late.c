/* Code the rewriter never saw (2026-12-08): identity changes issued from a library loaded after start (dlopen) and from
 * code generated at run time (JIT); prints kernel truth against libidc's cached answer, as exact.c does. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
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
static void warm(void) { char c[16]; idc_tid(); idc_pid(); idc_uid(); idc_comm(c); }
static void waitall(void) { while (wait(NULL) > 0) ; }
/* raw system call with up to three arguments: mov %rdi,%rax; mov %rsi,%rdi; mov %rdx,%rsi; mov %rcx,%rdx; syscall; ret */
static const unsigned char jit_code[] = { 0x48,0x89,0xf8, 0x48,0x89,0xf7, 0x48,0x89,0xd6, 0x48,0x89,0xca, 0x0f,0x05, 0xc3 };
typedef long (*raw3_t)(long, long, long, long);
int main(int argc, char **argv) {
    const char *lib = argc > 1 ? argv[1] : "./liblate.so";
    int root = geteuid() == 0;
    raw3_t jit = mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy((void *)jit, jit_code, sizeof jit_code);
    warm(); emit(30);                                                           /* control */
    void *h = dlopen(lib, RTLD_NOW); raw3_t late = h ? (raw3_t)dlsym(h, "late_raw3") : 0;
    if (!late) { fprintf(stderr, "dlopen %s: %s\n", lib, dlerror()); return 1; }
    if (fork() == 0) { warm(); late(SYS_prctl, PR_SET_NAME, (long)"renamed-late", 0); emit(31); _exit(0); } waitall();
    if (fork() == 0) { warm(); jit(SYS_prctl, PR_SET_NAME, (long)"renamed-jit", 0); emit(32); _exit(0); } waitall();
    warm(); if (late(SYS_clone, SIGCHLD, 0, 0) == 0) { emit(33); _exit(0); } waitall();   /* raw fork-like clone, late lib */
    warm(); if (jit(SYS_clone, SIGCHLD, 0, 0) == 0) { emit(34); _exit(0); } waitall();    /* raw fork-like clone, JIT */
    if (root) {
        if (fork() == 0) { warm(); late(SYS_setresuid, 65534, 65534, 0); emit(35); _exit(0); } waitall();
        if (fork() == 0) { warm(); jit(SYS_setresuid, 65534, 65534, 0); emit(36); _exit(0); } waitall();
    }
    return 0;
}
