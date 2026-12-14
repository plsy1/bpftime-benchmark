/* pt_loader_ll (RULES-ll.md): loads launchlate (ll-orig, ll-port) or the uprobe alone (up-only).
 *   usage: pt_loader_ll OBJ.bpf.o OUTDIR
 *   PT_UPROBE_PATH, PT_UPROBE_OFF  where SEC("uprobe") programs attach (path, file offset)
 *   PT_VICTIM_COMM, PT_KERNEL_LIB, PT_KERNEL_VADDR, PT_LAUNCH_LIB, PT_LAUNCH_VADDR
 *                                  host_target: once a process named PT_VICTIM_COMM maps both
 *                                  libraries, launch_vaddr / kernel_vaddr = their bases + vaddr
 *                                  (gpu_ext's loader computed them from the binary's PLT)
 *   PT_GT_RAW_OFFSET_NS            C = globaltimer - CLOCK_MONOTONIC_RAW (clk/gtcal r)
 *   PT_DRAIN_US                    poll period (10,000 = gpu_ext's 10 ms)
 * Every poll writes clock_offset[0] = (RAW - MONOTONIC)(now) + C. ll-port and up-only: host
 * timestamps from the CPU ring buffer (host_ts); ll-port: device starts from the record stream
 * (dev_start). At exit the n-th device start is paired with the n-th host timestamp (clamped
 * difference, gpu_ext's ten bins). ll-orig: its histogram and queue_state are read at exit.
 * Output: OUTDIR/ll.json, OUTDIR/pairs.bin (host, device) for ll-port. */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <bpf/bpf.h>
#include <bpf/libbpf.h>

#define MT_STREAM 1534
#define MT_RINGBUF_CPU 27
#define HIST_BINS 10

struct bpftime_gpu_stream_batch {
	uint64_t epoch;
	uint32_t first_idx, count, rec_bytes, flags;
	const void *data;
};
typedef int (*stream_poll_t)(int, void *,
			     int (*)(void *, const struct bpftime_gpu_stream_batch *),
			     uint64_t, int);

static volatile sig_atomic_t exiting;
static void on_signal(int sig)
{
	(void)sig;
	exiting = 1;
}
static int print_fn(enum libbpf_print_level level, const char *fmt, va_list ap)
{
	if (level == LIBBPF_DEBUG)
		return 0;
	return vfprintf(stderr, fmt, ap);
}
static int64_t now_ns(clockid_t c)
{
	struct timespec ts;
	clock_gettime(c, &ts);
	return (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
}

/* growable u64 lists */
struct list {
	uint64_t *v;
	uint64_t n, cap;
	uint64_t order; /* values smaller than their predecessor */
};
static void push(struct list *l, uint64_t x)
{
	if (l->n == l->cap) {
		l->cap = l->cap ? l->cap * 2 : 1 << 16;
		l->v = realloc(l->v, l->cap * sizeof *l->v);
		if (!l->v) {
			fprintf(stderr, "no memory\n");
			exit(1);
		}
	}
	if (l->n && x < l->v[l->n - 1])
		l->order++;
	l->v[l->n++] = x;
}
static struct list H, D;
static uint64_t bad_size_h, bad_size_d, stream_slot, stream_batches;

static int on_host(void *ctx, void *data, size_t size)
{
	(void)ctx;
	if (size != 8) {
		bad_size_h++;
		return 0;
	}
	push(&H, *(const uint64_t *)data);
	return 0;
}
static int on_batch(void *ctx, const struct bpftime_gpu_stream_batch *b)
{
	(void)ctx;
	stream_batches++;
	for (uint32_t i = 0; i < b->count; i++) {
		if (b->rec_bytes != 8) {
			bad_size_d++;
			continue;
		}
		uint64_t t;
		memcpy(&t, (const uint8_t *)b->data + i * stream_slot + 8, 8);
		push(&D, t);
	}
	return 0;
}

/* gpu_ext's bins */
static uint32_t hist_bin(uint64_t d)
{
	if (d < 100) return 0;
	if (d < 1000) return 1;
	if (d < 10000) return 2;
	if (d < 100000) return 3;
	if (d < 1000000) return 4;
	if (d < 10000000) return 5;
	if (d < 100000000) return 6;
	if (d < 1000000000) return 7;
	if (d < 10000000000ull) return 8;
	return 9;
}
static int cmp_i64(const void *a, const void *b)
{
	int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
	return x < y ? -1 : x > y;
}

static int off_fd = -1;
static int64_t raw_c;
static uint64_t off_writes, off_fail;
static int64_t off_min = INT64_MAX, off_max = INT64_MIN;
static void write_offset(void)
{
	if (off_fd < 0)
		return;
	int64_t raw = now_ns(CLOCK_MONOTONIC_RAW), mono = now_ns(CLOCK_MONOTONIC);
	int64_t off = raw - mono + raw_c;
	uint32_t key = 0;
	if (bpf_map_update_elem(off_fd, &key, &off, BPF_ANY))
		off_fail++;
	off_writes++;
	if (off < off_min)
		off_min = off;
	if (off > off_max)
		off_max = off;
}

/* host_target, as gpu_ext's: written once the victim has mapped both libraries */
struct host_target {
	uint64_t launch_vaddr, kernel_vaddr, valid, handle; /* handle: A2, set by the uprobe */
};
static int ht_fd = -1, ht_done;
static int64_t ht_found_ns;
static long ht_pid;
static struct host_target ht;
static uint64_t lib_base(long pid, const char *lib)
{
	char p[64], line[4608];
	snprintf(p, sizeof p, "/proc/%ld/maps", pid);
	FILE *f = fopen(p, "r");
	if (!f)
		return 0;
	uint64_t base = 0;
	while (fgets(line, sizeof line, f)) {
		unsigned long lo, off;
		char *path = strchr(line, '/');
		if (!path || sscanf(line, "%lx-%*x %*s %lx", &lo, &off) != 2)
			continue;
		path[strcspn(path, "\n")] = 0;
		if (off == 0 && !strcmp(path, lib)) {
			base = lo;
			break;
		}
	}
	fclose(f);
	return base;
}
static void find_target(void)
{
	const char *comm = getenv("PT_VICTIM_COMM"), *kl = getenv("PT_KERNEL_LIB"),
		   *ll = getenv("PT_LAUNCH_LIB"), *kv = getenv("PT_KERNEL_VADDR"),
		   *lv = getenv("PT_LAUNCH_VADDR");
	if (ht_fd < 0 || ht_done || !comm || !kl || !ll || !kv || !lv)
		return;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char *end;
		long pid = strtol(e->d_name, &end, 10);
		if (*end || pid <= 0 || pid == getpid())
			continue;
		char p[64], c[64] = { 0 };
		snprintf(p, sizeof p, "/proc/%ld/comm", pid);
		FILE *f = fopen(p, "r");
		if (!f)
			continue;
		if (!fgets(c, sizeof c, f))
			c[0] = 0;
		fclose(f);
		c[strcspn(c, "\n")] = 0;
		if (strcmp(c, comm))
			continue;
		uint64_t kb = lib_base(pid, kl), lb = lib_base(pid, ll);
		if (!kb || !lb)
			continue;
		ht.kernel_vaddr = kb + strtoull(kv, NULL, 0);
		ht.launch_vaddr = lb + strtoull(lv, NULL, 0);
		ht.valid = 1;
		uint32_t key = 0;
		if (bpf_map_update_elem(ht_fd, &key, &ht, BPF_ANY) == 0) {
			ht_done = 1;
			ht_pid = pid;
			ht_found_ns = now_ns(CLOCK_MONOTONIC);
		}
		break;
	}
	if (d)
		closedir(d);
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: %s OBJ.bpf.o OUTDIR\n", argv[0]);
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	libbpf_set_print(print_fn);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	const char *up_path = getenv("PT_UPROBE_PATH");
	const char *up_off_s = getenv("PT_UPROBE_OFF");
	const char *c_s = getenv("PT_GT_RAW_OFFSET_NS");
	const char *d_s = getenv("PT_DRAIN_US");
	uint64_t drain_us = d_s && *d_s ? strtoull(d_s, NULL, 10) : 10000;
	if (!up_path || !up_off_s || !c_s) {
		fprintf(stderr, "PT_UPROBE_PATH, PT_UPROBE_OFF and PT_GT_RAW_OFFSET_NS are required\n");
		return 2;
	}
	uint64_t up_off = strtoull(up_off_s, NULL, 0);
	raw_c = strtoll(c_s, NULL, 10);

	struct bpf_object *obj = bpf_object__open_file(argv[1], NULL);
	if (!obj || bpf_object__load(obj)) {
		fprintf(stderr, "cannot open or load %s\n", argv[1]);
		return 1;
	}
	struct bpf_map *map, *rbm = NULL, *stm = NULL, *offm = NULL, *histm = NULL, *qm = NULL;
	bpf_object__for_each_map(map, obj)
	{
		const char *n = bpf_map__name(map);
		if (bpf_map__type(map) == MT_RINGBUF_CPU)
			rbm = map;
		else if (bpf_map__type(map) == MT_STREAM)
			stm = map;
		else if (!strcmp(n, "clock_offset"))
			offm = map;
		else if (!strcmp(n, "time_histogram"))
			histm = map;
		else if (!strcmp(n, "queue_state"))
			qm = map;
		else if (!strcmp(n, "host_target"))
			ht_fd = bpf_map__fd(map);
	}
	if (offm)
		off_fd = bpf_map__fd(offm);
	write_offset();
	struct ring_buffer *rb = NULL;
	if (rbm) {
		rb = ring_buffer__new(bpf_map__fd(rbm), on_host, NULL, NULL);
		if (!rb) {
			fprintf(stderr, "ring_buffer__new failed: %d\n", -errno);
			return 1;
		}
	}
	stream_poll_t stream_poll = NULL;
	int stfd = -1;
	if (stm) {
		stream_poll = (stream_poll_t)dlsym(RTLD_DEFAULT,
						   "bpftime_syscall_server__poll_gpu_stream");
		if (!stream_poll) {
			fprintf(stderr, "no bpftime_syscall_server__poll_gpu_stream\n");
			return 1;
		}
		stream_slot = 8 + bpf_map__value_size(stm);
		stfd = bpf_map__fd(stm);
	}
	struct bpf_program *prog;
	bpf_object__for_each_program(prog, obj)
	{
		struct bpf_link *link;
		if (!strcmp(bpf_program__section_name(prog), "uprobe"))
			link = bpf_program__attach_uprobe(prog, false, -1, up_path, up_off);
		else
			link = bpf_program__attach(prog);
		if (!link) {
			fprintf(stderr, "attach %s failed: %d\n", bpf_program__name(prog), -errno);
			return 1;
		}
		printf("attached %s (%s)\n", bpf_program__name(prog),
		       bpf_program__section_name(prog));
	}
	printf("ready\n");
	int64_t ready_ns = now_ns(CLOCK_MONOTONIC);
	uint64_t polls = 0, poll_err = 0;
	while (!exiting) {
		if (stream_poll) {
			/* a stream's poll waits for the producer's wake-up */
			if (stream_poll(stfd, NULL, on_batch, 0, (int)(drain_us / 1000)) < 0 &&
			    errno != EINTR)
				poll_err++;
		} else {
			usleep(drain_us);
		}
		if (rb && ring_buffer__poll(rb, 0) < 0 && errno != EINTR)
			poll_err++;
		write_offset();
		find_target();
		polls++;
	}
	/* the final drain */
	uint64_t final_polls = 0;
	if (stream_poll)
		while (final_polls < 1000 && stream_poll(stfd, NULL, on_batch, 0, 0) > 0)
			final_polls++;
	if (rb)
		ring_buffer__consume(rb);

	char path[4096];
	snprintf(path, sizeof path, "%s/ll.json", argv[2]);
	FILE *j = fopen(path, "w");
	if (!j)
		return 1;
	fprintf(j, "{\"object\": \"%s\", \"raw_c\": %" PRId64 ", \"offset_writes\": %" PRIu64
		   ", \"offset_fail\": %" PRIu64 ", \"offset_min\": %" PRId64 ", \"offset_max\": %" PRId64
		   ", \"polls\": %" PRIu64 ", \"poll_errors\": %" PRIu64 ", \"final_polls\": %" PRIu64
		   ", \"stream_batches\": %" PRIu64 ", ",
		argv[1], raw_c, off_writes, off_fail, off_min, off_max, polls, poll_err, final_polls,
		stream_batches);
	if (ht_fd >= 0) {
		uint32_t key = 0;
		bpf_map_lookup_elem(ht_fd, &key, &ht);
	}
	fprintf(j, "\"handle\": \"0x%" PRIx64 "\", ", ht.handle);
	fprintf(j, "\"target\": {\"pid\": %ld, \"found_ms_after_ready\": %.1f, \"launch\": \"0x%" PRIx64
		   "\", \"kernel\": \"0x%" PRIx64 "\", \"valid\": %" PRIu64 "}, ",
		ht_pid, ht_done ? (ht_found_ns - ready_ns) / 1e6 : -1.0, ht.launch_vaddr, ht.kernel_vaddr, ht.valid);
	fprintf(j, "\"host\": %" PRIu64 ", \"host_order\": %" PRIu64 ", \"host_bad_size\": %" PRIu64
		   ", \"device\": %" PRIu64 ", \"device_order\": %" PRIu64 ", \"device_bad_size\": %" PRIu64 ", ",
		H.n, H.order, bad_size_h, D.n, D.order, bad_size_d);
	const char *hd = getenv("PT_HOST_DUMP"); /* debug only: the host records as read */
	if (hd && *hd) {
		FILE *f = fopen(hd, "wb");
		if (f) {
			fwrite(H.v, 8, H.n, f);
			fclose(f);
		}
	}
	if (stm) {
		/* pair in order */
		uint64_t n = H.n < D.n ? H.n : D.n, hist[HIST_BINS] = { 0 }, negative = 0;
		int64_t *dd = calloc(n ? n : 1, sizeof *dd);
		snprintf(path, sizeof path, "%s/pairs.bin", argv[2]);
		FILE *pb = fopen(path, "wb");
		for (uint64_t i = 0; i < n; i++) {
			int64_t d = (int64_t)(D.v[i] - H.v[i]);
			dd[i] = d;
			if (d < 0)
				negative++;
			hist[hist_bin(D.v[i] > H.v[i] ? D.v[i] - H.v[i] : 0)]++;
			if (pb) {
				fwrite(&H.v[i], 8, 1, pb);
				fwrite(&D.v[i], 8, 1, pb);
			}
		}
		if (pb)
			fclose(pb);
		qsort(dd, n, sizeof *dd, cmp_i64);
		fprintf(j, "\"paired\": %" PRIu64 ", \"negative\": %" PRIu64 ", \"hist\": [", n, negative);
		for (int i = 0; i < HIST_BINS; i++)
			fprintf(j, "%s%" PRIu64, i ? ", " : "", hist[i]);
		fprintf(j, "], \"delta_ns\": {\"p10\": %" PRId64 ", \"p50\": %" PRId64 ", \"p90\": %" PRId64
			   ", \"min\": %" PRId64 ", \"max\": %" PRId64 "}, ",
			n ? dd[n / 10] : 0, n ? dd[n / 2] : 0, n ? dd[(n * 9) / 10] : 0, n ? dd[0] : 0,
			n ? dd[n - 1] : 0);
		free(dd);
	}
	if (histm) {
		fprintf(j, "\"orig_hist\": [");
		for (uint32_t k = 0; k < HIST_BINS; k++) {
			uint64_t v = ~0ull;
			bpf_map_lookup_elem(bpf_map__fd(histm), &k, &v);
			fprintf(j, "%s%" PRIu64, k ? ", " : "", v);
		}
		fprintf(j, "], ");
	}
	if (qm) {
		fprintf(j, "\"queue_state\": [");
		for (uint32_t k = 0; k < 4; k++) {
			uint64_t v = ~0ull;
			bpf_map_lookup_elem(bpf_map__fd(qm), &k, &v);
			fprintf(j, "%s%" PRIu64, k ? ", " : "", v);
		}
		fprintf(j, "], ");
	}
	fprintf(j, "\"done\": 1}\n");
	fclose(j);
	printf("host %" PRIu64 " device %" PRIu64 "\n", H.n, D.n);
	printf("done\n");
	return 0;
}
