/* Cost of the filter against the system-call rate (12-06): each iteration does W units of work, then getppid.
 * Prints ns per iteration. Usage: rate <W> <iterations> */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
int idc_tid(void);
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
int main(int argc, char **argv) {
    long w = atol(argv[1]), n = atol(argv[2]); volatile unsigned long x = 1; idc_tid();
    for (long i = 0; i < n / 10; i++) { for (long j = 0; j < w; j++) x = x * 6364136223846793005UL + 1; syscall(SYS_getppid); }
    double t0 = now();
    for (long i = 0; i < n; i++) { for (long j = 0; j < w; j++) x = x * 6364136223846793005UL + 1; syscall(SYS_getppid); }
    printf("%.3f\n", (now() - t0) / n);
    return 0;
}
