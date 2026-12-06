/* Late injection (12-06): 3 threads exist before libidc is dlopen-ed (as an injected agent would be);
 * then each thread reports its Seccomp state and whether a fork from a non-main thread is seen. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
static int (*q_pid)(void);
static volatile int go;
static void *worker(void *a) {
    while (!go) usleep(1000);
    char p[64], l[128]; snprintf(p, sizeof p, "/proc/self/task/%ld/status", syscall(SYS_gettid));
    FILE *f = fopen(p, "r"); while (fgets(l, sizeof l, f)) if (!strncmp(l, "Seccomp:", 8)) { l[strcspn(l, "\n")] = 0; printf("thread %ld %s\n", (long)(size_t)a, l); }
    fclose(f);
    if ((long)(size_t)a == 1) {
        int before = q_pid();
        pid_t c = fork();     /* glibc fork: the child must see its own pid (mode 1/3 need the filter on this thread) */
        if (c == 0) { int got = q_pid(); printf("RESULT late fork child: cached pid %s\n", got == getpid() ? "right" : "WRONG"); fflush(stdout); _exit(0); }
        waitpid(c, NULL, 0); (void)before;
    }
    return NULL;
}
int main(void) {
    pthread_t t[3]; for (long i = 0; i < 3; i++) pthread_create(&t[i], NULL, worker, (void *)i);
    usleep(100000);
    void *h = dlopen("/home/y/src/c1-hidden-tax/seccomp/libidc.so", RTLD_NOW);
    if (!h) { printf("RESULT late dlopen failed: %s\n", dlerror()); return 1; }
    q_pid = (int (*)(void))dlsym(h, "idc_pid");
    q_pid();
    go = 1; for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
    return 0;
}
