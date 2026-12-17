// spin: can a kernel on another stream run while every resident block of a big kernel spins?
// (plan review point 1). Spinners wait on a device flag, bounded by %globaltimer (2 s).
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cuda_runtime.h>
__device__ __forceinline__ unsigned long long gt() { unsigned long long t; asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t)); return t; }
__global__ void spinner(volatile int *flag, unsigned long long *timeouts, unsigned long long *done) {
    const unsigned long long t0 = gt();
    if (threadIdx.x == 0) {
        while (*flag == 0) { if (gt() - t0 > 2000000000ull) { atomicAdd(timeouts, 1ull); break; } }
        atomicAdd(done, 1ull);
    }
    __syncthreads();
}
__global__ void setter(int *flag, unsigned long long *when) { *when = gt(); __threadfence(); atomicExch(flag, 1); }
int main(int argc, char **argv) {
    const int blocks = 2048, threads = argc > 1 ? atoi(argv[1]) : 128;
    int prio_hi = argc > 2 ? atoi(argv[2]) : 0;
    int *flag; unsigned long long *cnt; cudaMalloc(&flag, 4); cudaMalloc(&cnt, 32); cudaMemset(flag, 0, 4); cudaMemset(cnt, 0, 32);
    cudaStream_t a, b; int lo, hi; cudaDeviceGetStreamPriorityRange(&lo, &hi);
    cudaStreamCreateWithPriority(&a, cudaStreamNonBlocking, lo);
    cudaStreamCreateWithPriority(&b, cudaStreamNonBlocking, prio_hi ? hi : lo);
    cudaEvent_t e0, e1, e2; cudaEventCreate(&e0); cudaEventCreate(&e1); cudaEventCreate(&e2);
    cudaEventRecord(e0, a);
    spinner<<<blocks, threads, 0, a>>>(flag, cnt, cnt + 1);
    cudaEventRecord(e1, a);
    usleep(50000); // the spinners are resident and spinning
    setter<<<1, 32, 0, b>>>(flag, cnt + 2);
    cudaEventRecord(e2, b);
    cudaDeviceSynchronize();
    unsigned long long h[3]; cudaMemcpy(h, cnt, 24, cudaMemcpyDeviceToHost);
    float ms; cudaEventElapsedTime(&ms, e0, e1);
    printf("threads/block %d, setter priority %s: spinner %.1f ms, blocks timed out %llu of %d, done %llu\n",
           threads, prio_hi ? "high" : "same", ms, h[0], blocks, h[1]);
    return 0;
}
