// E5-harm loader. Usage: hrtool OBJ OUT CGID SPEC...
//   SPEC = PROG (attach by its own SEC, a tracepoint) or PROG:BINARY:FUNC (uprobe on FUNC in BINARY, all processes).
// Loads only the listed programs. If OBJ has a "cfg" map, cfg[0] = CGID before attach. Prints "attached", waits for
// SIGINT/SIGTERM, detaches, then dumps `recs` to OUT:
//   # stats calls C fail F
//   t pid_tgid uid_gid kind a0 a1 a2 comm_hex
// Same binary for the kernel (run plainly) and bpftime (LD_PRELOAD=libbpftime-syscall-server.so).
#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <linux/types.h>
#include "harm.h"

#define MAXSPEC 8
static volatile sig_atomic_t exiting;
static void on_signal(int sig)
{
	(void)sig;
	exiting = 1;
}

int main(int argc, char **argv)
{
	if (argc < 5 || argc - 4 > MAXSPEC) {
		fprintf(stderr, "usage: hrtool OBJ OUT CGID SPEC...\n");
		return 1;
	}
	int n = argc - 4;
	char *prog[MAXSPEC], *bin[MAXSPEC], *fn[MAXSPEC];
	for (int i = 0; i < n; i++) {
		char *s = strdup(argv[4 + i]);
		prog[i] = strtok(s, ":");
		bin[i] = strtok(NULL, ":");
		fn[i] = bin[i] ? strtok(NULL, ":") : NULL;
		if (bin[i] && !fn[i]) {
			fprintf(stderr, "bad spec %s\n", argv[4 + i]);
			return 1;
		}
	}
	struct bpf_object *obj = bpf_object__open_file(argv[1], NULL);
	if (!obj) {
		fprintf(stderr, "failed to open %s\n", argv[1]);
		return 1;
	}
	struct bpf_program *p[MAXSPEC], *q;
	for (int i = 0; i < n; i++) {
		p[i] = bpf_object__find_program_by_name(obj, prog[i]);
		if (!p[i]) {
			fprintf(stderr, "no program %s\n", prog[i]);
			return 1;
		}
	}
	bpf_object__for_each_program(q, obj) {
		int want = 0;
		for (int i = 0; i < n; i++)
			want |= q == p[i];
		bpf_program__set_autoload(q, want);
	}
	if (bpf_object__load(obj)) {
		fprintf(stderr, "failed to load %s\n", argv[1]);
		return 1;
	}
	struct bpf_map *cfg = bpf_object__find_map_by_name(obj, "cfg");
	if (cfg) {
		__u32 z = 0;
		__u64 cg = strtoull(argv[3], NULL, 10);
		if (bpf_map_update_elem(bpf_map__fd(cfg), &z, &cg, BPF_ANY)) {
			fprintf(stderr, "cfg update failed\n");
			return 1;
		}
	}
	struct bpf_link *link[MAXSPEC];
	for (int i = 0; i < n; i++) {
		if (!bin[i]) {
			link[i] = bpf_program__attach(p[i]);
		} else {
			LIBBPF_OPTS(bpf_uprobe_opts, opts, .func_name = fn[i]);
			link[i] = bpf_program__attach_uprobe_opts(p[i], -1, bin[i], 0, &opts);
		}
		if (!link[i]) {
			fprintf(stderr, "failed to attach %s: %s\n", argv[4 + i], strerror(errno));
			return 1;
		}
	}
	struct bpf_map *recs = bpf_object__find_map_by_name(obj, "recs");
	struct bpf_map *stats = bpf_object__find_map_by_name(obj, "stats");
	if (!recs || !stats) {
		fprintf(stderr, "maps missing\n");
		return 1;
	}
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	printf("attached\n");
	fflush(stdout);
	while (!exiting)
		pause();
	for (int i = 0; i < n; i++)
		bpf_link__destroy(link[i]);  // no new records while dumping
	FILE *out = fopen(argv[2], "w");
	if (!out) {
		fprintf(stderr, "cannot open %s: %s\n", argv[2], strerror(errno));
		return 1;
	}
	unsigned long long st[2] = {};
	for (__u32 i = 0; i < 2; i++)
		bpf_map_lookup_elem(bpf_map__fd(stats), &i, &st[i]);
	fprintf(out, "# stats calls %llu fail %llu\n", st[0], st[1]);
	int fd = bpf_map__fd(recs);
	struct rkey key, next;
	unsigned long long cnt = 0;
	int have = bpf_map_get_next_key(fd, NULL, &next) == 0;
	while (have) {
		key = next;
		struct rrec r;
		if (bpf_map_lookup_elem(fd, &key, &r) == 0) {
			fprintf(out, "%llu %llu %llu %llu %llu %llu %llu ", (unsigned long long)r.t,
				(unsigned long long)r.pid_tgid, (unsigned long long)r.uid_gid,
				(unsigned long long)r.kind, (unsigned long long)r.a0, (unsigned long long)r.a1,
				(unsigned long long)r.a2);
			for (int i = 0; i < 16; i++)
				fprintf(out, "%02x", (unsigned char)r.comm[i]);
			fputc('\n', out);
			cnt++;
		}
		have = bpf_map_get_next_key(fd, &key, &next) == 0;
	}
	fclose(out);
	printf("dumped %llu calls %llu fail %llu\n", cnt, st[0], st[1]);
	fflush(stdout);
	bpf_object__close(obj);
	return 0;
}
