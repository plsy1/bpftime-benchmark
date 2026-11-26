// SPDX-License-Identifier: MIT
//
// hookbench: kernel-side cost of the view hooks (M2). Runs as root.
//
//   hookbench [--viewd PATH] [--pin-dir D] [--cpu N] [--blocks off,on,off,on]
//             [--scale F] [--batches B]
//
// Four operations, each the trigger of one or two hooks:
//   setresuid  raw setresuid between (4242,4242,0) and (0,0,0)   commit_creds
//              (alternating: setresuid returns before commit_creds when
//              nothing changes)
//   prctl      PR_SET_NAME alternating two names                 task_rename
//   fork       fork + child _exit(0) + waitpid                  newtask + exit
//   pthread    pthread_create + pthread_join                    newtask + exit
// Blocks alternate with the view off and on (tern_viewd start/stop around
// each "on" block), so slow drift of the machine shows up in both arms. Each
// block runs every operation in B batches; a batch's ns/op is one sample. The
// delta is mean(on) - mean(off) over all batch samples, with a normal 95% CI
// (Welch standard error). One JSON line per operation.
//
// G4 (plan section 1.2): fork+exit and pthread_create+join must not grow by
// more than 1 us and 10% per operation; setresuid and prctl are reported.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define UID_A 4242u
#define MAX_BLOCKS 16
#define MAX_BATCHES 200

enum { OP_SETRESUID, OP_PRCTL, OP_FORK, OP_PTHREAD, OP__COUNT };
static const char *const op_name[OP__COUNT] = { "setresuid", "prctl", "fork", "pthread" };
// Operations per block at --scale 1 (about 10 s per block on the NUC).
static const double op_base_n[OP__COUNT] = { 1e6, 1e6, 2e4, 1e5 };

static char g_viewd[PATH_MAX];
static char g_pin_dir[PATH_MAX] = "/sys/fs/bpf/tern_view_hookbench";
static bool g_viewd_running;
static pid_t g_controller;

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// ---------------------------------------------------------------- tern_viewd

static int run_viewd(const char *const argv[], char *out, size_t cap)
{
	int pfd[2];
	if (pipe(pfd))
		return -1;
	fflush(stdout);
	pid_t c = fork();
	if (c < 0)
		return -1;
	if (c == 0) {
		dup2(pfd[1], 1);
		close(pfd[0]);
		close(pfd[1]);
		execv(argv[0], (char *const *)argv);
		fprintf(stderr, "exec %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	close(pfd[1]);
	size_t n = 0;
	ssize_t r;
	while (n + 1 < cap && (r = read(pfd[0], out + n, cap - 1 - n)) > 0)
		n += (size_t)r;
	out[n] = 0;
	close(pfd[0]);
	int st = 0;
	waitpid(c, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

static int viewd_start(void)
{
	const char *argv[] = { g_viewd, "start", "--pin-dir", g_pin_dir, NULL };
	char out[512];
	int rc = run_viewd(argv, out, sizeof(out));
	if (rc != 0 || !strstr(out, "ready")) {
		fprintf(stderr, "hookbench: viewd start failed (rc %d): %s\n", rc, out);
		return -1;
	}
	g_viewd_running = true;
	fprintf(stderr, "hookbench: viewd %s", out);
	return 0;
}

static void viewd_stop(void)
{
	if (!g_viewd_running || getpid() != g_controller)
		return;
	const char *argv[] = { g_viewd, "stop", "--pin-dir", g_pin_dir, NULL };
	char out[512];
	int rc = run_viewd(argv, out, sizeof(out));
	fprintf(stderr, "hookbench: viewd stop rc=%d %s", rc, out);
	g_viewd_running = false;
}

static void on_signal(int sig)
{
	(void)sig;
	exit(130); // atexit: viewd_stop
}

// Any view pinned by someone else (an E5 leg, the nginx session) means the
// hooks are attached during "off" blocks too.
static int foreign_views(void)
{
	DIR *d = opendir("/sys/fs/bpf");
	if (!d)
		return -1;
	int n = 0;
	struct dirent *e;
	const char *mine = strrchr(g_pin_dir, '/');
	mine = mine ? mine + 1 : g_pin_dir;
	while ((e = readdir(d)))
		if (!strncmp(e->d_name, "tern_view", 9) && strcmp(e->d_name, mine))
			n++;
	closedir(d);
	return n;
}

// ---------------------------------------------------------------- operations

static void *empty_thread(void *p)
{
	return p;
}

// Runs n operations; returns ns per operation, or -1 on a failure.
static double run_op(int op, uint64_t n)
{
	uint64_t t0 = now_ns(), t1;
	switch (op) {
	case OP_SETRESUID:
		for (uint64_t i = 0; i < n; i++) {
			long r = (i & 1) ? syscall(SYS_setresuid, 0, 0, 0)
					 : syscall(SYS_setresuid, UID_A, UID_A, 0);
			if (r) {
				syscall(SYS_setresuid, 0, 0, 0);
				return -1;
			}
		}
		t1 = now_ns();
		// Saved uid is 0 throughout, so this always works: leave as root.
		syscall(SYS_setresuid, 0, 0, 0);
		return (double)(t1 - t0) / (double)n;
	case OP_PRCTL:
		for (uint64_t i = 0; i < n; i++)
			if (prctl(PR_SET_NAME, (unsigned long)((i & 1) ? "hb-b" : "hb-a"), 0, 0, 0))
				return -1;
		break;
	case OP_FORK:
		for (uint64_t i = 0; i < n; i++) {
			pid_t c = fork();
			if (c == 0)
				_exit(0);
			if (c < 0)
				return -1;
			int st;
			if (waitpid(c, &st, 0) != c)
				return -1;
		}
		break;
	case OP_PTHREAD:
		for (uint64_t i = 0; i < n; i++) {
			pthread_t t;
			if (pthread_create(&t, NULL, empty_thread, NULL))
				return -1;
			pthread_join(t, NULL);
		}
		break;
	}
	return (double)(now_ns() - t0) / (double)n;
}

// ---------------------------------------------------------------- statistics

struct moments {
	double mean, var;
	int n;
};

static struct moments moments_of(const double *v, int n)
{
	struct moments m = { 0, 0, n };
	if (n <= 0)
		return m;
	for (int i = 0; i < n; i++)
		m.mean += v[i];
	m.mean /= n;
	for (int i = 0; i < n; i++)
		m.var += (v[i] - m.mean) * (v[i] - m.mean);
	m.var = n > 1 ? m.var / (n - 1) : 0;
	return m;
}

// ---------------------------------------------------------------- main

static double samples[OP__COUNT][MAX_BLOCKS][MAX_BATCHES];

int main(int argc, char **argv)
{
	ssize_t sl = readlink("/proc/self/exe", g_viewd, sizeof(g_viewd) - 1);
	if (sl > 0) {
		g_viewd[sl] = 0;
		char *slash = strrchr(g_viewd, '/');
		size_t off = slash ? (size_t)(slash + 1 - g_viewd) : 0;
		snprintf(g_viewd + off, sizeof(g_viewd) - off, "tern_viewd");
	}
	char blocks_arg[128] = "off,on,off,on", blocks_print[128];
	double scale = 1.0;
	int batches = 20, cpu = -1;
	static const struct option lo[] = {
		{ "viewd", required_argument, NULL, 'V' },
		{ "pin-dir", required_argument, NULL, 'p' },
		{ "cpu", required_argument, NULL, 'C' },
		{ "blocks", required_argument, NULL, 'b' },
		{ "scale", required_argument, NULL, 's' },
		{ "batches", required_argument, NULL, 'B' },
		{ NULL, 0, NULL, 0 },
	};
	int c;
	while ((c = getopt_long(argc, argv, "", lo, NULL)) != -1) {
		switch (c) {
		case 'V':
			snprintf(g_viewd, sizeof(g_viewd), "%s", optarg);
			break;
		case 'p':
			snprintf(g_pin_dir, sizeof(g_pin_dir), "%s", optarg);
			break;
		case 'C':
			cpu = atoi(optarg);
			break;
		case 'b':
			snprintf(blocks_arg, sizeof(blocks_arg), "%s", optarg);
			break;
		case 's':
			scale = atof(optarg);
			break;
		case 'B':
			batches = atoi(optarg);
			break;
		default:
			fprintf(stderr, "usage: hookbench [--viewd PATH] [--pin-dir D] [--cpu N] "
					"[--blocks off,on,...] [--scale F] [--batches B]\n");
			return 2;
		}
	}
	if (batches < 2 || batches > MAX_BATCHES || scale <= 0)
		return fprintf(stderr, "hookbench: bad --batches/--scale\n"), 2;
	snprintf(blocks_print, sizeof(blocks_print), "%s", blocks_arg); // strtok cuts blocks_arg
	bool on[MAX_BLOCKS];
	int nblocks = 0;
	for (char *t = strtok(blocks_arg, ","); t; t = strtok(NULL, ",")) {
		if (nblocks == MAX_BLOCKS || (strcmp(t, "on") && strcmp(t, "off")))
			return fprintf(stderr, "hookbench: bad --blocks\n"), 2;
		on[nblocks++] = !strcmp(t, "on");
	}
	if (geteuid() != 0)
		return fprintf(stderr, "hookbench: needs root\n"), 2;
	if (cpu >= 0) {
		cpu_set_t set;
		CPU_ZERO(&set);
		CPU_SET(cpu, &set);
		if (sched_setaffinity(0, sizeof(set), &set))
			return fprintf(stderr, "hookbench: affinity %d: %s\n", cpu, strerror(errno)), 1;
	}
	g_controller = getpid();
	atexit(viewd_stop);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	int foreign = foreign_views();
	printf("{\"hookbench\":true,\"cpu\":%d,\"blocks\":\"%s\",\"scale\":%g,\"batches\":%d,"
	       "\"foreign_views\":%d}\n",
	       cpu, blocks_print, scale, batches, foreign);
	fflush(stdout);
	if (foreign > 0)
		fprintf(stderr, "hookbench: WARNING %d other tern_view pin dirs: hooks are on in "
				"'off' blocks too\n",
			foreign);

	for (int b = 0; b < nblocks; b++) {
		if (on[b] && viewd_start())
			return 1;
		for (int op = 0; op < OP__COUNT; op++) {
			uint64_t per = (uint64_t)(op_base_n[op] * scale / batches);
			if (per == 0)
				per = 1;
			run_op(op, per / 10 + 1); // warm-up
			for (int k = 0; k < batches; k++) {
				double v = run_op(op, per);
				if (v < 0) {
					fprintf(stderr, "hookbench: %s failed: %s\n", op_name[op],
						strerror(errno));
					return 1;
				}
				samples[op][b][k] = v;
			}
		}
		if (on[b])
			viewd_stop();
		fprintf(stderr, "hookbench: block %d (%s) done\n", b, on[b] ? "on" : "off");
	}

	for (int op = 0; op < OP__COUNT; op++) {
		static double off_v[MAX_BLOCKS * MAX_BATCHES], on_v[MAX_BLOCKS * MAX_BATCHES];
		int n_off = 0, n_on = 0;
		printf("{\"op\":\"%s\",\"block_means_ns\":[", op_name[op]);
		for (int b = 0; b < nblocks; b++) {
			struct moments bm = moments_of(samples[op][b], batches);
			printf("%s{\"view\":\"%s\",\"mean\":%.1f}", b ? "," : "", on[b] ? "on" : "off",
			       bm.mean);
			for (int k = 0; k < batches; k++) {
				if (on[b])
					on_v[n_on++] = samples[op][b][k];
				else
					off_v[n_off++] = samples[op][b][k];
			}
		}
		printf("]");
		struct moments mo = moments_of(off_v, n_off), mn = moments_of(on_v, n_on);
		if (n_off && n_on) {
			double d = mn.mean - mo.mean;
			double se = sqrt(mo.var / n_off + mn.var / n_on);
			printf(",\"off_ns\":%.1f,\"on_ns\":%.1f,\"delta_ns\":%.1f,\"ci95_ns\":[%.1f,%.1f],"
			       "\"rel\":%.4f,\"n_off\":%d,\"n_on\":%d",
			       mo.mean, mn.mean, d, d - 1.96 * se, d + 1.96 * se,
			       mo.mean > 0 ? d / mo.mean : 0, n_off, n_on);
		}
		printf("}\n");
	}
	return 0;
}
