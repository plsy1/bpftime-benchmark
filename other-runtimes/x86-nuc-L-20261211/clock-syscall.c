/* LTTng-UST clock plugin: option (a) for kind 5, CLOCK_MONOTONIC by a clock_gettime system call on every event
 * (the default reads it through the vDSO). Same clock, same frequency; only the way it is read changes. */
#define _GNU_SOURCE
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <lttng/ust-clock.h>
static uint64_t read64(void) { struct timespec ts; syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec; }
static uint64_t freq(void) { return 1000000000ULL; }
static int uuid(char *u) { const char *s = "c1a7c1a7-0000-4000-8000-00000000c10c"; strncpy(u, s, LTTNG_UST_UUID_STR_LEN); return 0; }
static const char *name(void) { return "monotonic_syscall"; }
static const char *desc(void) { return "CLOCK_MONOTONIC read by the clock_gettime system call"; }
void lttng_ust_clock_plugin_init(void) {
  if (lttng_ust_trace_clock_set_read64_cb(read64) || lttng_ust_trace_clock_set_freq_cb(freq) || lttng_ust_trace_clock_set_uuid_cb(uuid)
      || lttng_ust_trace_clock_set_name_cb(name) || lttng_ust_trace_clock_set_description_cb(desc) || lttng_ust_enable_trace_clock_override()) _exit(97);
}
