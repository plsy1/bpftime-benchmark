// cupti_pw.c: pre-waits from a CUPTI driver-API callback, loaded with LD_PRELOAD (no host change):
// on entry of a call that holds other threads' launches, wait first with one that does not.
#include <cuda.h>
#include <cupti.h>
#include <stdio.h>
static CUpti_SubscriberHandle sub;
static unsigned long n_stream, n_ctx, n_async;
static void CUPTIAPI cb(void *u, CUpti_CallbackDomain d, CUpti_CallbackId id, const void *info_)
{
	const CUpti_CallbackData *info = info_;
	if (d != CUPTI_CB_DOMAIN_DRIVER_API || info->callbackSite != CUPTI_API_ENTER)
		return;
	switch (id) {
	case CUPTI_DRIVER_TRACE_CBID_cuMemcpyDtoH_v2:
	case CUPTI_DRIVER_TRACE_CBID_cuMemcpyHtoD_v2:
	case CUPTI_DRIVER_TRACE_CBID_cuMemcpy:
	case CUPTI_DRIVER_TRACE_CBID_cuMemcpy2DUnaligned_v2:
		n_stream++;
		cuStreamSynchronize(CU_STREAM_LEGACY);
		break;
	case CUPTI_DRIVER_TRACE_CBID_cuMemcpyDtoHAsync_v2: {
		const cuMemcpyDtoHAsync_v2_params *p = info->functionParams;
		unsigned int t;
		if (cuPointerGetAttribute(&t, CU_POINTER_ATTRIBUTE_MEMORY_TYPE, (CUdeviceptr)p->dstHost) != CUDA_SUCCESS) {
			n_async++;
			cuStreamSynchronize(p->hStream);
		}
		break;
	}
	case CUPTI_DRIVER_TRACE_CBID_cuMemFree_v2:
	case CUPTI_DRIVER_TRACE_CBID_cuMemFreeHost:
		n_ctx++;
		cuCtxSynchronize();
		break;
	}
}
int InitializeInjection(void)
{
	CUptiResult r = cuptiSubscribe(&sub, cb, NULL);
	if (r != CUPTI_SUCCESS) { fprintf(stderr, "CUPTI_PW subscribe failed %d\n", r); return 0; }
	const CUpti_CallbackId ids[] = { CUPTI_DRIVER_TRACE_CBID_cuMemcpyDtoH_v2, CUPTI_DRIVER_TRACE_CBID_cuMemcpyHtoD_v2,
		CUPTI_DRIVER_TRACE_CBID_cuMemcpy, CUPTI_DRIVER_TRACE_CBID_cuMemcpy2DUnaligned_v2,
		CUPTI_DRIVER_TRACE_CBID_cuMemcpyDtoHAsync_v2, CUPTI_DRIVER_TRACE_CBID_cuMemFree_v2,
		CUPTI_DRIVER_TRACE_CBID_cuMemFreeHost };
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
		if ((r = cuptiEnableCallback(1, sub, CUPTI_CB_DOMAIN_DRIVER_API, ids[i])) != CUPTI_SUCCESS)
			fprintf(stderr, "CUPTI_PW enable %u failed %d\n", ids[i], r);
	fprintf(stderr, "CUPTI_PW injected\n");
	return 1;
}
__attribute__((destructor)) static void fin(void) { fprintf(stderr, "CUPTI_PW stream %lu ctx %lu async %lu\n", n_stream, n_ctx, n_async); }
