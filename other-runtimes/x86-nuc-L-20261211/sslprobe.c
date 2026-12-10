/* LD_PRELOAD probe: an LTTng-UST event at every SSL_read/SSL_write return in the process. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <stdlib.h>
#include <sys/uio.h>
#include <unistd.h>
#define LTTNG_UST_TRACEPOINT_CREATE_PROBES
#define LTTNG_UST_TRACEPOINT_DEFINE
#include "sslp_tp.h"
static int (*real_write)(void *, const void *, int);
static int (*real_read)(void *, void *, int);
/* SSLP_READ=pvr: option (a) for kind 3, the probe's 16-byte read checked by process_vm_readv (a bad address
 * returns an error instead of crashing). Default: a plain memcpy, as LTTng-UST probes do. Read once at load. */
/* Read in a constructor: nginx clears its workers' environment, but the flag set in the master survives fork. */
static int read_pvr;
__attribute__((constructor)) static void sslp_init(void) { const char *e = getenv("SSLP_READ"); read_pvr = e && !strcmp(e, "pvr"); }
static void copy16(unsigned char *d, const void *buf, size_t n) {
    if (!read_pvr) { memcpy(d, buf, n); return; }
    struct iovec l = { d, n }, r = { (void *)buf, n };
    if (process_vm_readv(getpid(), &l, 1, &r, 1, 0) != (ssize_t)n) memset(d, 0, n);
}
static void emit(int dir, const void *buf, int ret) {
    unsigned char d[16] = {0};
    if (ret > 0) copy16(d, buf, ret < 16 ? (size_t)ret : 16);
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
