// Kind-3 safety victim (12-08). target(p) is probed; the BPF program reads 8 bytes at p with bpf_probe_read_user.
// Usage: victim <mode>
//   ptrs     call target with a valid string, NULL, an unmapped page, a PROT_NONE page, a kernel address; exit 0
//   ownfault no handler; after one valid call, dereference NULL itself: must die of SIGSEGV (status 139)
//   hostlate install our own SIGSEGV handler (prints, _exit 7) after start, then target(NULL): with the signal backend,
//            the probe's fault reaches this handler (exit 7); with process_vm_readv it returns -EFAULT (exit 0)
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
volatile const char *g_last; volatile long g_n;
__attribute__((noinline)) int target(const char *p) { g_last = p; g_n++; g_n += (long)p & 1; return (int)g_n; }
static void h(int s) { (void)s; static const char m[] = "host handler\n"; write(2, m, sizeof m - 1); _exit(7); }
int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "ptrs";
    static const char ok[] = "abcdefgh-valid";
    if (!strcmp(mode, "ptrs")) {
        char *un = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); munmap(un, 4096);
        char *pn = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        const char *ps[] = { ok, NULL, un, pn, (const char *)0xffffffff81000000ul, ok };
        for (int r = 0; r < 100; r++) for (unsigned i = 0; i < sizeof ps / sizeof ps[0]; i++) target(ps[i]);
        printf("survived\n"); return 0;
    }
    if (!strcmp(mode, "ownfault")) { target(ok); volatile int *z = NULL; return *z; }
    if (!strcmp(mode, "hostlate")) { signal(SIGSEGV, h); target(ok); target(NULL); printf("no host handler\n"); return 0; }
    return 2;
}
