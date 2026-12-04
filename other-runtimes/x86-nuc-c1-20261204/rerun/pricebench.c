// Unit prices of kernel-environment queries, one mode per run; prints ns per operation.
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/uio.h>
#include <sys/syscall.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e9+t.tv_nsec;}
__attribute__((noinline)) long leaf(long x){ return x*3+1; }
static char src[64] = "abcdefgh";
int main(int argc,char**argv){
  if(argc<3){fprintf(stderr,"usage: %s mode n\n",argv[0]);return 2;}
  const char*m=argv[1]; long n=atol(argv[2]); volatile long s=0; struct timespec ts; char dst[8];
  pid_t me=getpid(); struct iovec l={dst,8}, r={src,8};
  for(long i=0;i<n/10;i++) s+=syscall(SYS_getpid);           // warm-up
  double t0=now();
  if(!strcmp(m,"getpid")) for(long i=0;i<n;i++) s+=syscall(SYS_getpid);
  else if(!strcmp(m,"gettid")) for(long i=0;i<n;i++) s+=syscall(SYS_gettid);
  else if(!strcmp(m,"getuid")) for(long i=0;i<n;i++) s+=syscall(SYS_getuid);
  else if(!strcmp(m,"pvr8")) for(long i=0;i<n;i++) s+=process_vm_readv(me,&l,1,&r,1,0);
  else if(!strcmp(m,"clock")) for(long i=0;i<n;i++){clock_gettime(CLOCK_MONOTONIC,&ts); s+=ts.tv_nsec;}
  else if(!strcmp(m,"getcpu")) for(long i=0;i<n;i++) s+=sched_getcpu();
  else if(!strcmp(m,"leaf")) for(long i=0;i<n;i++) s+=leaf(i);
  else {fprintf(stderr,"bad mode\n");return 2;}
  printf("%.3f\n",(now()-t0)/n);
  return 0;
}
