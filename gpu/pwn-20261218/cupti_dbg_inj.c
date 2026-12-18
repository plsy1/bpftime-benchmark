#include <cuda.h>
#include <cupti.h>
#include <stdio.h>
#include <unistd.h>
static CUpti_SubscriberHandle sub; static unsigned long n_any, n_enter; static int last_id = -1;
static void CUPTIAPI cb(void *u, CUpti_CallbackDomain d, CUpti_CallbackId id, const void *i)
{ n_any++; if (((const CUpti_CallbackData *)i)->callbackSite == CUPTI_API_ENTER) { n_enter++; last_id = id; } }
int InitializeInjection(void)
{
	CUptiResult r = cuptiSubscribe(&sub, cb, NULL);
	fprintf(stderr, "DBG subscribe %d\n", r);
	r = cuptiEnableDomain(1, sub, CUPTI_CB_DOMAIN_DRIVER_API);
	fprintf(stderr, "DBG enable domain %d\n", r);
	r = cuptiEnableDomain(1, sub, CUPTI_CB_DOMAIN_RUNTIME_API);
	fprintf(stderr, "DBG enable runtime domain %d\n", r);
	return 1;
}
__attribute__((destructor)) static void fin(void) { fprintf(stderr, "DBG any %lu enter %lu last %d\n", n_any, n_enter, last_id); }
