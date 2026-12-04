// Per-event cost of an LTTng-UST tracepoint; contexts are chosen by the session.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include "tp.h"
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
int main(int argc,char**argv){
  long n=argc>1?atol(argv[1]):2000000; int mode=argc>2?atoi(argv[2]):0;
  volatile long s=0;
  for(long i=0;i<100000;i++) lttng_ust_tracepoint(c1, ev, 0,0,0,0,"x");   // warm-up
  double t0=now();
  if(mode==0) for(long i=0;i<n;i++) lttng_ust_tracepoint(c1, ev, (int)i,0,0,0,"x");
  else if(mode==1) for(long i=0;i<n;i++) s+=syscall(SYS_getuid);
  else if(mode==2) for(long i=0;i<n;i++) s+=syscall(SYS_gettid);
  double t1=now();
  printf("%.2f\n",(t1-t0)/n);
  return 0;
}
