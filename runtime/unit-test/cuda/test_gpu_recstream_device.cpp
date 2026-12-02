// GPU tests of the record stream's functions (1534, stage one; results
// gpu/rec-design-20261129, STAGE1.md, build step B2): the writer
// (attach/nv_attach_impl/recstream/recstream.cu, the test modules of
// recstream_test_ptx.h) against a zeroed block in a standalone kernel, with
// no reader: every attempt counted once, every reservation below CAP one
// committed, whole, unique record, nothing written anywhere else.
//
// Every configuration runs in its own process (this binary, exec'd with a
// hidden tag) under a total deadline, as the device hash map's GPU tests do:
// a hung kernel cannot be stopped from inside a process, and the CUDA state
// of one run must not reach the next. The child exits 0 when the
// configuration met what it expects (no violation; for a control, at least
// one). Skipped without a GPU.
#include "catch2/catch_test_macros.hpp"
#include "cuda.h"
#include "recstream_test_ptx.h"
#include "trampoline/gpu_recstream_layout.h"
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <set>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace bpftime_recstream;

namespace
{
typedef uint64_t u64;
typedef uint32_t u32;

#define CK(x)                                                                  \
	do {                                                                   \
		CUresult e_ = (x);                                             \
		if (e_ != CUDA_SUCCESS) {                                      \
			const char *s_ = nullptr;                              \
			cuGetErrorName(e_, &s_);                               \
			printf("CUDA error %s at line %d\n", s_ ? s_ : "?",    \
			       __LINE__);                                      \
			fflush(stdout);                                        \
			_exit(90);                                             \
		}                                                              \
	} while (0)

bool primary_context()
{
	if (cuInit(0) != CUDA_SUCCESS)
		return false;
	int count = 0;
	if (cuDeviceGetCount(&count) != CUDA_SUCCESS || count == 0)
		return false;
	CUdevice device;
	CUcontext primary;
	if (cuDeviceGet(&device, 0) != CUDA_SUCCESS ||
	    cuDevicePrimaryCtxRetain(&primary, device) != CUDA_SUCCESS)
		return false;
	return cuCtxSetCurrent(primary) == CUDA_SUCCESS;
}

CUmodule load_module(const char *ptx)
{
	CUmodule m;
	char log[16384] = {};
	CUjit_option opts[] = { CU_JIT_ERROR_LOG_BUFFER,
				CU_JIT_ERROR_LOG_BUFFER_SIZE_BYTES };
	void *vals[] = { log, (void *)(uintptr_t)sizeof(log) };
	const CUresult r = cuModuleLoadDataEx(&m, ptx, 2, opts, vals);
	if (r != CUDA_SUCCESS) {
		printf("module load failed (%d): %s\n", (int)r, log);
		fflush(stdout);
		_exit(91);
	}
	return m;
}

struct dev_mem {
	CUdeviceptr p = 0;
	size_t size = 0;
	explicit dev_mem(size_t n) : size(n)
	{
		CK(cuMemAlloc(&p, n));
		CK(cuMemsetD8(p, 0, n));
	}
	~dev_mem()
	{
		cuMemFree(p);
	}
	template <class T> std::vector<T> read() const
	{
		std::vector<T> v(size / sizeof(T));
		CK(cuMemcpyDtoH(v.data(), p, v.size() * sizeof(T)));
		return v;
	}
};

void launch(CUfunction f, u32 grid, u32 block, void **args)
{
	CK(cuLaunchKernel(f, grid, 1, 1, block, 1, 1, 0, nullptr, args,
			  nullptr));
	CK(cuCtxSynchronize());
}

// as recstream_harness.cu
struct wparams {
	u64 block, geom, hctl, outcomes;
	u32 n_threads, per_thread;
};
enum : u32 { OC_NONE = 0, OC_OK = 1, OC_ENOSPC = 2, OC_EAGAIN = 3, OC_OTHER = 4 };
enum : u32 { H_OK = 0, H_ENOSPC, H_EAGAIN, H_OTHER, H_N };
u64 record_word(u32 t, u32 k, u32 j)
{
	return ((u64)t << 32 | k) * 0x9e3779b97f4a7c15ull +
	       j * 0x632be59bd9b4e019ull + 1;
}

struct wconfig {
	const char *name;
	const char *ptx;
	u64 cap, s;
	u32 rec_words, threads, per_thread;
	u64 preset; // the reservation word before the launch
	bool control; // must show a violation
};

const wconfig WCONFIGS[] = {
	// overshoot and the FULL row: 16,384 attempts on 1,000 slots
	{ "w-over", RECSTREAM_TEST_PTX_BASE, 1000, 16, 2, 4096, 4, 0, false },
	// everything fits
	{ "w-fit", RECSTREAM_TEST_PTX_BASE, 32768, 56, 7, 256, 64, 0, false },
	// exactly CAP attempts
	{ "w-exact", RECSTREAM_TEST_PTX_BASE, 16384, 8, 1, 256, 64, 0, false },
	// buffer 1, lap 5, ten slots reserved before
	{ "w-buf1", RECSTREAM_TEST_PTX_BASE, 4096, 32, 4, 1024, 8,
	  make_word(10, 5, false, 1), false },
	// a closed word: every attempt EAGAIN, counted by the word or CLOSED
	{ "w-closed", RECSTREAM_TEST_PTX_BASE, 4096, 16, 2, 1024, 4,
	  make_word(3, 7, true, 0), false },
	// 1,024-B records
	{ "w-wide", RECSTREAM_TEST_PTX_BASE, 2048, 1024, 128, 512, 2, 0, false },
	// records shorter than S: the rest of the payload stays 0
	{ "w-short", RECSTREAM_TEST_PTX_BASE, 2048, 64, 3, 256, 4, 0, false },
	// no hint (every attempt reaches W2): the word counts every refusal
	{ "w-over-nohint", RECSTREAM_TEST_PTX_NOHINT, 1000, 16, 2, 4096, 4, 0,
	  false },
	{ "w-closed-nohint", RECSTREAM_TEST_PTX_NOHINT, 4096, 16, 2, 1024, 4,
	  make_word(3, 7, true, 1), false },
	// controls: a plain reservation (load, then store), F1 uncounted
	{ "ctl1", RECSTREAM_TEST_PTX_FAULT1, 1000, 16, 2, 4096, 4, 0, true },
	{ "ctl2", RECSTREAM_TEST_PTX_FAULT2, 1000, 16, 2, 4096, 4, 0, true },
};

const wconfig *find_wconfig(const std::string &name)
{
	for (const auto &c : WCONFIGS)
		if (name == c.name)
			return &c;
	return nullptr;
}

struct violations {
	u64 total = 0;
	void add(const char *what, u64 n = 1)
	{
		if (n == 0)
			return;
		if (total < 50)
			printf("  violation: %s (%llu)\n", what,
			       (unsigned long long)n);
		total += n;
	}
};

int run_writers(const wconfig &c)
{
	if (!primary_context()) {
		printf("no GPU\n");
		return 92;
	}
	CUmodule m = load_module(c.ptx);
	CUfunction f;
	CK(cuModuleGetFunction(&f, m, "recstream_k_writers"));
	const u64 slot = slot_bytes(c.s);
	dev_mem block(device_bytes(c.cap, c.s));
	CK(cuMemcpyHtoD(block.p + WORD_OFF, &c.preset, 8));
	const u64 attempts = (u64)c.threads * c.per_thread;
	dev_mem hctl(8 * H_N), outcomes(attempts);
	wparams p{ (u64)block.p, make_geom(c.cap, c.s / 8, c.rec_words),
		   (u64)hctl.p, (u64)outcomes.p, c.threads, c.per_thread };
	void *args[] = { &p };
	launch(f, (c.threads + 255) / 256, 256, args);

	const std::vector<u64> b = block.read<u64>();
	const std::vector<u64> h = hctl.read<u64>();
	const std::vector<unsigned char> oc = outcomes.read<unsigned char>();
	violations v;
	const u64 w0 = c.preset, w = b[WORD_OFF / 8];
	u64 rows[NUM_CTR_ROWS] = {};
	for (u32 r = 0; r < NUM_CTR_ROWS; r++)
		for (u32 sh = 0; sh < CTR_SHARDS; sh++)
			rows[r] += b[counter_offset(r, sh) / 8];
	const u64 adds = count_of(w) - count_of(w0);
	// the outcomes, counted twice
	u64 n[H_N + 1] = {};
	for (u64 a = 0; a < attempts; a++)
		n[oc[a] <= OC_OTHER ? oc[a] : 0]++;
	v.add("an attempt without an outcome", n[OC_NONE]);
	for (u32 i = 0; i < H_N; i++)
		v.add("outcome counts differ", h[i] != n[i + 1]);
	const u64 ok = n[OC_OK], nospc = n[OC_ENOSPC], again = n[OC_EAGAIN];
	v.add("other returns", n[OC_OTHER]);
	// every attempt performed exactly one count
	v.add("attempts != word adds + FULL + CLOSED",
	      adds + rows[CTR_FULL] + rows[CTR_CLOSED] != attempts);
	for (u32 r = CTR_SIZE; r < NUM_CTR_ROWS; r++)
		v.add("a refusal row the writer never counts", rows[r]);
	if (c.ptx == RECSTREAM_TEST_PTX_NOHINT)
		v.add("a hint row counted without a hint",
		      rows[CTR_FULL] + rows[CTR_CLOSED]);
	v.add("the writers changed the reader's bits",
	      (w & W_LOW_MASK) != (w0 & W_LOW_MASK));
	const u64 c0 = count_of(w0);
	u64 first = c0, last = c0; // committed slots [first, last)
	if (is_closed(w0)) {
		v.add("open returns on a closed word", ok + nospc);
		v.add("a closed word counted FULL", rows[CTR_FULL]);
	} else {
		const u64 top = count_of(w) < c.cap ? count_of(w) : c.cap;
		last = top > c0 ? top : c0;
		v.add("OK returns != reservations below CAP", ok != last - first);
		v.add("ENOSPC returns != the rest", nospc != attempts - ok);
		v.add("EAGAIN on an open word", again);
		// the word's refusals are its adds at or above CAP
		v.add("ENOSPC != FULL + overshoot",
		      nospc != rows[CTR_FULL] + (adds - ok));
	}
	// the committed slots: whole, unique, the writers' OK attempts
	const u32 buf = (u32)buf_of(w0);
	const u64 lap = lap_of(w0);
	std::vector<char> seen(attempts, 0);
	std::vector<char> live(2 * c.cap, 0);
	for (u64 i = first; i < last; i++) {
		live[buf * c.cap + i] = 1;
		const u64 *s = &b[slot_offset(c.cap, c.s, buf, i) / 8];
		if (s[0] != make_commit(lap, c.rec_words, i)) {
			v.add("a commit word is not this lap's for this slot");
			continue;
		}
		const u64 t = s[1] >> 32, k = s[1] & 0xffffffffull;
		if (t >= c.threads || k >= c.per_thread) {
			v.add("a record of no attempt");
			continue;
		}
		const u64 a = t * c.per_thread + k;
		if (oc[a] != OC_OK)
			v.add("a record whose attempt was not OK");
		if (seen[a]++)
			v.add("a record delivered twice");
		for (u32 j = 1; j < c.rec_words; j++)
			if (s[1 + j] != record_word((u32)t, (u32)k, j)) {
				v.add("a torn record");
				break;
			}
		for (u64 j = c.rec_words; j < c.s / 8; j++)
			if (s[1 + j] != 0) {
				v.add("payload written past the record");
				break;
			}
	}
	u64 ok_without_record = 0;
	for (u64 a = 0; a < attempts; a++)
		if (oc[a] == OC_OK && !seen[a])
			ok_without_record++;
	v.add("an OK attempt without its record", ok_without_record);
	// nothing written anywhere else
	u64 stray = 0;
	for (u32 bb = 0; bb < 2; bb++)
		for (u64 i = 0; i < c.cap; i++) {
			if (live[bb * c.cap + i])
				continue;
			const u64 *s = &b[slot_offset(c.cap, c.s, bb, i) / 8];
			for (u64 j = 0; j < slot / 8; j++)
				stray += s[j] != 0;
		}
	v.add("a slot written that no reservation holds", stray);
	u64 other = 0;
	for (u64 o = 0; o < CTR_OFF / 8; o++)
		if (o != WORD_OFF / 8)
			other += b[o] != 0;
	v.add("header, word line or reader state written", other);
	printf("%s: attempts %llu ok %llu enospc %llu eagain %llu word %#llx "
	       "FULL %llu CLOSED %llu violations %llu\n",
	       c.name, (unsigned long long)attempts, (unsigned long long)ok,
	       (unsigned long long)nospc, (unsigned long long)again,
	       (unsigned long long)w, (unsigned long long)rows[CTR_FULL],
	       (unsigned long long)rows[CTR_CLOSED],
	       (unsigned long long)v.total);
	cuModuleUnload(m);
	if (c.control)
		return v.total > 0 ? 0 : 1;
	return v.total == 0 ? 0 : 1;
}

// __bpftime_recstream_count, the defensive returns, the fingerprint
int run_misc()
{
	if (!primary_context()) {
		printf("no GPU\n");
		return 92;
	}
	CUmodule m = load_module(RECSTREAM_TEST_PTX_BASE);
	CUfunction fc, fe, ff;
	CK(cuModuleGetFunction(&fc, m, "recstream_k_count"));
	CK(cuModuleGetFunction(&fe, m, "recstream_k_emit"));
	CK(cuModuleGetFunction(&ff, m, "recstream_k_fp"));
	violations v;
	dev_mem block(device_bytes(1, 16));
	dev_mem out(8 * 4096);
	const std::pair<u64, int64_t> counted[] = {
		{ CTR_SIZE, RET_E2BIG },
		{ CTR_ALIGN, RET_EFAULT },
		{ CTR_NORING, RET_ENOBUFS },
		{ CTR_UNROUTED, RET_EOPNOTSUPP },
	};
	u64 expect[NUM_CTR_ROWS] = {};
	auto rows_now = [&]() {
		std::vector<u64> r(NUM_CTR_ROWS, 0);
		const auto b = block.read<u64>();
		for (u32 row = 0; row < NUM_CTR_ROWS; row++)
			for (u32 sh = 0; sh < CTR_SHARDS; sh++)
				r[row] += b[counter_offset(row, sh) / 8];
		return r;
	};
	auto run_count = [&](u64 base, u64 row, u32 nthreads, int64_t ret) {
		u64 bp = base;
		void *args[] = { &bp, &row, &nthreads, &out.p };
		launch(fc, (nthreads + 255) / 256, 256, args);
		const auto o = out.read<u64>();
		for (u32 t = 0; t < nthreads; t++)
			if ((int64_t)o[t] != ret) {
				v.add("count returned the wrong errno");
				break;
			}
	};
	for (const auto &[row, ret] : counted) {
		const u32 nthreads = 1000 + (u32)row * 7;
		run_count(block.p, row, nthreads, ret);
		expect[row] += nthreads;
	}
	// rows the patch-time refusals never use: -EINVAL, nothing counted
	for (u64 row : { u64(CTR_FULL), u64(CTR_CLOSED), u64(6), u64(7), u64(100) })
		run_count(block.p, row, 300, -22);
	// no block: the row's errno, nothing counted
	run_count(0, CTR_SIZE, 300, RET_E2BIG);
	auto r = rows_now();
	for (u32 row = 0; row < NUM_CTR_ROWS; row++)
		v.add("a counter row differs from its calls", r[row] != expect[row]);
	// emit: no block, then one record into a one-slot buffer, then FULL
	u64 geom = make_geom(1, 2, 2);
	u64 zero = 0;
	void *a0[] = { &zero, &geom, &out.p };
	launch(fe, 1, 1, a0);
	v.add("emit without a block", (int64_t)out.read<u64>()[0] != RET_EOPNOTSUPP);
	void *a1[] = { &block.p, &geom, &out.p };
	launch(fe, 1, 1, a1);
	v.add("first emit", (int64_t)out.read<u64>()[0] != RET_OK);
	launch(fe, 1, 1, a1);
	v.add("second emit", (int64_t)out.read<u64>()[0] != RET_ENOSPC);
	const auto b = block.read<u64>();
	const u64 *s = &b[slot_offset(1, 16, 0, 0) / 8];
	v.add("the one record", s[0] != make_commit(0, 2, 0) || s[1] != 7 ||
					s[2] != 8);
	v.add("the word", b[WORD_OFF / 8] != make_word(1, 0, false, 0));
	r = rows_now();
	v.add("FULL after the second emit", r[CTR_FULL] != 1);
	// the layout this text was built with
	void *a2[] = { &out.p };
	launch(ff, 1, 1, a2);
	v.add("layout fingerprint", out.read<u64>()[0] != RECSTREAM_LAYOUT_FP);
	printf("misc: violations %llu\n", (unsigned long long)v.total);
	cuModuleUnload(m);
	return v.total == 0 ? 0 : 1;
}

// ------------------------------------------------- children
const char *CHILD_ENV = "BPFTIME_RECSTREAM_GPU_CHILD";

struct child_result {
	int status; // exit status; -1 killed at the deadline
	std::string output;
};

child_result run_child(const std::string &what, std::chrono::seconds deadline)
{
	int out[2];
	REQUIRE(pipe(out) == 0);
	const pid_t pid = fork();
	REQUIRE(pid >= 0);
	if (pid == 0) {
		dup2(out[1], STDOUT_FILENO);
		close(out[0]);
		close(out[1]);
		setenv(CHILD_ENV, what.c_str(), 1);
		setenv("SPDLOG_LEVEL", "off", 1);
		execl("/proc/self/exe", "bpftime_runtime_tests",
		      "[.recstream-gpu-child]", "-o", "/dev/null", nullptr);
		_exit(127);
	}
	close(out[1]);
	child_result r{ -1, "" };
	const auto end = std::chrono::steady_clock::now() + deadline;
	char buf[4096];
	for (;;) {
		const auto left =
			std::chrono::duration_cast<std::chrono::milliseconds>(
				end - std::chrono::steady_clock::now());
		if (left.count() <= 0)
			break;
		struct pollfd pfd = { out[0], POLLIN, 0 };
		if (poll(&pfd, 1, (int)std::min<long>(left.count(), 1000)) > 0) {
			const ssize_t n = read(out[0], buf, sizeof(buf));
			if (n <= 0)
				break; // EOF: the child is done
			r.output.append(buf, (size_t)n);
		}
	}
	int st = 0;
	if (waitpid(pid, &st, WNOHANG) != pid) {
		const auto grace = std::chrono::steady_clock::now() +
				   std::chrono::milliseconds(200);
		while (waitpid(pid, &st, WNOHANG) != pid) {
			if (std::chrono::steady_clock::now() > grace) {
				kill(pid, SIGKILL);
				waitpid(pid, &st, 0);
				close(out[0]);
				return r; // killed
			}
			usleep(5000);
		}
	}
	close(out[0]);
	r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -2;
	return r;
}

bool have_gpu()
{
	int count = 0;
	return cuInit(0) == CUDA_SUCCESS &&
	       cuDeviceGetCount(&count) == CUDA_SUCCESS && count > 0;
}

void check_child(const char *what, std::chrono::seconds deadline)
{
	const child_result r = run_child(what, deadline);
	INFO("child " << what << " status " << r.status << "\n" << r.output);
	CHECK(r.status == 0);
}
} // namespace

// The child: runs the configuration named in its environment.
TEST_CASE("Record stream GPU child", "[.recstream-gpu-child]")
{
	const char *what = getenv(CHILD_ENV);
	if (what == nullptr)
		return;
	const std::string w = what;
	int rc;
	if (w == "misc")
		rc = run_misc();
	else if (const wconfig *c = find_wconfig(w))
		rc = run_writers(*c);
	else {
		printf("unknown configuration %s\n", what);
		rc = 99;
	}
	fflush(stdout);
	_exit(rc);
}

TEST_CASE("Record stream writers on the GPU: every attempt counted once, "
	  "every reservation one whole record",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what :
	     { "w-over", "w-fit", "w-exact", "w-buf1", "w-closed", "w-wide",
	       "w-short", "w-over-nohint", "w-closed-nohint" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(60));
		}
	}
}

TEST_CASE("Record stream writers on the GPU: the controls fail their checks",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what : { "ctl1", "ctl2" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(60));
		}
	}
}

TEST_CASE("Record stream count, defensive returns and fingerprint on the GPU",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("misc", std::chrono::seconds(60));
}
