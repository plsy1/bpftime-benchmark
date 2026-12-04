// Cost of kernel-environment queries: getpid/gettid/getuid (system calls), clock_gettime (vDSO),
// sched_getcpu (rseq in glibc, else vDSO/syscall); plus whether rseq registration works.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <sys/rseq.h>
#include <sys/syscall.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
#define BENCH(name, n, expr) do { volatile long s=0; double t0=now(); for(long i=0;i<(n);i++) s+=(long)(expr); \
  printf("%-22s %9.2f ns\n", name, (now()-t0)/(n)); } while(0)
int main(int argc,char**argv){
  long n = argc>1 ? atol(argv[1]) : 200000;
  printf("glibc rseq registered: %s (__rseq_size=%u)\n", __rseq_size ? "yes" : "no", __rseq_size);
  long r = syscall(SYS_rseq, NULL, 0, 0, 0); printf("rseq probe syscall: %ld errno=%d\n", r, r<0?errno:0);
  struct timespec ts;
  BENCH("getpid (syscall)", n, syscall(SYS_getpid));
  BENCH("gettid (syscall)", n, syscall(SYS_gettid));
  BENCH("getuid (syscall)", n, syscall(SYS_getuid));
  BENCH("clock_gettime (vDSO)", n*10, (clock_gettime(CLOCK_MONOTONIC,&ts), ts.tv_nsec));
  BENCH("sched_getcpu", n, sched_getcpu());
  printf("cpu now: %d\n", sched_getcpu());
  return 0;
}
