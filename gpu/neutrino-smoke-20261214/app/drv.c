// Smoke-test app using only the driver API (no cudart): loads a fatbin, launches vadd 5 times.
#include <cuda.h>
#include <stdio.h>
#include <stdlib.h>
#define CK(x) do { CUresult r = (x); if (r != CUDA_SUCCESS) { const char *s; cuGetErrorString(r, &s); printf("%s: %s\n", #x, s); return 2; } } while (0)
int main(void) {
	FILE *f = fopen("kern.fatbin", "rb"); fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
	char *img = malloc(sz); fread(img, 1, sz, f); fclose(f);
	CUdevice d; CUcontext ctx; CUmodule m; CUfunction fn;
	CK(cuInit(0)); CK(cuDeviceGet(&d, 0)); CK(cuCtxCreate(&ctx, NULL, 0, d));
	CK(cuModuleLoadData(&m, img)); CK(cuModuleGetFunction(&fn, m, "vadd"));
	int n = 1 << 20; size_t bytes = n * sizeof(float);
	float *h = malloc(bytes); CUdeviceptr a, b, c;
	CK(cuMemAlloc(&a, bytes)); CK(cuMemAlloc(&b, bytes)); CK(cuMemAlloc(&c, bytes));
	for (int i = 0; i < n; i++) h[i] = i; CK(cuMemcpyHtoD(a, h, bytes));
	for (int i = 0; i < n; i++) h[i] = 2 * i; CK(cuMemcpyHtoD(b, h, bytes));
	void *args[] = {&a, &b, &c, &n};
	for (int k = 0; k < 5; k++) CK(cuLaunchKernel(fn, (n + 255) / 256, 1, 1, 256, 1, 1, 0, 0, args, NULL));
	CK(cuCtxSynchronize()); CK(cuMemcpyDtoH(h, c, bytes));
	int bad = 0; for (int i = 0; i < n; i++) if (h[i] != 3.0f * i) bad++;
	printf("drv vadd: bad=%d\n", bad);
	return bad != 0;
}
