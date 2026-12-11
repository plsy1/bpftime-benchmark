/* Trap calibration (12-06): a function shaped like a probed library function (endbr64, then push %rbp), called in a loop.
 * Usage: tb <iterations>; prints ns per call. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
__attribute__((noinline)) int target(int x) { __asm__ volatile("" ::: "memory"); return x + 1; }
__attribute__((noinline)) int target_push(int x) { volatile int a[4]; a[0] = x; return a[0] + 1; }
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
int main(int argc, char **argv) {
    long n = atol(argv[1]); int (*f)(int) = argc > 2 ? target_push : target; volatile int s = 0;
    for (long i = 0; i < n / 10; i++) s += f(i);
    double t0 = now(); for (long i = 0; i < n; i++) s += f(i);
    printf("%.1f\n", (now() - t0) / n); return 0;
}
