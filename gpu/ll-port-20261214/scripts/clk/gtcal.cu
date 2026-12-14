// gtcal (RULES-ll.md): globaltimer - CLOCK_MONOTONIC (arg r: CLOCK_MONOTONIC_RAW). A kernel spins writing
// mapped host memory; the CPU brackets 200 reads with CLOCK_MONOTONIC and keeps the tightest.
// Prints: offset_ns half_width_ns  (offset = the bracket's midpoint).
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <cuda_runtime.h>
__global__ void spin(volatile unsigned long long *out, volatile int *stop)
{
	while (!*stop) {
		unsigned long long t;
		asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t));
		*out = t;
		__threadfence_system();
	}
}
static clockid_t CK = CLOCK_MONOTONIC;
static long long mono() { timespec t; clock_gettime(CK, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
int main(int argc, char **argv)
{
	if (argc > 1 && argv[1][0] == 'r') CK = CLOCK_MONOTONIC_RAW;
	volatile unsigned long long *out; volatile int *stop;
	unsigned long long *dout; int *dstop;
	if (cudaHostAlloc((void **)&out, 8, cudaHostAllocMapped) || cudaHostAlloc((void **)&stop, 4, cudaHostAllocMapped)) {
		fprintf(stderr, "cudaHostAlloc failed\n"); return 1;
	}
	*out = 0; *stop = 0;
	cudaHostGetDevicePointer((void **)&dout, (void *)out, 0);
	cudaHostGetDevicePointer((void **)&dstop, (void *)stop, 0);
	spin<<<1, 1>>>(dout, dstop);
	long long t0 = mono();
	while (*out == 0 && mono() - t0 < 2000000000LL) {}
	if (*out == 0) { fprintf(stderr, "no globaltimer value\n"); return 1; }
	long long best_lo = 0, best_hi = 0, best_w = -1;
	for (int i = 0; i < 200; i++) {
		long long a = mono();
		unsigned long long v = *out;
		long long b = mono();
		// v was written at a time <= b and (up to the write's latency) >= a
		long long lo = (long long)v - b, hi = (long long)v - a;
		if (best_w < 0 || hi - lo < best_w) { best_w = hi - lo; best_lo = lo; best_hi = hi; }
	}
	*stop = 1;
	cudaDeviceSynchronize();
	printf("%lld %lld\n", (best_lo + best_hi) / 2, (best_hi - best_lo + 1) / 2);
	return 0;
}
