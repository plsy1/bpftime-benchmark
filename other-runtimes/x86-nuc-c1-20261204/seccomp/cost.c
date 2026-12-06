/* Costs: query (cached identity), an untrapped system call under the filter, trapped calls. ns per op. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
int idc_tid(void); int idc_pid(void); int idc_uid(void);
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
int main(int argc, char **argv) {
    const char *w = argv[1]; long n = atol(argv[2]); volatile long s = 0;
    for (long i = 0; i < n / 10 + 1; i++) s += idc_tid();
    double t0 = now();
    if (!strcmp(w, "query")) for (long i = 0; i < n; i++) s += idc_tid() + idc_uid();
    else if (!strcmp(w, "getppid")) for (long i = 0; i < n; i++) s += syscall(SYS_getppid);
    else if (!strcmp(w, "setname")) for (long i = 0; i < n; i++) s += prctl(PR_SET_NAME, (i & 1) ? "a" : "b");
    else if (!strcmp(w, "setresuid")) { int u = getuid(); for (long i = 0; i < n; i++) s += syscall(SYS_setresuid, u, u, u); }
    else if (!strcmp(w, "fork")) for (long i = 0; i < n; i++) { pid_t p = fork(); if (p == 0) _exit(0); waitpid(p, NULL, 0); }
    else { fprintf(stderr, "bad\n"); return 2; }
    printf("%.3f\n", (now() - t0) / n);
    return 0;
}
