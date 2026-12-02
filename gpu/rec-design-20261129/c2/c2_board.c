/* STAGE1.md section 11, check C2 (2026-12-02): board facts for the record stream.
 * Pinned staging host pointer against its device pointer; attributes that the
 * protocol's readings depend on. Driver API only. */
#include <cuda.h>
#include <stdio.h>
#define CK(x) do { CUresult r_ = (x); if (r_ != CUDA_SUCCESS) { const char *s_; cuGetErrorString(r_, &s_); printf("FAIL %s: %s\n", #x, s_); return 1; } } while (0)
static void attr(CUdevice d, CUdevice_attribute a, const char *n)
{
	int v = -1;
	CUresult r = cuDeviceGetAttribute(&v, a, d);
	printf("%-52s %d%s\n", n, v, r == CUDA_SUCCESS ? "" : " (query failed)");
}
int main(void)
{
	CUdevice dev;
	CUcontext ctx;
	CK(cuInit(0));
	CK(cuDeviceGet(&dev, 0));
	CK(cuDevicePrimaryCtxRetain(&ctx, dev));
	CK(cuCtxSetCurrent(ctx));
	attr(dev, CU_DEVICE_ATTRIBUTE_MEM_SYNC_DOMAIN_COUNT, "MEM_SYNC_DOMAIN_COUNT");
	attr(dev, CU_DEVICE_ATTRIBUTE_UNIFIED_ADDRESSING, "UNIFIED_ADDRESSING");
	attr(dev, CU_DEVICE_ATTRIBUTE_CAN_USE_HOST_POINTER_FOR_REGISTERED_MEM, "CAN_USE_HOST_POINTER_FOR_REGISTERED_MEM");
	attr(dev, CU_DEVICE_ATTRIBUTE_HOST_NATIVE_ATOMIC_SUPPORTED, "HOST_NATIVE_ATOMIC_SUPPORTED");
	attr(dev, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, "COMPUTE_CAPABILITY_MAJOR");
	attr(dev, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, "COMPUTE_CAPABILITY_MINOR");
	for (size_t sz = 4096; sz <= (64u << 20); sz <<= 4) {
		void *h = NULL;
		CUdeviceptr d = 0;
		CK(cuMemAllocHost(&h, sz));
		CK(cuMemHostGetDevicePointer(&d, h, 0));
		printf("cuMemAllocHost %9zu B: host %p device 0x%llx %s\n", sz, h, (unsigned long long)d,
		       (uintptr_t)h == (uintptr_t)d ? "EQUAL" : "DIFFERENT");
		CK(cuMemFreeHost(h));
	}
	return 0;
}
