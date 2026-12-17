// wbench: GPU record writes into device memory vs mapped pinned host memory, and CPU reads
// of pinned vs malloc'd memory (RULES-odr.md measurement 2).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cuda.h>
#include <cuda_runtime.h>
#define CK(x) do { cudaError_t e = (x); if (e) { printf("%s: %s\n", #x, cudaGetErrorString(e)); exit(1); } } while (0)
__device__ int g_noatomic = 0;
__global__ void wr(unsigned long long *ctr, unsigned long long *buf, int per_warp, unsigned long long cap) {
    const unsigned lane = threadIdx.x & 31;
    const unsigned long long w = (blockIdx.x * blockDim.x + threadIdx.x) / 32;
    for (int k = 0; k < per_warp; k++) {
        if (lane == 0) {
            unsigned long long i = (g_noatomic ? w * per_warp + k : atomicAdd(ctr, 1ull)) % cap;
            unsigned long long *s = buf + i * 5;
            s[1] = blockIdx.x; s[2] = threadIdx.x; s[3] = k; s[4] = i;
            __threadfence();
            s[0] = (1ull << 63) | i; // commit word
        }
    }
}
static float run(unsigned long long *ctr, unsigned long long *buf, unsigned long long cap) {
    cudaEvent_t a, b; cudaEventCreate(&a); cudaEventCreate(&b);
    std::vector<float> t;
    for (int r = 0; r < 55; r++) {
        cudaMemset(ctr, 0, 8);
        cudaEventRecord(a); wr<<<2048, 128>>>(ctr, buf, 8, cap); cudaEventRecord(b);
        CK(cudaEventSynchronize(b)); float ms; cudaEventElapsedTime(&ms, a, b);
        if (r >= 5) t.push_back(ms);
    }
    std::sort(t.begin(), t.end()); return t[t.size() / 2];
}
int main() {
    const unsigned long long cap = 2048ull * 4 * 8; // 65,536 slots of 40 B
    const size_t bytes = cap * 40;
    unsigned long long *ctr; CK(cudaMalloc(&ctr, 8));
    unsigned long long *dev; CK(cudaMalloc(&dev, bytes));
    unsigned long long *pin_h, *pin_d; CK(cudaHostAlloc(&pin_h, bytes, cudaHostAllocMapped));
    CK(cudaHostGetDevicePointer(&pin_d, pin_h, 0));
    float td = run(ctr, dev, cap), tp = run(ctr, pin_d, cap), td2 = run(ctr, dev, cap), tp2 = run(ctr, pin_d, cap);
    printf("gpu write 65536 x 40 B: device %.4f / %.4f ms, pinned %.4f / %.4f ms\n", td, td2, tp, tp2);
    int one = 1; CK(cudaMemcpyToSymbol(g_noatomic, &one, sizeof(one)));
    float nd = run(ctr, dev, cap), np = run(ctr, pin_d, cap), nd2 = run(ctr, dev, cap), np2 = run(ctr, pin_d, cap);
    printf("gpu write, slot by warp (no atomic): device %.4f / %.4f ms, pinned %.4f / %.4f ms\n", nd, nd2, np, np2);
    int zero = 0; CK(cudaMemcpyToSymbol(g_noatomic, &zero, sizeof(zero)));
    // CPU reads: 30 MB out of pinned vs malloc'd
    const size_t big = 30ull << 20;
    char *ph; CK(cudaHostAlloc(&ph, big, cudaHostAllocMapped)); memset(ph, 1, big);
    char *mh = (char *)malloc(big); memset(mh, 1, big);
    char *dst = (char *)malloc(big); memset(dst, 0, big);
    auto cp = [&](char *src) { std::vector<double> t; for (int r = 0; r < 22; r++) {
        auto t0 = std::chrono::steady_clock::now(); memcpy(dst, src, big);
        auto t1 = std::chrono::steady_clock::now(); if (r >= 2) t.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count()); }
        std::sort(t.begin(), t.end()); return t[t.size() / 2]; };
    double cpin = cp(ph), cmal = cp(mh), cpin2 = cp(ph), cmal2 = cp(mh);
    printf("cpu memcpy 30 MB: pinned %.3f / %.3f ms, malloc %.3f / %.3f ms\n", cpin, cpin2, cmal, cmal2);
    // after the GPU wrote pinned memory: CPU read of what the GPU wrote
    wr<<<2048, 128>>>(ctr, pin_d, 8, cap); CK(cudaDeviceSynchronize());
    std::vector<double> t; for (int r = 0; r < 20; r++) { cudaMemset(ctr, 0, 8); wr<<<2048, 128>>>(ctr, pin_d, 8, cap); CK(cudaDeviceSynchronize());
        auto t0 = std::chrono::steady_clock::now(); memcpy(dst, pin_h, bytes); auto t1 = std::chrono::steady_clock::now();
        t.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count()); }
    std::sort(t.begin(), t.end());
    printf("cpu memcpy of the GPU-written pinned 2.6 MB: %.4f ms (median of 20)\n", t[10]);
    int a = 0; cudaDeviceGetAttribute(&a, cudaDevAttrPageableMemoryAccessUsesHostPageTables, 0);
    int c = 0; cudaDeviceGetAttribute(&c, cudaDevAttrConcurrentManagedAccess, 0);
    int io = 0; cudaDeviceGetAttribute(&io, cudaDevAttrHostRegisterSupported, 0);
    printf("attrs: pageable-uses-host-pt %d concurrent-managed %d host-register %d integrated %d\n", a, c, io, [] { int x; cudaDeviceGetAttribute(&x, cudaDevAttrIntegrated, 0); return x; }());
    return 0;
}
