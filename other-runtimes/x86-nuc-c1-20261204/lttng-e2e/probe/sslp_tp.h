#undef LTTNG_UST_TRACEPOINT_PROVIDER
#define LTTNG_UST_TRACEPOINT_PROVIDER sslp
#undef LTTNG_UST_TRACEPOINT_INCLUDE
#define LTTNG_UST_TRACEPOINT_INCLUDE "./sslp_tp.h"
#if !defined(_SSLP_TP_H) || defined(LTTNG_UST_TRACEPOINT_HEADER_MULTI_READ)
#define _SSLP_TP_H
#include <lttng/tracepoint.h>
/* One event per SSL_read/SSL_write return, like sslsniff: direction, length, first 16 bytes. */
LTTNG_UST_TRACEPOINT_EVENT(sslp, rw,
  LTTNG_UST_TP_ARGS(int, dir, int, len, const unsigned char *, buf),
  LTTNG_UST_TP_FIELDS(
    lttng_ust_field_integer(int, dir, dir)
    lttng_ust_field_integer(int, len, len)
    lttng_ust_field_array(unsigned char, data, buf, 16)))
#endif
#include <lttng/tracepoint-event.h>
