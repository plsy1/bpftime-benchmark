// wbench2: the overflow channel's writes: head and tail in pinned host memory with system-scope
// atomics, data in pinned memory; against the counter in device memory (plan review point 6).
#include <cstdio>
#include <vector>
#include <algorithm>
#include <cuda_runtime.h>
template <int SYS>
__global__ void wr(unsigned long long *head, unsigned long long *tail, unsigned long long *buf, unsigned long long cap) {
    if ((threadIdx.x & 31) != 0) return;
    for (int k = 0; k < 8; k++) {
        unsigned long long i = (SYS ? atomicAdd_system(head, 1ull) : atomicAdd(head, 1ull)) % cap;
        unsigned long long *s = buf + i * 5;
        s[1] = blockIdx.x; s[2] = threadIdx.x; s[3] = k; s[4] = i; s[0] = i;
        if (SYS) atomicAdd_system(tail, 1ull); else atomicAdd(tail, 1ull);
    }
}
template <int SYS> float run(unsigned long long *h, unsigned long long *t, unsigned long long *b, unsigned long long cap) {
    cudaEvent_t a, c; cudaEventCreate(&a); cudaEventCreate(&c); std::vector<float> v;
    for (int r = 0; r < 55; r++) { cudaEventRecord(a); wr<SYS><<<2048, 128>>>(h, t, b, cap); cudaEventRecord(c); cudaEventSynchronize(c);
        float ms; cudaEventElapsedTime(&ms, a, c); if (r >= 5) v.push_back(ms); }
    std::sort(v.begin(), v.end()); return v[v.size() / 2];
}
int main() {
    const unsigned long long cap = 65536; size_t bytes = cap * 40;
    unsigned long long *dctr, *dbuf; cudaMalloc(&dctr, 256); cudaMalloc(&dbuf, bytes);
    unsigned long long *pctr_h, *pctr, *pbuf_h, *pbuf;
    cudaHostAlloc(&pctr_h, 256, cudaHostAllocMapped); cudaHostGetDevicePointer(&pctr, pctr_h, 0);
    cudaHostAlloc(&pbuf_h, bytes, cudaHostAllocMapped); cudaHostGetDevicePointer(&pbuf, pbuf_h, 0);
    for (int rep = 0; rep < 2; rep++) {
        float a = run<0>(dctr, dctr + 16, dbuf, cap);   // device counters, device data (today's kind)
        float b = run<0>(dctr, dctr + 16, pbuf, cap);   // device counters, pinned data
        float c = run<1>(pctr, pctr + 16, pbuf, cap);   // pinned counters (system atomics), pinned data
        printf("65536 records, two atomics each: device/device %.4f ms, device ctr + pinned data %.4f ms, pinned ctr (system) + pinned data %.4f ms\n", a, b, c);
    }
    return 0;
}
