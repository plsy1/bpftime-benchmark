// What DynamoRIO's exactness costs: system calls are intercepted, code runs from DR's cache.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
__attribute__((noinline)) long leaf(long x){ return x*3+1; }
#define BENCH(name, n, expr) do { volatile long s=0; double t0=now(); for(long i=0;i<(n);i++) s+=(long)(expr); \
  printf("%-22s %9.2f ns\n", name, (now()-t0)/(n)); } while(0)
int main(int argc,char**argv){
  long n = argc>1 ? atol(argv[1]) : 1000000; struct timespec ts;
  BENCH("call leaf()", n*20, leaf(i));
  BENCH("getpid (syscall)", n, syscall(SYS_getpid));
  BENCH("getuid (syscall)", n, syscall(SYS_getuid));
  BENCH("clock_gettime (vDSO)", n*5, (clock_gettime(CLOCK_MONOTONIC,&ts), ts.tv_nsec));
  BENCH("sched_getcpu", n, sched_getcpu());
  return 0;
}
