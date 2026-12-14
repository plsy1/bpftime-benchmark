// Smoke-test app for Neutrino: one kernel, launched a few times through cudart.
#include <cstdio>
#include <cuda_runtime.h>
__global__ void vadd(const float *a, const float *b, float *c, int n) {
	int i = blockIdx.x * blockDim.x + threadIdx.x;
	if (i < n) c[i] = a[i] + b[i];
}
int main() {
	const int n = 1 << 20, iters = 5;
	float *a, *b, *c;
	cudaError_t m = cudaMallocManaged(&a, n * sizeof(float));
	if (m != cudaSuccess) { printf("cudaMallocManaged: %s\n", cudaGetErrorString(m)); return 2; }
	cudaMallocManaged(&b, n * sizeof(float));
	cudaMallocManaged(&c, n * sizeof(float));
	for (int i = 0; i < n; i++) { a[i] = i; b[i] = 2 * i; }
	for (int k = 0; k < iters; k++) vadd<<<(n + 255) / 256, 256>>>(a, b, c, n);
	cudaError_t e = cudaDeviceSynchronize();
	int bad = 0;
	for (int i = 0; i < n; i++) if (c[i] != 3.0f * i) bad++;
	printf("vadd: %s, bad=%d\n", cudaGetErrorString(e), bad);
	return bad != 0 || e != cudaSuccess;
}
