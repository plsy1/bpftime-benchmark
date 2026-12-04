// LTTng-UST per-event cost; contexts are chosen by the session.
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "tp.h"
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
int main(int argc,char**argv){
  long n=atol(argv[1]);
  for(long i=0;i<n/10;i++) lttng_ust_tracepoint(c1, ev, 0,0,0,0,"x");
  double t0=now(); for(long i=0;i<n;i++) lttng_ust_tracepoint(c1, ev, (int)i,0,0,0,"x");
  printf("%.3f\n",(now()-t0)/n); return 0;
}
