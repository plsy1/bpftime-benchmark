// so.c: time one record stream's creation as Neutrino's lud cell makes it (S 16, E 4,194,304)
#include <cuda.h>
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include "gpu_maps_c.h"
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(void)
{
	double t0 = ms();
	cuInit(0); CUdevice d; cuDeviceGet(&d, 0); CUcontext c; cuDevicePrimaryCtxRetain(&c, d); cuCtxSetCurrent(c);
	double t1 = ms();
	uint64_t base = 0, geom = 0;
	void *s = gpu_maps_c_stream_open(16, 4194304, 1024, &base, &geom);
	double t2 = ms();
	printf("context %.1f ms, stream open %.1f ms (%s)\n", t1 - t0, t2 - t1, s ? "ok" : "failed");
	return 0;
}
