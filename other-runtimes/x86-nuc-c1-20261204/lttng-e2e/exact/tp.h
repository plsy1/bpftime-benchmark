#undef LTTNG_UST_TRACEPOINT_PROVIDER
#define LTTNG_UST_TRACEPOINT_PROVIDER c1
#undef LTTNG_UST_TRACEPOINT_INCLUDE
#define LTTNG_UST_TRACEPOINT_INCLUDE "./tp.h"
#if !defined(_C1_TP_H) || defined(LTTNG_UST_TRACEPOINT_HEADER_MULTI_READ)
#define _C1_TP_H
#include <lttng/tracepoint.h>
LTTNG_UST_TRACEPOINT_EVENT(c1, ev,
  LTTNG_UST_TP_ARGS(int, scen, int, ktid, int, kpid, int, kuid, const char *, kcomm),
  LTTNG_UST_TP_FIELDS(
    lttng_ust_field_integer(int, scen, scen)
    lttng_ust_field_integer(int, ktid, ktid)
    lttng_ust_field_integer(int, kpid, kpid)
    lttng_ust_field_integer(int, kuid, kuid)
    lttng_ust_field_string(kcomm, kcomm)))
#endif
#include <lttng/tracepoint-event.h>
