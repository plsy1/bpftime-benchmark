// rc_reader.c (RULES-rcost.md, L4, 2026-12-01): LD_PRELOAD shim that runs the
// record-stream design's reader inside the application, as the agent's delivery
// thread would (SPEC 4.1-4.2), with no bpftime change. Pattern of step 0's
// e3 copier: wait for the application's primary context (never cuInit), retain it,
// relaxed capture mode on this thread, a non-blocking stream, never a synchronize;
// wait by cuStreamQuery every 50 us.
//
// RC_MODE   idle   every period: switch kernel + a one-block scan over nothing
//                  committed, query; no CPU copy (a pass with nothing to move)
//           refill every period: the refill kernel only (the writers' stand-in;
//                  the control arm of full)
//           full   every period: refill, switch, scan over RC_E slots, query, then
//                  the agent's CPU work: walk the tags, copy taken records into a
//                  queue in plain host memory (dense frames)
// RC_E          records per pass (default 32768, the design's default floor)
// RC_PERIOD_US  pass period (default 2000); a pass never starts before the last
//               one ended (absolute schedule, skipped periods counted)
// RC_KPTX       path of rc_reader_k.ptx
// RC_LOG        JSON written at exit ("{pid}" replaced)
#define _GNU_SOURCE
#include <cuda.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static struct {
	int mode; // 0 idle, 1 refill, 2 full
	uint32_t e;
	uint64_t period_ns;
	char kptx[1024], log[1024];
	int active;
} cfg;
static struct {
	int err_stage, err_code;
	uint64_t passes, skipped, records, bad_takes, cpu_copy_ns, pass_ns_sum, pass_ns_max, wait_polls;
	double t_start, t_end;
	uint64_t hist_ms[64]; // pass enqueue-to-done in ms buckets
} st;
static atomic_int g_stop;
static pthread_t g_thr;
static int g_started;

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec;
}
#define CK(stage, call) do { CUresult _r = (call); if (_r != CUDA_SUCCESS) { st.err_stage = (stage); st.err_code = (int)_r; return NULL; } } while (0)

static char *slurp(const char *p)
{
	FILE *f = fopen(p, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *b = malloc(n + 1);
	if (b && fread(b, 1, n, f) == (size_t)n)
		b[n] = 0;
	else {
		free(b);
		b = NULL;
	}
	fclose(f);
	return b;
}

static int wait_stream(CUstream s)
{
	for (;;) {
		CUresult r = cuStreamQuery(s);
		if (r == CUDA_SUCCESS)
			return 0;
		if (r != CUDA_ERROR_NOT_READY)
			return (int)r;
		st.wait_polls++;
		usleep(50);
		if (atomic_load(&g_stop) > 1)
			return -1;
	}
}

static void stop_all(void);
static void *reader_main(void *arg)
{
	(void)arg;
	CUdevice dev = 0;
	CUcontext ctx = NULL;
	for (;;) {
		if (atomic_load(&g_stop))
			return NULL;
		unsigned flags = 0;
		int on = 0;
		if (cuDeviceGet(&dev, 0) == CUDA_SUCCESS && cuDevicePrimaryCtxGetState(dev, &flags, &on) == CUDA_SUCCESS && on)
			break;
		usleep(2000);
	}
	CK(1, cuDevicePrimaryCtxRetain(&ctx, dev));
	CK(2, cuCtxSetCurrent(ctx));
	// registered after the application's CUDA init, so it runs before cudart's teardown
	atexit(stop_all);
	CUstreamCaptureMode m = CU_STREAM_CAPTURE_MODE_RELAXED;
	CK(3, cuThreadExchangeStreamCaptureMode(&m));
	CUstream s;
	CK(4, cuStreamCreate(&s, CU_STREAM_NON_BLOCKING));
	char *ptx = slurp(cfg.kptx);
	if (!ptx) {
		st.err_stage = 5;
		return NULL;
	}
	CUmodule mod;
	CK(6, cuModuleLoadData(&mod, ptx));
	CUfunction f_refill, f_switch, f_scan;
	CK(7, cuModuleGetFunction(&f_refill, mod, "rc_refill"));
	CK(7, cuModuleGetFunction(&f_switch, mod, "rc_switch"));
	CK(7, cuModuleGetFunction(&f_scan, mod, "rc_scan"));
	const uint32_t E = cfg.e;
	CUdeviceptr slots, word, ctr, out, done;
	CK(8, cuMemAlloc(&slots, (size_t)E * 24));
	CK(8, cuMemAlloc(&word, 128));
	CK(8, cuMemAlloc(&ctr, 16384));
	CK(8, cuMemAlloc(&out, 65 * 8));
	CK(8, cuMemAlloc(&done, 8));
	CK(9, cuMemsetD8Async(slots, 0, (size_t)E * 24, s));
	CK(9, cuMemsetD8Async(word, 0, 128, s));
	CK(9, cuMemsetD8Async(ctr, 0, 16384, s));
	CK(9, cuMemsetD8Async(done, 0, 8, s));
	void *stg_h;
	CK(10, cuMemAllocHost(&stg_h, (size_t)E * 24));
	CUdeviceptr stg_d;
	CK(10, cuMemHostGetDevicePointer(&stg_d, stg_h, 0));
	size_t qbytes = (size_t)E * 16 * 2;
	char *queue = malloc(qbytes);
	if (!queue) {
		st.err_stage = 11;
		return NULL;
	}
	memset(queue, 0, qbytes);
	if (wait_stream(s)) {
		st.err_stage = 12;
		return NULL;
	}
	st.t_start = now_ns() * 1e-9;
	uint64_t next = now_ns(), lap = 1, qpos = 0;
	const unsigned T = 256;
	while (!atomic_load(&g_stop)) {
		uint64_t t = now_ns();
		if (t < next) {
			uint64_t d = next - t;
			usleep(d / 1000 > 0 ? d / 1000 : 1);
			continue;
		}
		if (t > next + cfg.period_ns)
			st.skipped += (t - next) / cfg.period_ns;
		uint64_t t0 = now_ns();
		uint32_t n = cfg.mode == 2 ? E : (cfg.mode == 1 ? E : 0);
		unsigned blocks = n ? (n + T - 1) / T : 1;
		if (cfg.mode >= 1) {
			void *a[] = {&slots, &n, &lap};
			CK(20, cuLaunchKernel(f_refill, blocks, 1, 1, T, 1, 1, 0, s, a, NULL));
		}
		if (cfg.mode != 1) {
			uint64_t nw = (lap & 15) << 2;
			void *a1[] = {&word, &ctr, &out, &nw};
			CK(21, cuLaunchKernel(f_switch, 1, 1, 1, 96, 1, 1, 0, s, a1, NULL));
			void *a2[] = {&slots, &n, &lap, &stg_d, &done};
			CK(22, cuLaunchKernel(f_scan, blocks, 1, 1, T, 1, 1, 0, s, a2, NULL));
		}
		if (wait_stream(s))
			break;
		uint64_t t1 = now_ns();
		if (cfg.mode == 2) {
			const uint64_t *g = (const uint64_t *)stg_h;
			for (uint32_t i = 0; i < n; i++) {
				if (g[3 * i]) {
					if (qpos + 16 > qbytes)
						qpos = 0;
					memcpy(queue + qpos, &g[3 * i + 1], 16);
					qpos += 16;
					st.records++;
				} else {
					st.bad_takes++;
				}
			}
		}
		uint64_t t2 = now_ns();
		st.cpu_copy_ns += t2 - t1;
		uint64_t pn = t2 - t0;
		st.pass_ns_sum += pn;
		if (pn > st.pass_ns_max)
			st.pass_ns_max = pn;
		uint64_t b = pn / 1000000;
		st.hist_ms[b < 63 ? b : 63]++;
		st.passes++;
		lap++;
		next += cfg.period_ns;
		if (now_ns() > next)
			next = now_ns();
	}
	st.t_end = now_ns() * 1e-9;
	return NULL;
}

static void write_log(void)
{
	FILE *f = fopen(cfg.log, "w");
	if (!f)
		return;
	fprintf(f, "{\"mode\": %d, \"e\": %u, \"period_us\": %llu, \"err_stage\": %d, \"err_code\": %d, \"passes\": %llu, \"skipped\": %llu, "
		   "\"records\": %llu, \"untaken\": %llu, \"cpu_copy_ms\": %.3f, \"pass_ms_mean\": %.4f, \"pass_ms_max\": %.3f, \"wait_polls\": %llu, \"run_s\": %.3f, \"hist_ms\": [",
		cfg.mode, cfg.e, (unsigned long long)(cfg.period_ns / 1000), st.err_stage, st.err_code, (unsigned long long)st.passes,
		(unsigned long long)st.skipped, (unsigned long long)st.records, (unsigned long long)st.bad_takes, st.cpu_copy_ns / 1e6,
		st.passes ? st.pass_ns_sum / 1e6 / st.passes : 0.0, st.pass_ns_max / 1e6, (unsigned long long)st.wait_polls,
		st.t_end > 0 ? st.t_end - st.t_start : 0.0);
	for (int i = 0; i < 64; i++)
		fprintf(f, "%s%llu", i ? ", " : "", (unsigned long long)st.hist_ms[i]);
	fprintf(f, "]}\n");
	fclose(f);
}

static void stop_all(void)
{
	if (!cfg.active)
		return;
	cfg.active = 0;
	atomic_store(&g_stop, 1);
	if (g_started)
		pthread_join(g_thr, NULL);
	if (st.t_end == 0 && st.t_start > 0)
		st.t_end = now_ns() * 1e-9;
	write_log();
}

__attribute__((constructor)) static void rc_ctor(void)
{
	char exe[1024];
	ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (k <= 0)
		return;
	exe[k] = 0;
	if (!strstr(exe, "llama-bench"))
		return;
	const char *m = getenv("RC_MODE");
	cfg.mode = (m && !strcmp(m, "full")) ? 2 : (m && !strcmp(m, "refill")) ? 1 : 0;
	const char *e = getenv("RC_E");
	cfg.e = e ? (uint32_t)strtoul(e, NULL, 0) : 32768;
	const char *p = getenv("RC_PERIOD_US");
	cfg.period_ns = (p ? strtoull(p, NULL, 0) : 2000) * 1000ull;
	const char *kp = getenv("RC_KPTX");
	snprintf(cfg.kptx, sizeof(cfg.kptx), "%s", kp ? kp : "rc_reader_k.ptx");
	const char *lp = getenv("RC_LOG");
	if (!lp)
		lp = "/tmp/rc_reader.{pid}.json";
	const char *ph = strstr(lp, "{pid}");
	if (ph)
		snprintf(cfg.log, sizeof(cfg.log), "%.*s%d%s", (int)(ph - lp), lp, (int)getpid(), ph + 5);
	else
		snprintf(cfg.log, sizeof(cfg.log), "%s", lp);
	cfg.active = 1;
	if (pthread_create(&g_thr, NULL, reader_main, NULL) == 0)
		g_started = 1;
}

// fallback when the context never came up (no atexit registered)
__attribute__((destructor)) static void rc_dtor(void)
{
	stop_all();
}
