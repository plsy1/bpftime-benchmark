// 12-11 hook microbenchmark: an empty uprobe program, attached by ub.c to a given function+offset.
#include <vmlinux.h>
#include <bpf/bpf_helpers.h>
SEC("uprobe")
int ub_empty(void *ctx) { return 0; }
char LICENSE[] SEC("license") = "GPL";
