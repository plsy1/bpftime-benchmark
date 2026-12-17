// attrs.c: the device attributes the wait mode's host-side atomics depend on (SOSP to-do item 3)
#include <stdio.h>
#include <cuda.h>
#define A(x) { #x, x }
int main(void)
{
	struct { const char *n; CUdevice_attribute a; } as[] = {
		A(CU_DEVICE_ATTRIBUTE_HOST_NATIVE_ATOMIC_SUPPORTED),
		A(CU_DEVICE_ATTRIBUTE_PAGEABLE_MEMORY_ACCESS),
		A(CU_DEVICE_ATTRIBUTE_PAGEABLE_MEMORY_ACCESS_USES_HOST_PAGE_TABLES),
		A(CU_DEVICE_ATTRIBUTE_CONCURRENT_MANAGED_ACCESS),
		A(CU_DEVICE_ATTRIBUTE_MANAGED_MEMORY),
		A(CU_DEVICE_ATTRIBUTE_CAN_USE_HOST_POINTER_FOR_REGISTERED_MEM),
		A(CU_DEVICE_ATTRIBUTE_CAN_MAP_HOST_MEMORY),
		A(CU_DEVICE_ATTRIBUTE_UNIFIED_ADDRESSING),
		A(CU_DEVICE_ATTRIBUTE_INTEGRATED),
		A(CU_DEVICE_ATTRIBUTE_DIRECT_MANAGED_MEM_ACCESS_FROM_HOST),
		A(CU_DEVICE_ATTRIBUTE_HOST_REGISTER_SUPPORTED),
		A(CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR),
		A(CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR),
	};
	CUdevice d;
	char name[128];
	int v, drv;
	if (cuInit(0) || cuDeviceGet(&d, 0)) { printf("no device\n"); return 1; }
	cuDeviceGetName(name, sizeof name, d);
	cuDriverGetVersion(&drv);
	printf("device %s, driver API %d\n", name, drv);
	for (unsigned i = 0; i < sizeof as / sizeof as[0]; i++) {
		CUresult r = cuDeviceGetAttribute(&v, as[i].a, d);
		if (r) printf("%-66s error %d\n", as[i].n, (int)r);
		else printf("%-66s %d\n", as[i].n, v);
	}
	return 0;
}
