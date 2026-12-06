/* Hazards of the two kernel-help mechanisms (12-06). Usage: hazards <test>; IDC_MODE selects the mechanism.
 * Prints "RESULT <test> <text>". Tests:
 *   supdeath   kill the supervisor (mode 1), then fork, prctl rename, exit: what happens
 *   orphan     installer exits; one child exits early, another forks 3 s later
 *   exec_plain exec "sh -c '/bin/true && echo child-ok'" without the preload
 *   exec_pre   the same with LD_PRELOAD of libidc kept
 *   nnp        exec "sudo -n true" (setuid root binary) after the filter: does it gain root?
 *   listener   install a second seccomp filter with NEW_LISTENER (as a container runtime would)
 *   sigsys     the application resets SIGSYS to SIG_DFL, then forks
 *   setxid     glibc setresuid from a process with 3 threads (setxid broadcast)
 *   ssbd       Speculation_Store_Bypass line of /proc/self/status */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
int idc_tid(void);
static void result(const char *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void result(const char *t, const char *fmt, ...) {
    char b[512]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    dprintf(1, "RESULT %s %s\n", t, b);
}
static pid_t find_helper(void) {      /* newest process whose comm is the helper's */
    DIR *d = opendir("/proc"); struct dirent *e; pid_t best = 0;
    while ((e = readdir(d))) {
        pid_t p = atoi(e->d_name); if (p <= 0) continue;
        char path[64], c[32] = ""; snprintf(path, sizeof path, "/proc/%d/comm", p);
        FILE *f = fopen(path, "r"); if (!f) continue; if (fgets(c, sizeof c, f)) { c[strcspn(c, "\n")] = 0; } fclose(f);
        if ((!strcmp(c, "helper-dbg") || !strcmp(c, "bpftime-notify-")) && p > best) best = p;
    }
    closedir(d); return best;
}
static void *sleeper(void *a) { (void)a; for (;;) pause(); return NULL; }
int main(int argc, char **argv) {
    const char *t = argv[1]; idc_tid();
    if (!strcmp(t, "supdeath")) {
        pid_t h = find_helper(); if (!h) { result(t, "no helper found"); return 0; }
        kill(h, SIGKILL); usleep(200000);
        pid_t p = fork(); int e1 = errno;
        if (p == 0) _exit(0); if (p > 0) waitpid(p, NULL, 0);
        int r = prctl(PR_SET_NAME, "x"); int e2 = errno;
        result(t, "fork=%d errno=%d (%s); prctl=%d errno=%d (%s)", p, e1, strerror(e1), r, e2, strerror(e2));
        pid_t c = fork();            /* a child that only exits: how does it end? */
        if (c == 0) { _exit(7); }
        if (c < 0) { result(t, "exit test: fork failed"); return 0; }
        int st; waitpid(c, &st, 0);
        result(t, "child _exit(7): %s %d", WIFEXITED(st) ? "exited" : "signaled", WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
        return 0;
    }
    if (!strcmp(t, "orphan")) {
        pid_t a = fork();
        if (a == 0) {                /* long-lived child */
            sleep(3); pid_t g = fork(); int e = errno;
            if (g == 0) _exit(0); if (g > 0) waitpid(g, NULL, 0);
            int r = prctl(PR_SET_NAME, "y"); int e2 = errno;
            result(t, "child after installer exit and a sibling's exit: fork=%d errno=%d; prctl=%d errno=%d", g > 0 ? 1 : g, g < 0 ? e : 0, r, r ? e2 : 0);
            _exit(0);
        }
        pid_t b = fork(); if (b == 0) _exit(0); waitpid(b, NULL, 0);
        return 0;                    /* installer exits now */
    }
    if (!strcmp(t, "exec_plain") || !strcmp(t, "exec_pre")) {
        pid_t c = fork();
        if (c == 0) {
            if (!strcmp(t, "exec_plain")) unsetenv("LD_PRELOAD");
            else setenv("LD_PRELOAD", "/home/y/src/c1-hidden-tax/seccomp/libidc.so", 1);  /* exec_pre: the agent rides along */
            execl("/bin/sh", "sh", "-c", "/bin/true && echo child-ok && grep -E '^(Seccomp|NoNewPrivs):' /proc/self/status | tr '\\n' ' '", (char *)0);
            _exit(127);
        }
        int st; waitpid(c, &st, 0);
        result(t, "sh: %s %d", WIFEXITED(st) ? "exited" : "signaled", WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
        return 0;
    }
    if (!strcmp(t, "nnp")) {
        pid_t c = fork();
        if (c == 0) { unsetenv("LD_PRELOAD"); execl("/usr/bin/sudo", "sudo", "-n", "/usr/bin/id", "-u", (char *)0); _exit(127); }
        int st; waitpid(c, &st, 0);
        result(t, "sudo -n id -u: %s %d (uid %d)", WIFEXITED(st) ? "exited" : "signaled", WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st), getuid());
        return 0;
    }
    if (!strcmp(t, "listener")) {
        struct sock_filter f[] = { BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW) };
        struct sock_fprog prog = { 1, f };
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        long r = syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER, &prog); int e = errno;
        result(t, "second NEW_LISTENER filter: %ld errno=%d (%s)", r, r < 0 ? e : 0, r < 0 ? strerror(e) : "ok");
        return 0;
    }
    if (!strcmp(t, "sigsys")) {
        signal(SIGSYS, SIG_DFL);
        pid_t c = fork();
        if (c == 0) _exit(0);
        int st = 0; if (c > 0) waitpid(c, &st, 0);
        result(t, "after SIG_DFL, fork=%d errno=%d", c > 0 ? 1 : c, c < 0 ? errno : 0);
        return 0;
    }
    if (!strcmp(t, "setxid")) {
        pthread_t th[3]; for (int i = 0; i < 3; i++) pthread_create(&th[i], NULL, sleeper, NULL);
        int u = getuid(); int r = setresuid(u, u, u); int e = errno;
        result(t, "glibc setresuid with 3 threads: %d errno=%d", r, r ? e : 0);
        return 0;
    }
    if (!strcmp(t, "ssbd")) {
        FILE *f = fopen("/proc/self/status", "r"); char l[256];
        while (fgets(l, sizeof l, f)) if (!strncmp(l, "Speculation_Store_Bypass", 24) || !strncmp(l, "Seccomp:", 8)) { l[strcspn(l, "\n")] = 0; result(t, "%s", l); }
        fclose(f); return 0;
    }
    result(t, "unknown"); return 2;
}
