/* LTTng-UST getcpu plugin: option (a) for kind 2, the CPU number by a getcpu system call on every event. */
#define _GNU_SOURCE
#include <unistd.h>
#include <sys/syscall.h>
#include <lttng/ust-getcpu.h>
static int getcpu_syscall(void) { unsigned cpu = 0; if (syscall(SYS_getcpu, &cpu, NULL, NULL) < 0) return 0; return (int)cpu; }
void lttng_ust_getcpu_plugin_init(void) { lttng_ust_getcpu_override(getcpu_syscall); }
