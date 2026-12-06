/* LD_PRELOAD probe: an LTTng-UST event at every SSL_read/SSL_write return in the process. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#define LTTNG_UST_TRACEPOINT_CREATE_PROBES
#define LTTNG_UST_TRACEPOINT_DEFINE
#include "sslp_tp.h"
static int (*real_write)(void *, const void *, int);
static int (*real_read)(void *, void *, int);
static void emit(int dir, const void *buf, int ret) {
    unsigned char d[16] = {0};
    if (ret > 0) memcpy(d, buf, ret < 16 ? (size_t)ret : 16);
    lttng_ust_tracepoint(sslp, rw, dir, ret, d);
}
int SSL_write(void *ssl, const void *buf, int num) {
    if (!real_write) real_write = dlsym(RTLD_NEXT, "SSL_write");
    int r = real_write(ssl, buf, num); emit(1, buf, r); return r;
}
int SSL_read(void *ssl, void *buf, int num) {
    if (!real_read) real_read = dlsym(RTLD_NEXT, "SSL_read");
    int r = real_read(ssl, buf, num); emit(0, buf, r); return r;
}
