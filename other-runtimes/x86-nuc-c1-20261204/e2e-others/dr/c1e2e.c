/* DynamoRIO client for the end-to-end test (12-07): wraps SSL_read / SSL_write in libssl and, at each call, takes the
 * thread ID either from DR's cache (arg "dr": dr_get_thread_id, exact because DR sees every system call) or with a
 * raw gettid system call from client code (arg "sys": option (a)); "none" wraps without asking. Counts calls. */
#include "dr_api.h"
#include "drmgr.h"
#include "drwrap.h"
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
static int mode;                 /* 0 none, 1 dr, 2 sys */
static volatile long calls, sum;
static void pre(void *wrapcxt, void **user_data) {
    long t = 0;
    if (mode == 1) t = dr_get_thread_id(drwrap_get_drcontext(wrapcxt));
    else if (mode == 2) t = syscall(SYS_gettid);
    __sync_fetch_and_add(&calls, 1); __sync_fetch_and_add(&sum, t);
}
static void module_load(void *dc, const module_data_t *m, bool loaded) {
    const char *name = dr_module_preferred_name(m);
    if (!name || strncmp(name, "libssl.so", 9)) return;
    const char *fns[] = { "SSL_read", "SSL_write" };
    for (int i = 0; i < 2; i++) {
        app_pc f = (app_pc)dr_get_proc_address(m->handle, fns[i]);
        if (f) drwrap_wrap(f, pre, NULL);
    }
}
static void at_exit(void) {
    dr_fprintf(STDERR, "C1E2E mode %d calls %ld\n", mode, calls);
    drwrap_exit(); drmgr_exit();
}
DR_EXPORT void dr_client_main(client_id_t id, int argc, const char *argv[]) {
    mode = argc > 1 ? (!strcmp(argv[1], "dr") ? 1 : !strcmp(argv[1], "sys") ? 2 : 0) : 0;
    drmgr_init(); drwrap_init();
    drmgr_register_module_load_event(module_load);
    dr_register_exit_event(at_exit);
}
