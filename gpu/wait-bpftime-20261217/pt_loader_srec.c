// SPDX-License-Identifier: GPL-2.0
/* pt_loader_srec OBJ.bpf.o OUTDIR   (record streams, 2026-12-03, RULES-srec.md)
 * ../rec/pt_loader_rec.c with a consumer for a 1534 map too: the batch poll
 * (bpftime_syscall_server__poll_gpu_stream; with PT_DRAIN_US=N > 0 it waits
 * up to N us for the producer's wake-up each call), each batch handed to the
 * same per-record checks; at exit the map's 29 status words go into rec.json
 * ("status"). For 1527 as before. Original header:
 * pt_loader with a consumer for 1527 (GPU_RINGBUF_MAP) maps. Loads and attaches
 * every program of OBJ under the bpftime syscall server, then
 *   PT_DRAIN_US=N  (N > 0) sleeps N us, then polls the first 1527 map of OBJ
 *                  through bpftime_syscall_server__poll_gpu_ringbuf_map, in a
 *                  loop (as the examples do); 0 or unset: polls only at exit.
 * On SIGINT/SIGTERM: the final drain (polls until a poll returns 0, at most
 * 1,000 polls), then the other maps are dumped as pt_loader does
 * (OUTDIR/<map>.bin, maps.json), and OUTDIR/rec.json is written.
 * The callback is light: counts, per-tid checks, rings per poll, SM and warp
 * slot counts; nothing printed per record.
 *   PT_REC_SZ      expected record size (16 by default)
 *   PT_REC_SEQ=1   records carry word 2 = sequence, word 3 = check (k1)
 *   PT_REC_FIRST=E delivered sequence numbers must be < E (drop-newest, k1)
 *   PT_REC_RAW=path  every record appended to path (rec-raw and k1 only)
 * Thread count for the per-tid arrays: BPFTIME_MAP_GPU_THREAD_COUNT, else
 * 1,024 (the map's default). Records: word 0 = tid | SM << 32 | warp slot <<
 * 40 | lane << 48 | kernel << 56, word 1 = globaltimer. */
#define _GNU_SOURCE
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

#define MT_RINGBUF 1527
#define MT_STREAM 1534
#define STATUS_KEY_BASE 0x40000000u
static const char *STATUS_NAMES[] = {
	"DELIVERIES", "STATE", "OWNER_PID", "SYNCS_COVERED", "ATTEMPTS",
	"RESERVED", "ENQUEUED", "CONSUMED", "OPEN", "PENDING", "DROP_FULL",
	"DROP_CLOSED", "DROP_SIZE", "DROP_ALIGN", "DROP_UNROUTED",
	"DROP_NO_ROOM", "LOST_PENDING_AT_EXIT", "FAULTS", "HELD_PASSES",
	"GEOMETRY", "DROP_EXIT_QUEUE_FULL", "UNACCOUNTED_MAX", "DROP_NORING",
	"NORING_SIZE", "EXIT_DELIVERY", "READER_STATE", "NORING_ALIGN",
	"NORING_UNROUTED", "PRODUCERS_REFUSED"
};
#define NUM_STATUS 29
/* as bpftime_shm.hpp */
struct bpftime_gpu_stream_batch {
	uint64_t epoch;
	uint32_t first_idx, count, rec_bytes, flags;
	const void *data;
};
typedef int (*stream_poll_t)(int, void *,
			     int (*)(void *, const struct bpftime_gpu_stream_batch *),
			     uint64_t, int);
static uint64_t stream_slot; /* 8 + value_size */
static uint64_t stream_batches, stream_late;
#define CHECK_K 0x5a5a5a5a5a5a5a5aULL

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
static uint64_t now_ns(clockid_t c)
{
	struct timespec ts;
	clock_gettime(c, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
static uint64_t env_u64(const char *n, uint64_t d)
{
	const char *v = getenv(n);
	return v && *v ? strtoull(v, NULL, 10) : d;
}

typedef int (*poll_fn_t)(int, void *, void (*)(const void *, uint64_t, void *));

/* the consumer's state */
static struct {
	uint64_t threads, sz, seq, first;
	uint32_t *cnt;
	uint64_t *last_w1, *last_seq;
	uint8_t *seen;
	uint64_t records, bytes, bad_tid, bad_size, w1_zero, w1_order, w1_dup,
		poll_order, seq_dup, seq_order, seq_gaps, bad_check, not_first,
		seq_none;
	uint64_t sm[16], slot[16][64], kern[8];
	/* per poll */
	uint64_t poll_records, poll_rings, poll_last_tid;
	int poll_any;
	FILE *raw;
} S;

static void on_record(const void *data, uint64_t size, void *ctx)
{
	(void)ctx;
	S.records++;
	S.bytes += size;
	S.poll_records++;
	if (S.raw)
		fwrite(data, 1, size, S.raw);
	if (size != S.sz || size < 16) {
		S.bad_size++;
		if (size < 16)
			return;
	}
	uint64_t w[4] = { 0, 0, 0, 0 };
	memcpy(w, data, size >= 32 ? 32 : size);
	uint64_t tid = w[0] & 0xffffffffull;
	uint64_t sm = (w[0] >> 32) & 0xff, slot = (w[0] >> 40) & 0xff,
		 k = (w[0] >> 56) & 0xff;
	if (sm < 16)
		S.sm[sm]++;
	if (sm < 16 && slot < 64)
		S.slot[sm][slot]++;
	if (k < 8)
		S.kern[k]++;
	/* thread-major delivery: tids never decrease within one poll */
	if (S.poll_any && tid < S.poll_last_tid)
		S.poll_order++;
	if (!S.poll_any || tid != S.poll_last_tid)
		S.poll_rings++;
	S.poll_any = 1;
	S.poll_last_tid = tid;
	if (tid >= S.threads) {
		S.bad_tid++;
		return;
	}
	if (w[1] == 0)
		S.w1_zero++;
	if (S.seen[tid]) {
		if (w[1] == S.last_w1[tid])
			S.w1_dup++;
		else if (w[1] < S.last_w1[tid])
			S.w1_order++;
	}
	if (S.seq) {
		if ((w[0] ^ w[1] ^ w[2] ^ CHECK_K) != w[3])
			S.bad_check++;
		if (w[2] == ~0ull)
			S.seq_none++;
		else {
			if (S.first && w[2] >= S.first)
				S.not_first++;
			if (S.seen[tid]) {
				if (w[2] == S.last_seq[tid])
					S.seq_dup++;
				else if (w[2] < S.last_seq[tid])
					S.seq_order++;
				else if (w[2] != S.last_seq[tid] + 1)
					S.seq_gaps += w[2] - S.last_seq[tid] - 1;
			} else if (w[2] != 0) {
				S.seq_gaps += w[2];
			}
			S.last_seq[tid] = w[2];
		}
	}
	S.last_w1[tid] = w[1];
	S.seen[tid] = 1;
	S.cnt[tid]++;
}

/* poll statistics */
static struct {
	uint64_t polls, with_records, max_records, max_rings, ns_sum, ns_max;
	uint32_t *ns; /* per poll, capped */
	uint64_t cap;
} P;

static int on_batch(void *ctx, const struct bpftime_gpu_stream_batch *b)
{
	(void)ctx;
	stream_batches++;
	if (b->flags & 1)
		stream_late += b->count;
	for (uint32_t i = 0; i < b->count; i++)
		on_record((const uint8_t *)b->data + i * stream_slot + 8,
			  b->rec_bytes, NULL);
	return 0;
}
static stream_poll_t stream_poll;
static int stream_timeout_ms;

static int do_poll(poll_fn_t fn, int fd)
{
	S.poll_records = 0;
	S.poll_rings = 0;
	S.poll_any = 0;
	uint64_t t0 = now_ns(CLOCK_MONOTONIC);
	int r = stream_poll ? stream_poll(fd, NULL, on_batch, 0, stream_timeout_ms) :
			      fn(fd, NULL, on_record);
	uint64_t dt = now_ns(CLOCK_MONOTONIC) - t0;
	P.polls++;
	P.ns_sum += dt;
	if (dt > P.ns_max)
		P.ns_max = dt;
	if (P.polls <= P.cap)
		P.ns[P.polls - 1] = dt > 0xffffffffull ? 0xffffffffu : (uint32_t)dt;
	if (S.poll_records) {
		P.with_records++;
		if (S.poll_records > P.max_records)
			P.max_records = S.poll_records;
		if (S.poll_rings > P.max_rings)
			P.max_rings = S.poll_rings;
	}
	return r;
}

static int cmp_u32(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static void status_line(FILE *f, const char *key, const char *tag)
{
	FILE *s = fopen("/proc/self/status", "r");
	char line[256];
	if (!s)
		return;
	while (fgets(line, sizeof line, s)) {
		if (strncmp(line, key, strlen(key)) == 0) {
			unsigned long kb = 0;
			sscanf(line + strlen(key), "%lu", &kb);
			fprintf(f, "\"%s_%s_kb\": %lu, ", tag, key[3] == 'S' ? "rss" : key, kb);
		}
	}
	fclose(s);
}
static void mem_fields(FILE *f, const char *tag)
{
	FILE *s = fopen("/proc/self/status", "r");
	char line[256];
	if (!s)
		return;
	while (fgets(line, sizeof line, s)) {
		unsigned long kb;
		if (sscanf(line, "VmRSS: %lu", &kb) == 1)
			fprintf(f, "\"%s_vmrss_kb\": %lu, ", tag, kb);
		else if (sscanf(line, "RssAnon: %lu", &kb) == 1)
			fprintf(f, "\"%s_rssanon_kb\": %lu, ", tag, kb);
		else if (sscanf(line, "RssShmem: %lu", &kb) == 1)
			fprintf(f, "\"%s_rssshmem_kb\": %lu, ", tag, kb);
	}
	fclose(s);
	(void)status_line;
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
	uint64_t drain_us = env_u64("PT_DRAIN_US", 0);
	S.threads = env_u64("BPFTIME_MAP_GPU_THREAD_COUNT", 1024);
	S.sz = env_u64("PT_REC_SZ", 16);
	S.seq = env_u64("PT_REC_SEQ", 0);
	S.first = env_u64("PT_REC_FIRST", 0);
	struct bpf_object *obj = bpf_object__open_file(argv[1], NULL);
	if (!obj) {
		fprintf(stderr, "cannot open %s\n", argv[1]);
		return 1;
	}
	uint64_t l0 = now_ns(CLOCK_MONOTONIC);
	if (bpf_object__load(obj)) {
		fprintf(stderr, "load failed\n");
		return 1;
	}
	uint64_t load_ns = now_ns(CLOCK_MONOTONIC) - l0;
	S.cnt = calloc(S.threads, sizeof *S.cnt);
	S.last_w1 = calloc(S.threads, sizeof *S.last_w1);
	S.last_seq = calloc(S.threads, sizeof *S.last_seq);
	S.seen = calloc(S.threads, 1);
	P.cap = 1u << 20;
	P.ns = calloc(P.cap, sizeof *P.ns);
	if (!S.cnt || !S.last_w1 || !S.last_seq || !S.seen || !P.ns) {
		fprintf(stderr, "no memory for the consumer state\n");
		return 1;
	}
	const char *raw = getenv("PT_REC_RAW");
	if (raw && *raw) {
		S.raw = fopen(raw, "wb");
		if (!S.raw) {
			fprintf(stderr, "cannot write %s\n", raw);
			return 1;
		}
		setvbuf(S.raw, NULL, _IOFBF, 1 << 22);
	}
	struct bpf_map *map, *rb = NULL;
	bpf_object__for_each_map(map, obj)
	{
		if ((bpf_map__type(map) == MT_RINGBUF ||
		     bpf_map__type(map) == MT_STREAM) &&
		    !rb)
			rb = map;
	}
	poll_fn_t poll_fn = (poll_fn_t)dlsym(RTLD_DEFAULT,
					     "bpftime_syscall_server__poll_gpu_ringbuf_map");
	if (rb && bpf_map__type(rb) == MT_STREAM) {
		stream_poll = (stream_poll_t)dlsym(
			RTLD_DEFAULT, "bpftime_syscall_server__poll_gpu_stream");
		if (!stream_poll) {
			fprintf(stderr, "no bpftime_syscall_server__poll_gpu_stream\n");
			return 1;
		}
		stream_slot = 8 + bpf_map__value_size(rb);
		stream_timeout_ms = (int)(drain_us / 1000);
	}
	if (rb && !poll_fn) {
		fprintf(stderr, "no bpftime_syscall_server__poll_gpu_ringbuf_map (not under bpftime?)\n");
		return 1;
	}
	struct bpf_program *prog;
	bpf_object__for_each_program(prog, obj)
	{
		struct bpf_link *link = bpf_program__attach(prog);
		if (!link) {
			fprintf(stderr, "attach %s failed: %d\n",
				bpf_program__name(prog), -errno);
			return 1;
		}
		printf("attached %s (%s)\n", bpf_program__name(prog),
		       bpf_program__section_name(prog));
	}
	char path[4096];
	snprintf(path, sizeof path, "%s/rec.json", argv[2]);
	FILE *rj = fopen(path, "w");
	if (!rj) {
		fprintf(stderr, "cannot write %s\n", path);
		return 1;
	}
	fprintf(rj, "{\"object\": \"%s\", \"load_ms\": %.3f, \"drain_us\": %" PRIu64
		    ", \"threads\": %" PRIu64 ", \"rec_sz\": %" PRIu64 ", ",
		argv[1], load_ns / 1e6, drain_us, S.threads, S.sz);
	if (rb)
		fprintf(rj, "\"map\": {\"name\": \"%s\", \"value_size\": %u, \"max_entries\": %u}, ",
			bpf_map__name(rb), bpf_map__value_size(rb),
			bpf_map__max_entries(rb));
	mem_fields(rj, "ready");
	printf("ready\n");
	uint64_t cpu0 = now_ns(CLOCK_THREAD_CPUTIME_ID), wall0 = now_ns(CLOCK_MONOTONIC);
	int rbfd = rb ? bpf_map__fd(rb) : -1;
	int poll_err = 0;
	while (!exiting) {
		if (drain_us && rb) {
			/* a stream's poll waits for the producer's wake-up */
			if (!stream_poll)
				usleep(drain_us);
			if (do_poll(poll_fn, rbfd) < 0 && errno != EINTR)
				poll_err++;
		} else {
			sleep(1);
		}
	}
	uint64_t cpu1 = now_ns(CLOCK_THREAD_CPUTIME_ID), wall1 = now_ns(CLOCK_MONOTONIC);
	uint64_t run_polls = P.polls, run_records = S.records;
	/* the final drain */
	uint64_t f0 = now_ns(CLOCK_MONOTONIC), fc0 = cpu1;
	uint64_t final_polls = 0, final_records0 = S.records;
	int last = -1;
	stream_timeout_ms = 0;
	if (rb) {
		while (final_polls < 1000) {
			last = do_poll(poll_fn, rbfd);
			final_polls++;
			if (last <= 0)
				break;
		}
	}
	/* a stream's status words (after the final drain) */
	if (rb && stream_poll) {
		uint32_t vs = bpf_map__value_size(rb);
		uint8_t *buf = calloc(1, vs < 8 ? 8 : vs);
		fprintf(rj, "\"stream\": {\"batches\": %" PRIu64 ", \"late\": %" PRIu64
			    "}, \"status\": {", stream_batches, stream_late);
		for (uint32_t w = 0; w < NUM_STATUS && buf; w++) {
			uint32_t key = STATUS_KEY_BASE + w;
			uint64_t v = ~0ull;
			if (bpf_map_lookup_elem(rbfd, &key, buf) == 0)
				memcpy(&v, buf, 8);
			fprintf(rj, "%s\"%s\": %" PRIu64, w ? ", " : "",
				STATUS_NAMES[w], v);
		}
		/* wait-when-full mode: the overflow's 16 status words
		 * (gpu_recwait_layout.h OS_*; absent: all ~0) */
		fprintf(rj, "}, \"wait\": [");
		for (uint32_t w = 0; w < 16 && buf; w++) {
			uint32_t key = STATUS_KEY_BASE + 0x100 + w;
			uint64_t v = ~0ull;
			if (bpf_map_lookup_elem(rbfd, &key, buf) == 0)
				memcpy(&v, buf, 8);
			fprintf(rj, "%s%" PRIu64, w ? ", " : "", v);
		}
		fprintf(rj, "], ");
		free(buf);
	}
	uint64_t f1 = now_ns(CLOCK_MONOTONIC), fc1 = now_ns(CLOCK_THREAD_CPUTIME_ID);
	if (S.raw)
		fclose(S.raw);
	/* poll time percentiles over the in-run polls */
	uint64_t n = run_polls < P.cap ? run_polls : P.cap;
	uint32_t med = 0, p99 = 0;
	if (n) {
		qsort(P.ns, n, sizeof *P.ns, cmp_u32);
		med = P.ns[n / 2];
		p99 = P.ns[(n * 99) / 100];
	}
	uint64_t tids_seen = 0, max_cnt = 0;
	for (uint64_t t = 0; t < S.threads; t++) {
		tids_seen += S.seen[t];
		if (S.cnt[t] > max_cnt)
			max_cnt = S.cnt[t];
	}
	fprintf(rj,
		"\"run\": {\"wall_s\": %.3f, \"cpu_s\": %.6f, \"polls\": %" PRIu64
		", \"records\": %" PRIu64 ", \"poll_errors\": %d, \"poll_ns_median\": %u, \"poll_ns_p99\": %u}, ",
		(wall1 - wall0) / 1e9, (cpu1 - cpu0) / 1e9, run_polls, run_records,
		poll_err, med, p99);
	fprintf(rj,
		"\"final\": {\"polls\": %" PRIu64 ", \"last_return\": %d, \"records\": %" PRIu64
		", \"ms\": %.3f, \"cpu_ms\": %.3f}, ",
		final_polls, last, S.records - final_records0, (f1 - f0) / 1e6,
		(fc1 - fc0) / 1e6);
	fprintf(rj,
		"\"polls\": {\"all\": %" PRIu64 ", \"with_records\": %" PRIu64
		", \"max_records\": %" PRIu64 ", \"max_rings\": %" PRIu64
		", \"ns_sum\": %" PRIu64 ", \"ns_max\": %" PRIu64 "}, ",
		P.polls, P.with_records, P.max_records, P.max_rings, P.ns_sum, P.ns_max);
	fprintf(rj,
		"\"records\": %" PRIu64 ", \"bytes\": %" PRIu64 ", \"tids_seen\": %" PRIu64
		", \"max_per_tid\": %" PRIu64 ", ",
		S.records, S.bytes, tids_seen, max_cnt);
	fprintf(rj,
		"\"checks\": {\"bad_tid\": %" PRIu64 ", \"bad_size\": %" PRIu64
		", \"w1_zero\": %" PRIu64 ", \"w1_order\": %" PRIu64 ", \"w1_dup\": %" PRIu64
		", \"poll_order\": %" PRIu64 ", \"seq_dup\": %" PRIu64 ", \"seq_order\": %" PRIu64
		", \"seq_gaps\": %" PRIu64 ", \"seq_none\": %" PRIu64 ", \"bad_check\": %" PRIu64
		", \"not_first\": %" PRIu64 "}, ",
		S.bad_tid, S.bad_size, S.w1_zero, S.w1_order, S.w1_dup, S.poll_order,
		S.seq_dup, S.seq_order, S.seq_gaps, S.seq_none, S.bad_check, S.not_first);
	fprintf(rj, "\"per_sm\": [");
	for (int i = 0; i < 16; i++)
		fprintf(rj, "%s%" PRIu64, i ? ", " : "", S.sm[i]);
	fprintf(rj, "], \"per_kernel\": [");
	for (int i = 0; i < 8; i++)
		fprintf(rj, "%s%" PRIu64, i ? ", " : "", S.kern[i]);
	fprintf(rj, "], \"slots_used\": ");
	uint64_t used = 0, maxslot = 0;
	for (int i = 0; i < 16; i++)
		for (int j = 0; j < 64; j++) {
			used += S.slot[i][j] != 0;
			if (S.slot[i][j] > maxslot)
				maxslot = S.slot[i][j];
		}
	fprintf(rj, "%" PRIu64 ", \"max_per_slot\": %" PRIu64 ", ", used, maxslot);
	mem_fields(rj, "exit");
	/* per-tid counts for the analysis (only threads that delivered) */
	snprintf(path, sizeof path, "%s/per_tid.bin", argv[2]);
	FILE *pt = fopen(path, "wb");
	if (pt) {
		fwrite(S.cnt, sizeof *S.cnt, S.threads, pt);
		fclose(pt);
	}
	fprintf(rj, "\"done\": 1}\n");
	fclose(rj);
	printf("records %" PRIu64 " (final drain %" PRIu64 " in %.1f ms, last poll returned %d), polls %" PRIu64 "\n",
	       S.records, S.records - final_records0, (f1 - f0) / 1e6, last, P.polls);
	/* the other maps, as pt_loader */
	snprintf(path, sizeof path, "%s/maps.json", argv[2]);
	FILE *mj = fopen(path, "w");
	if (!mj)
		return 1;
	fprintf(mj, "{\"object\": \"%s\", \"maps\": [", argv[1]);
	int first = 1;
	bpf_object__for_each_map(map, obj)
	{
		int type = bpf_map__type(map);
		if (type == MT_RINGBUF || type == MT_STREAM)
			continue;
		uint32_t vs = bpf_map__value_size(map);
		uint32_t nent = bpf_map__max_entries(map);
		uint64_t per = vs;
		if (type == 1502 || type == 1512)
			per = (uint64_t)vs * S.threads;
		int fd = bpf_map__fd(map);
		char *buf = calloc(1, per);
		long double sum = 0;
		uint64_t failed = 0;
		snprintf(path, sizeof path, "%s/%s.bin", argv[2], bpf_map__name(map));
		FILE *f = fopen(path, "wb");
		for (uint32_t k = 0; k < nent && f && buf; k++) {
			memset(buf, 0, per);
			if (bpf_map_lookup_elem(fd, &k, buf))
				failed++;
			fwrite(buf, 1, per, f);
			for (uint64_t i = 0; i + 8 <= per; i += 8) {
				uint64_t w;
				memcpy(&w, buf + i, 8);
				sum += w;
			}
		}
		if (f)
			fclose(f);
		free(buf);
		fprintf(mj, "%s{\"name\": \"%s\", \"type\": %d, \"value_size\": %u, \"max_entries\": %u, \"bytes_per_key\": %" PRIu64
			    ", \"lookup_failures\": %" PRIu64 ", \"sum\": %.0Lf}",
			first ? "" : ", ", bpf_map__name(map), type, vs, nent, per, failed, sum);
		first = 0;
	}
	fprintf(mj, "]}\n");
	fclose(mj);
	printf("done\n");
	return 0;
}
