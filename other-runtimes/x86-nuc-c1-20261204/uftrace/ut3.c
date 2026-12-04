// uftrace kind 3: string-argument reads check a cached map of readable regions.
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
__attribute__((noinline)) int f(const char *s) { return s != 0; }
int main(int argc, char **argv) {
    long pg = sysconf(_SC_PAGESIZE);
    char *p = mmap(0, pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    strcpy(p, "hello");
    f(p);                                     // region cached as readable
    munmap(p, pg);
    dprintf(2, "STEP unmapped\n");
    f(p);                                     // the application never dereferences p
    dprintf(2, "STEP survived\n");
    return 0;
}
