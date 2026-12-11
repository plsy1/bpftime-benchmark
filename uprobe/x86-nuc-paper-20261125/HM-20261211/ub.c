// 12-11 hook microbenchmark loader: ub <binary> <function> <offset>; attaches ub.bpf.c's empty uprobe,
// prints "Successfully started!" and waits for SIGINT/SIGTERM. Same binary for kernel and bpftime (syscall-server) runs.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <bpf/libbpf.h>
#include "ub.skel.h"
static volatile sig_atomic_t stop;
static void on_sig(int s) { (void)s; stop = 1; }
int main(int argc, char **argv) {
	if (argc < 4) { fprintf(stderr, "usage: ub <binary> <function> <offset>\n"); return 1; }
	struct ub_bpf *skel = ub_bpf__open_and_load();
	if (!skel) { fprintf(stderr, "open_and_load failed\n"); return 1; }
	LIBBPF_OPTS(bpf_uprobe_opts, o, .func_name = argv[2]);
	struct bpf_link *l = bpf_program__attach_uprobe_opts(skel->progs.ub_empty, -1, argv[1], strtoul(argv[3], NULL, 0), &o);
	if (!l) { fprintf(stderr, "attach failed\n"); return 1; }
	signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
	printf("Successfully started!\n"); fflush(stdout);
	while (!stop) pause();
	bpf_link__destroy(l); ub_bpf__destroy(skel); return 0;
}
