// GPU tests of the record stream's functions (1534, stage one; results
// gpu/rec-design-20261129, STAGE1.md). Build step B2: the writer
// (attach/nv_attach_impl/recstream/recstream.cu, the test modules of
// recstream_test_ptx.h) against a zeroed block in a standalone kernel, with
// no reader: every attempt counted once, every reservation below CAP one
// committed, whole, unique record, nothing written anywhere else. Build step
// B3: the reader kernels (recstream_reader.cu) driven by a CPU pass loop
// while writer kernels run, the agent's delivery in miniature.
//
// Every configuration runs in its own process (this binary, exec'd with a
// hidden tag) under a total deadline, as the device hash map's GPU tests do:
// a hung kernel cannot be stopped from inside a process, and the CUDA state
// of one run must not reach the next. The child exits 0 when the
// configuration met what it expects (no violation; for a control, at least
// one). Skipped without a GPU.
#include "catch2/catch_test_macros.hpp"
#include "cuda.h"
#include "recstream_ptx.h"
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
	u64 block, geom, hctl, outcomes, first;
	u32 n_threads, per_thread, sleep_ns, pad;
};
enum : u32 { OC_NONE = 0, OC_OK = 1, OC_ENOSPC = 2, OC_EAGAIN = 3, OC_OTHER = 4 };
enum : u32 { H_OK = 0, H_ENOSPC, H_EAGAIN, H_OTHER, H_N };
enum : u32 { H_THREADS = H_N, H_WORDS };
u64 record_word(u64 a, u32 j)
{
	return a * 0x9e3779b97f4a7c15ull + j * 0x632be59bd9b4e019ull + 1;
}
// the slot whose first writer the STALL build holds before W4
constexpr u64 STALL_SLOT = 7;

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
	dev_mem hctl(8 * H_WORDS), outcomes(attempts);
	wparams p{ (u64)block.p,
		   make_geom(c.cap, c.s / 8, c.rec_words),
		   (u64)hctl.p,
		   (u64)outcomes.p,
		   0,
		   c.threads,
		   c.per_thread,
		   0,
		   0 };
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
	v.add("threads that did not finish", h[H_THREADS] != c.threads);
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
		const u64 a = s[1];
		if (a >= attempts) {
			v.add("a record of no attempt");
			continue;
		}
		if (oc[a] != OC_OK)
			v.add("a record whose attempt was not OK");
		if (seen[a]++)
			v.add("a record delivered twice");
		for (u32 j = 1; j < c.rec_words; j++)
			if (s[1 + j] != record_word(a, j)) {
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

// ------------------------------------------------- the reader (step B3)
// A CPU pass loop standing in for the agent's delivery (step B5): one pass
// in flight on its own non-blocking stream (the highest priority), waits by
// stream query, the room rule of STAGE1 section 5 (QE = 2 CAP entries, a
// consumer that takes every entry after each pass, or none), late_ok
// whenever a buffer is pending, the exit passes. Checked after every pass
// from the staging header: the pass number, the take count against the
// agent's own (UNACCOUNTED), reserved = records copied + pending (ID3), no
// fault, no entry without room outside exit; at the end: every attempt in
// exactly one term (ID1), every OK attempt's record delivered once and
// whole, or pending at exit.
//
// The writers run in rounds: one short kernel per round and lane, thread t
// making one attempt round_ns * t / threads into it; a lane's next round
// starts when its last one is done, on the next of POOL streams. The driver
// maps streams onto a few hardware queues, and a kernel queued behind
// another in one queue waits for its end: with one long writer kernel the
// first pass waited for all of it in most runs (50-100 ms, every attempt
// made before the first seal), with a high-priority reader stream in 1 of
// 6. With rounds a pass waits at most for one round, and the rounds on other
// streams run beside it. A run counts the passes that ran beside a writer
// round (a round launched before the pass still running after it); with
// fewer than MIN_OVERLAPS it is inconclusive (exit 95; the parent runs it
// again).
//
// The STALL build's first writer of slot 7 of a chosen buffer leaves out W4;
// recstream_k_late_commit performs it when the test releases the writer
// (a writer stalled between W3 and W4; a kernel that never ends would hold
// every kernel queued behind it), after every writer kernel launched so far
// has ended. Per pass the test also follows the reader state the CPU will
// use: the open buffer, each buffer's lap and epoch, the epoch count, the
// COUNT left in the open word (the OPEN gauge).

struct rconfig {
	const char *name;
	const char *reader_ptx; // the reader module (shipped or a control)
	const char *writer_ptx; // the writers' module (shipped, NOHINT, STALL)
	u64 cap, s;
	u32 rec_words, threads, rounds, round_ns;
	u32 lanes; // writer rounds at once, each lane on its own streams
	bool consumer; // present: takes every entry after each pass
	// 0 none; 1 buffer 0's slot 7 W4 left out, done later; 2 never done;
	// 3 both buffers' slot 7 (buffer 0 pending, buffer 1 sealed at exit),
	// buffer 0's done between the exit passes, buffer 1's never
	int stall;
	u32 exit_after; // the exit after this many passes while rounds remain
			// (0: once every round is done); the rest then find the
			// word closed
	bool control;
	u32 scan_threads; // the scan's threads in one block (0: one per slot,
			  // blocks of 256)
};

constexpr u32 POOL = 4; // streams per writer lane
constexpr u64 MIN_OVERLAPS = 10;

// Rounds of 0.5-1 ms: a hundred or more passes, every buffer's LAP (4 bits)
// wraps in the free-running configurations.
const rconfig RCONFIGS[] = {
	{ "r-base", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_BASE, 1024, 16, 2,
	  1024, 96, 1000000, 1, true, 0, 0, false },
	// two lanes: more than CAP per pass, overshoot
	{ "r-two", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_BASE, 1024, 16, 2,
	  1024, 96, 500000, 2, true, 0, 0, false },
	// ... scanned by one block of 80 threads: strides, a partial warp
	{ "r-wide", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_BASE, 512, 1024,
	  128, 256, 64, 500000, 1, true, 0, 0, false, 80 },
	// no consumer: the queue fills, the shard is held (row H)
	{ "r-absent", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_BASE, 1024, 16,
	  2, 1024, 96, 500000, 1, false, 0, 0, false },
	// ... and writers without the hint: the word overshoots while held,
	// the CLAMP races their adds
	{ "r-absent-nohint", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_NOHINT,
	  1024, 16, 2, 1024, 96, 500000, 2, false, 0, 0, false },
	// the exit while rounds remain: refused at the hint (CLOSED row), or
	// without it counted by the closed word and harvested (row C)
	{ "r-exit-early", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_BASE, 1024,
	  16, 2, 1024, 96, 500000, 1, true, 0, 40, false },
	{ "r-exit-nohint", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_NOHINT,
	  1024, 16, 2, 1024, 96, 500000, 1, true, 0, 40, false },
	// slot 7's writer stalled between W3 and W4, released later
	{ "r-stall", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_STALL, 1024, 16,
	  2, 1024, 96, 500000, 1, true, 1, 0, false },
	// ... never released
	{ "r-never", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_STALL, 1024, 16,
	  2, 1024, 96, 500000, 1, true, 2, 0, false },
	// both buffers pending at exit (row C's rescans alternate), one of
	// them released between the exit passes
	{ "r-exit-pending", RECSTREAM_READER_PTX, RECSTREAM_TEST_PTX_STALL,
	  1024, 16, 2, 1024, 96, 500000, 1, true, 3, 0, false },
	// controls: no quiet test (a buffer offered again under a stalled
	// writer); the word's exchanges as a load and a store; the CLAMP as a
	// store
	{ "c-noquiet", RECSTREAM_READER_TEST_PTX_FAULT1,
	  RECSTREAM_TEST_PTX_STALL, 1024, 16, 2, 1024, 96, 500000, 1, true, 1, 0,
	  true },
	{ "c-plain-seal", RECSTREAM_READER_TEST_PTX_FAULT2,
	  RECSTREAM_TEST_PTX_BASE, 1024, 16, 2, 1024, 96, 500000, 2, true, 0, 0,
	  true },
	{ "c-plain-clamp", RECSTREAM_READER_TEST_PTX_FAULT3,
	  RECSTREAM_TEST_PTX_NOHINT, 1024, 16, 2, 1024, 96, 500000, 2, false, 0,
	  0, true },
};

const rconfig *find_rconfig(const std::string &name)
{
	for (const auto &c : RCONFIGS)
		if (name == c.name)
			return &c;
	return nullptr;
}

int run_reader(const rconfig &c)
{
	if (!primary_context()) {
		printf("no GPU\n");
		return 92;
	}
	CUmodule mr = load_module(c.reader_ptx), mw = load_module(c.writer_ptx);
	CUfunction f_switch, f_scan, f_writers, f_late;
	CK(cuModuleGetFunction(&f_switch, mr, "bpftime_rec_switch"));
	CK(cuModuleGetFunction(&f_scan, mr, "bpftime_rec_scan"));
	CK(cuModuleGetFunction(&f_writers, mw, "recstream_k_writers"));
	CK(cuModuleGetFunction(&f_late, mw, "recstream_k_late_commit"));
	// the layout the reader module was built with
	{
		CUdeviceptr fpp = 0;
		size_t fps = 0;
		u64 fp = 0;
		CK(cuModuleGetGlobal(&fpp, &fps, mr,
				     "bpftime_rec_reader_layout_fp"));
		CK(cuMemcpyDtoH(&fp, fpp, 8));
		if (fps != 8 || fp != RECSTREAM_LAYOUT_FP) {
			printf("reader module of another layout\n");
			return 96;
		}
	}
	const u64 cap = c.cap, s = c.s, qe = queue_entries(cap);
	dev_mem block(device_bytes(cap, s));
	// pinned staging; its device pointer must be its host pointer (C2)
	void *stg_host = nullptr;
	CK(cuMemAllocHost(&stg_host, staging_bytes(cap, s)));
	memset(stg_host, 0, staging_bytes(cap, s));
	CUdeviceptr stg_dev = 0;
	CK(cuMemHostGetDevicePointer(&stg_dev, stg_host, 0));
	if ((u64)stg_dev != (u64)(uintptr_t)stg_host) {
		printf("staging pointers differ\n");
		return 93;
	}
	const volatile u64 *stg = (const volatile u64 *)stg_host;
	auto H = [&](u32 w) { return stg[staging_header_offset(w) / 8]; };
	CUstream rstream;
	int least = 0, greatest = 0;
	CK(cuCtxGetStreamPriorityRange(&least, &greatest));
	CK(cuStreamCreateWithPriority(&rstream, CU_STREAM_NON_BLOCKING,
				      greatest));
	std::vector<CUstream> wstreams((size_t)c.lanes * POOL);
	for (auto &ws : wstreams)
		CK(cuStreamCreate(&ws, CU_STREAM_NON_BLOCKING));
	const u64 attempts = (u64)c.threads * c.rounds * c.lanes;
	dev_mem hctl(8 * H_WORDS), outcomes(attempts);
	// the stalls (STALL writers): the first writer of slot 7 of buffer 0
	// (stall 0) and, for stall 3, of buffer 1 (stall 1), in any lap
	for (u32 k = 0; k < (c.stall == 3 ? 2u : c.stall ? 1u : 0u); k++) {
		const u64 key = test_stall_key(k, STALL_SLOT);
		CK(cuMemcpyHtoD(block.p + header_offset(HDR_TEST_STALL +
							TEST_STALL_STRIDE * k),
				&key, 8));
	}
	// the writer rounds
	std::vector<u32> next_round(c.lanes, 0);
	std::vector<CUstream> last(c.lanes, nullptr);
	// stall k's W4, once every writer kernel launched so far has ended (a
	// lane's round starts only after its previous one ended), so the
	// stalled writer's stores are visible to the late kernel
	auto late_commit = [&](u32 k) {
		for (u32 l = 0; l < c.lanes; l++)
			if (last[l] != nullptr)
				CK(cuStreamSynchronize(last[l]));
		u64 bp = block.p;
		u32 kk = k;
		void *a[] = { &bp, &kk };
		CK(cuLaunchKernel(f_late, 1, 1, 1, 1, 1, 1, 0, wstreams[0], a,
				  nullptr));
		CK(cuStreamSynchronize(wstreams[0]));
	};
	auto lane_idle = [&](u32 k) {
		if (last[k] == nullptr)
			return true;
		const CUresult q = cuStreamQuery(last[k]);
		if (q == CUDA_ERROR_NOT_READY)
			return false;
		CK(q);
		return true;
	};
	auto launch_round = [&](u32 k) {
		const u32 r = next_round[k]++;
		CUstream ws = wstreams[(size_t)k * POOL + r % POOL];
		wparams p{ (u64)block.p,
			   make_geom(cap, s / 8, c.rec_words),
			   (u64)hctl.p,
			   (u64)outcomes.p,
			   ((u64)k * c.rounds + r) * c.threads,
			   c.threads,
			   1,
			   c.round_ns,
			   0 };
		void *args[] = { &p };
		CK(cuLaunchKernel(f_writers, (c.threads + 255) / 256, 1, 1, 256,
				  1, 1, 0, ws, args, nullptr));
		last[k] = ws;
	};
	auto rounds_left = [&]() {
		for (u32 k = 0; k < c.lanes; k++)
			if (next_round[k] < c.rounds)
				return true;
		return false;
	};
	auto writers_busy = [&]() {
		for (u32 k = 0; k < c.lanes; k++)
			if (!lane_idle(k))
				return true;
		return false;
	};
	auto threads_done = [&]() { return hctl.read<u64>()[H_THREADS]; };

	violations v;
	u64 pass = 0, prod = 0, cons = 0, copied = 0, drop_exit = 0,
	    reserve = 0, late = 0, late_exit = 0, overlaps = 0;
	// the reader state as the rows change it (STAGE1 section 4): the open
	// buffer, each buffer's lap and epoch, the epoch count
	u32 m_open = 0;
	u64 m_lap[2] = { 0, 0 }, m_ep[2] = { 0, 0 }, m_epoch = 0;
	const u32 scan_threads = c.scan_threads ? c.scan_threads : 256;
	const u32 scan_blocks =
		c.scan_threads ? 1 : (u32)((cap + 255) / 256);
	u64 rows_seen[ROW_C + 1] = {}, clamps = 0;
	std::vector<char> delivered(attempts, 0);
	const bool debug = getenv("RECSTREAM_DEBUG") != nullptr;
	// one pass: the switch kernel, the scan kernel when the flags ask for
	// one, a query until done, then the consume step; returns the records
	// taken. exit_keep: entries kept for the older pending buffer (row X)
	auto one_pass = [&](u32 flags, bool exiting, u64 exit_keep) -> u64 {
		pass++;
		u64 bp = block.p, sp = stg_dev, pa = pass, cp = cap, ss = s;
		u32 fl = flags;
		void *sa[] = { &bp, &sp, &pa, &fl, &cp, &ss };
		CK(cuLaunchKernel(f_switch, 1, 1, 1, 96, 1, 1, 0, rstream, sa,
				  nullptr));
		const bool scan = flags & (SW_GRANT | SW_LATE_OK | SW_FINAL);
		if (scan) {
			void *ca[] = { &bp, &sp, &pa, &cp, &ss };
			CK(cuLaunchKernel(f_scan, scan_blocks, 1, 1,
					  scan_threads, 1, 1, 0, rstream, ca,
					  nullptr));
		}
		CUresult q;
		while ((q = cuStreamQuery(rstream)) == CUDA_ERROR_NOT_READY)
			usleep(20);
		CK(q);
		const u64 info = H(SH_INFO);
		if (debug)
			printf("pass %llu row %u peek-count %llu flags %u\n",
			       (unsigned long long)pass, info_row(info),
			       (unsigned long long)count_of(H(SH_PEEK)), flags);
		v.add("a staging header of another pass", H(SH_PASS) != pass);
		const u32 row = info_row(info), kind = info_job_kind(info),
			  jb = info_job_buf(info);
		if (row <= ROW_C)
			rows_seen[row]++;
		else
			v.add("no row");
		clamps += (info & INFO_CLAMP_OK) != 0;
		// the open buffer, laps and epochs (row S offers O: its lap and
		// the epoch count go up, its epoch is the new count)
		if (row == ROW_S) {
			const u32 O = 1 - m_open;
			m_lap[O]++;
			m_ep[O] = ++m_epoch;
			m_open = O;
		}
		v.add("the open buffer", info_open(info) != m_open);
		v.add("the epoch count", H(SH_EPOCH) != m_epoch);
		if (kind != JOB_NONE) {
			v.add("the job's lap", H(SH_JOB_LAP) != m_lap[jb & 1]);
			v.add("the job's epoch", H(SH_JOB_EP) != m_ep[jb & 1]);
		}
		// the COUNT left open: rows H and B leave the word's (CAP after a
		// CLAMP), the others none
		if (row == ROW_H || row == ROW_B)
			v.add("the COUNT left open",
			      H(SH_LEFT) != ((info & INFO_CLAMP_OK) ?
						     cap :
						     count_of(H(SH_PEEK))));
		else
			v.add("a COUNT left by a row that leaves none",
			      H(SH_LEFT) != 0);
		// the hand-over's self-check (UNACCOUNTED_MAX)
		v.add("takes of earlier passes != records copied",
		      H(SH_TAKEN) != copied);
		u64 took = 0;
		if (scan && kind != JOB_NONE) {
			const u64 nj = H(jb ? SH_N1 : SH_N0);
			const u64 L = H(SH_JOB_LAP) & W_LAP_MASK;
			for (u64 i = 0; i < nj; i++) {
				const u64 tag = stg[staging_tag_offset(s, i) / 8];
				if (tag == 0)
					continue;
				took++;
				v.add("a tag of another lap or slot",
				      tag != make_commit(L, c.rec_words, i));
				const volatile u64 *pay =
					&stg[staging_payload_offset(s, i) / 8];
				const u64 a = pay[0];
				if (a >= attempts) {
					v.add("a record of no attempt");
					continue;
				}
				for (u32 j = 1; j < c.rec_words; j++)
					if (pay[j] != record_word(a, j)) {
						v.add("a torn record");
						break;
					}
				if (delivered[a]++)
					v.add("a record taken twice");
				// late takes before the exit (rows E, B), and
				// in the exit passes (row C)
				if (kind == JOB_RESCAN)
					(exiting ? late_exit : late)++;
				const u64 used = prod - cons;
				const u64 room =
					qe > used + exit_keep ? qe - used - exit_keep : 0;
				if (room == 0) {
					if (exiting)
						drop_exit++;
					else
						v.add("DROP_NO_ROOM");
				} else {
					prod++;
				}
			}
		}
		copied += took;
		u64 done_after[2] = { H(SH_DONE0), H(SH_DONE1) };
		if (scan && kind != JOB_NONE)
			done_after[jb & 1] += took;
		const u64 n_[2] = { H(SH_N0), H(SH_N1) };
		reserve = 0;
		for (u32 b = 0; b < 2; b++)
			if (info_state(info, b) == BS_RETIRED)
				reserve += n_[b] - done_after[b];
		v.add("reserved != copied + pending",
		      H(SH_RESERVED) != copied + reserve);
		for (u32 k = 0; k < 3; k++)
			v.add("a fault count", stg[staging_fault_offset(k) / 8]);
		if (c.consumer)
			cons = prod;
		return took;
	};
	// both reader kernels run once before the writers start: the stream
	// is empty (row E)
	one_pass(SW_GRANT, false, 0);
	v.add("the warm-up pass was not row E", rows_seen[ROW_E] != 1);
	const auto t0 = std::chrono::steady_clock::now();
	auto elapsed_s = [&]() {
		return std::chrono::duration<double>(
			       std::chrono::steady_clock::now() - t0)
			.count();
	};
	bool released = c.stall != 1;
	int after = 0;
	for (;;) {
		// stall 1: released once the shard was held for a while (row
		// B), or after 200 passes (a control without row B)
		if (!released && (rows_seen[ROW_B] >= 20 || pass >= 200)) {
			late_commit(0);
			released = true;
		}
		if (c.exit_after && pass >= c.exit_after)
			break;
		if (!rounds_left() && !writers_busy() && released && ++after > 3)
			break;
		for (u32 k = 0; k < c.lanes; k++)
			if (next_round[k] < c.rounds && lane_idle(k))
				launch_round(k);
		u32 flags = 0;
		if (qe - (prod - cons) >= reserve + cap)
			flags |= SW_GRANT;
		if (reserve > 0)
			flags |= SW_LATE_OK;
		one_pass(flags, false, 0);
		if (writers_busy())
			overlaps++;
		usleep(300);
		if (elapsed_s() > 40) {
			printf("timed out in the run: pass %llu B rows %llu\n",
			       (unsigned long long)pass,
			       (unsigned long long)rows_seen[ROW_B]);
			fflush(stdout);
			_exit(94);
		}
	}
	// exit (STAGE1 section 6): row X, whose records keep room for the
	// older pending buffer's; rescans until a round of them takes nothing
	// (two passes: with both buffers pending they alternate); the
	// counting pass (switch kernel only)
	const u64 rows_before_exit_x = rows_seen[ROW_X];
	one_pass(SW_FINAL | SW_LATE_OK, true, reserve);
	v.add("row X did not close at exit",
	      rows_seen[ROW_X] != rows_before_exit_x + 1);
	// stall 3: buffer 0's writer released between the exit passes
	if (c.stall == 3)
		late_commit(0);
	for (int k = 0, idle = 0; k < 50 && reserve > 0 && idle < 2; k++)
		idle = one_pass(SW_LATE_OK, true, 0) == 0 ? idle + 1 : 0;
	one_pass(0, true, 0);
	const u64 lost = reserve;
	v.add("the word is open after the exit", !info_closed(H(SH_INFO)));
	// the rounds the exit cut short find the word closed; one more
	// counting pass sees them
	for (u32 k = 0; k < c.lanes; k++)
		while (next_round[k] < c.rounds) {
			if (last[k] != nullptr)
				CK(cuStreamSynchronize(last[k]));
			launch_round(k);
		}
	for (auto &ws : wstreams)
		CK(cuStreamSynchronize(ws));
	one_pass(0, true, 0);
	v.add("a record taken after the exit", reserve != lost);
	v.add("attempts that did not finish", threads_done() != attempts);
	// every attempt in exactly one term (ID1)
	u64 rows[NUM_CTR_ROWS] = {};
	for (u32 r = 0; r < NUM_CTR_ROWS; r++)
		for (u32 g = 0; g < CTR_SM_GROUPS; g++)
			rows[r] += stg[staging_counter_offset(r, g) / 8];
	for (u32 r = CTR_SIZE; r < NUM_CTR_ROWS; r++)
		v.add("a refusal row the writer never counts", rows[r]);
	const u64 reserved = H(SH_RESERVED), over = H(SH_OVER),
		  closed_cur = H(SH_CLOSED_CUR);
	v.add("ID1: attempts != reserved + over + closed + FULL + CLOSED",
	      attempts != reserved + over + closed_cur + rows[CTR_FULL] +
				  rows[CTR_CLOSED]);
	v.add("ID3 at exit: reserved != enqueued + exit drops + pending",
	      reserved != prod + drop_exit + lost);
	const auto oc = outcomes.read<unsigned char>();
	u64 ok = 0, ok_lost = 0;
	for (u64 a = 0; a < attempts; a++) {
		if (oc[a] == OC_OK) {
			ok++;
			if (!delivered[a])
				ok_lost++;
		} else if (delivered[a]) {
			v.add("a record whose attempt was not OK");
		}
		if (oc[a] == OC_NONE || oc[a] == OC_OTHER)
			v.add("an attempt without an outcome or another return");
	}
	v.add("OK returns != reserved", ok != reserved);
	v.add("OK records not taken != pending at exit", ok_lost != lost);
	const bool nohint = c.writer_ptx == RECSTREAM_TEST_PTX_NOHINT;
	if (nohint)
		v.add("a hint row counted without a hint",
		      rows[CTR_FULL] + rows[CTR_CLOSED]);
	if (!c.control) {
		// a free-running stream seals each buffer 20 times or more:
		// LAP (4 bits) wraps
		if (c.consumer && !c.stall && !c.exit_after)
			v.add("fewer than 40 seals", H(SH_SEALS) < 40);
		v.add("no row S", rows_seen[ROW_S] == 0);
		v.add("no row C", rows_seen[ROW_C] == 0);
		if (c.exit_after && nohint)
			v.add("nothing harvested from the closed word",
			      closed_cur == 0);
		if (c.exit_after && !nohint)
			v.add("no CLOSED row after an early exit",
			      rows[CTR_CLOSED] == 0);
		if (!c.consumer)
			v.add("no row H without a consumer", rows_seen[ROW_H] == 0);
		if (!c.consumer && nohint)
			v.add("no CLAMP", clamps == 0);
		v.add("pending at exit",
		      lost != (c.stall == 2 || c.stall == 3 ? 1u : 0u));
		if (c.stall)
			v.add("no row B with a stalled writer", rows_seen[ROW_B] == 0);
		if (c.stall == 3)
			v.add("the released record was not taken in the exit "
			      "passes",
			      late_exit == 0);
		if (c.stall == 1)
			v.add("the stalled record was not taken late before the "
			      "exit",
			      late == 0);
	}
	printf("%s: attempts %llu reserved %llu over %llu closed %llu FULL %llu "
	       "CLOSED %llu passes %llu (beside writers %llu) rows X%llu S%llu "
	       "E%llu H%llu B%llu C%llu clamps %llu late %llu+%llu enqueued %llu "
	       "exit-drops %llu pending %llu violations %llu (%.2f s)\n",
	       c.name, (unsigned long long)attempts,
	       (unsigned long long)reserved, (unsigned long long)over,
	       (unsigned long long)closed_cur,
	       (unsigned long long)rows[CTR_FULL],
	       (unsigned long long)rows[CTR_CLOSED], (unsigned long long)pass,
	       (unsigned long long)overlaps,
	       (unsigned long long)rows_seen[ROW_X],
	       (unsigned long long)rows_seen[ROW_S],
	       (unsigned long long)rows_seen[ROW_E],
	       (unsigned long long)rows_seen[ROW_H],
	       (unsigned long long)rows_seen[ROW_B],
	       (unsigned long long)rows_seen[ROW_C],
	       (unsigned long long)clamps, (unsigned long long)late,
	       (unsigned long long)late_exit,
	       (unsigned long long)prod, (unsigned long long)drop_exit,
	       (unsigned long long)lost, (unsigned long long)v.total,
	       elapsed_s());
	cuMemFreeHost(stg_host);
	if (overlaps < MIN_OVERLAPS) {
		printf("inconclusive: %llu passes beside a writer round\n",
		       (unsigned long long)overlaps);
		return 95;
	}
	if (c.control)
		return v.total > 0 ? 0 : 1;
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

// A child that exits 95 was inconclusive (its passes did not run beside the
// writers often enough): it runs again, up to five times.
void check_child(const char *what, std::chrono::seconds deadline)
{
	child_result r = run_child(what, deadline);
	for (int k = 1; k < 5 && r.status == 95; k++)
		r = run_child(what, deadline);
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
	else if (const rconfig *rc_ = find_rconfig(w))
		rc = run_reader(*rc_);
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

TEST_CASE("Record stream reader on the GPU: every attempt counted once, every "
	  "OK record delivered once or pending",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what :
	     { "r-base", "r-two", "r-wide", "r-absent", "r-absent-nohint",
	       "r-exit-early", "r-exit-nohint", "r-stall", "r-never",
	       "r-exit-pending" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(60));
		}
	}
}

TEST_CASE("Record stream reader on the GPU: the controls fail their checks",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what : { "c-noquiet", "c-plain-seal", "c-plain-clamp" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(60));
		}
	}
}
