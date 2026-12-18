// ld_try.c: does a plain LD_PRELOAD see cudart's driver calls? (prints each hit)
#define _GNU_SOURCE
#include <cuda.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#undef cuMemcpyDtoH
#undef cuGetProcAddress
static int hits_copy, hits_gpa;
__attribute__((destructor)) static void fin(void) { fprintf(stderr, "LD_TRY copy_hits %d gpa_hits %d\n", hits_copy, hits_gpa); }
CUresult cuMemcpyDtoH_v2(void *d, CUdeviceptr s, size_t n)
{
	static CUresult (*real)(void *, CUdeviceptr, size_t);
	if (!real) real = dlsym(RTLD_NEXT, "cuMemcpyDtoH_v2");
	hits_copy++;
	return real(d, s, n);
}
CUresult cuGetProcAddress_v2(const char *sym, void **pfn, int v, cuuint64_t f, CUdriverProcAddressQueryResult *st)
{
	static CUresult (*real)(const char *, void **, int, cuuint64_t, CUdriverProcAddressQueryResult *);
	if (!real) real = dlsym(RTLD_NEXT, "cuGetProcAddress_v2");
	hits_gpa++;
	return real(sym, pfn, v, f, st);
}
