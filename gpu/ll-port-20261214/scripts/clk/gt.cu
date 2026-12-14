// globaltimer against CPU clocks: brackets one device read with CLOCK_REALTIME / MONOTONIC.
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <cuda_runtime.h>
__global__ void k(unsigned long long *o) {
	unsigned long long t;
	asm volatile("mov.u64 %0, %%globaltimer;" : "=l"(t));
	*o = t;
}
static long long ns(clockid_t c) { timespec t; clock_gettime(c, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
int main() {
	unsigned long long *d, h;
	cudaMalloc(&d, 8);
	k<<<1, 1>>>(d); cudaDeviceSynchronize();
	clockid_t cs[4] = {CLOCK_MONOTONIC, CLOCK_MONOTONIC_RAW, CLOCK_BOOTTIME, CLOCK_REALTIME};
	const char *nm[4] = {"MONOTONIC", "MONOTONIC_RAW", "BOOTTIME", "REALTIME"};
	for (int c = 0; c < 4; c++)
		for (int i = 0; i < 3; i++) {
			long long a0 = ns(cs[c]);
			k<<<1, 1>>>(d); cudaDeviceSynchronize();
			long long a1 = ns(cs[c]);
			cudaMemcpy(&h, d, 8, cudaMemcpyDeviceToHost);
			printf("%-13s gt - clock in [%+lld, %+lld] ns\n", nm[c], (long long)h - a1, (long long)h - a0);
		}
	return 0;
}
