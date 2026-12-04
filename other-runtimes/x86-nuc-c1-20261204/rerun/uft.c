// uftrace per-call cost: a traced function called n times with a string argument.
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
__attribute__((noinline)) int f(const char *s) { return s[0]; }
int main(int argc,char**argv){
  long n=atol(argv[1]); volatile long x=0; const char *s="hello world";
  for(long i=0;i<n/10;i++) x+=f(s);
  double t0=now(); for(long i=0;i<n;i++) x+=f(s);
  printf("%.3f\n",(now()-t0)/n); return 0;
}
