// Where do libgpu_maps_stream_c.so's CUDA calls bind inside a Neutrino process?
// (RULES-x3 amendment A1). Loads libcuda.so.1 as an application does (the
// preload redirects it to the shim), then the stream library, and prints the
// file each symbol resolves to in each handle's scope.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
static void where(void *h, const char *hn, const char *sym)
{
	void *p = dlsym(h, sym);
	Dl_info i;
	if (p && dladdr(p, &i))
		printf("%-12s %-20s -> %s\n", hn, sym, i.dli_fname);
	else
		printf("%-12s %-20s -> (none)\n", hn, sym);
}
int main(int argc, char **argv)
{
	void *cuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_GLOBAL);
	int (*cuInit)(unsigned) = (int (*)(unsigned))dlsym(cuda, "cuInit");
	printf("cuInit -> %d\n", cuInit ? cuInit(0) : -1);
	void *gm = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
	if (!gm) { printf("dlopen: %s\n", dlerror()); return 1; }
	const char *syms[] = { "cuModuleLoadData", "cuStreamQuery", "cuLaunchKernel", "cuMemAlloc_v2" };
	for (int k = 0; k < 4; k++) {
		where(cuda, "app handle", syms[k]);
		where(gm, "gpu_maps", syms[k]);
	}
	return 0;
}
