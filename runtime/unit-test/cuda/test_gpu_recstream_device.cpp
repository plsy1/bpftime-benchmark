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
#include "bpf_map/gpu/nv_gpu_record_stream_agent.hpp"
#include "probed_launch_activity.hpp"
#include "cuda_test_support.hpp"
#include "nv_thread_local_routing.hpp"
#include "bpftime_shm.hpp"
#include "bpftime_shm_internal.hpp"
#include "handler/map_handler.hpp"
#include <boost/interprocess/shared_memory_object.hpp>
#include <chrono>
#include <functional>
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
	// plan step S6: F1/F2 on the (SM, lane) slot, not the SM group's word
	{ "ctl3", RECSTREAM_TEST_PTX_FAULT3, 1000, 16, 2, 4096, 4, 0, true },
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
	// plan step S6: the hint's counts on the first word of an SM group
	// (counter_shard_sm), so a warp's lanes add to one word
	u64 off_word = 0;
	for (u32 r : { (u32)CTR_FULL, (u32)CTR_CLOSED })
		for (u32 sh = 0; sh < CTR_SHARDS; sh++)
			if (sh % CTR_LANES != 0)
				off_word += b[counter_offset(r, sh) / 8];
	v.add("a hint count off its SM group's word", off_word);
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

// ------------------------------------------------- the agent (step B5)
// The agent's delivery (bpf_map/gpu/nv_gpu_record_stream_agent.cpp) end to
// end without the routing pass: the parent is the syscall server (it makes
// the segment and a 1534 map) and the consumer (the batch poll); a child is
// the traced process's agent: its block from make_block, the writer kernels
// of the harness on it as a routed probe would call the device function,
// the delivery thread's passes, then the exit passes. The parent then
// checks every record and every status word.
constexpr int STREAM_FD = 100;
const char *OUT_ENV = "BPFTIME_RECSTREAM_OUT"; // the outcomes file
const char *HOLD_ENV = "BPFTIME_RECSTREAM_HOLD"; // wait for this file
// no consumer during the run: the queue fills, nothing is sealed after
// it, and no synchronize is covered
const char *ABSENT_ENV = "BPFTIME_RECSTREAM_ABSENT";

bpftime::nv_gpu_record_stream_map_impl *stream_impl(int fd = STREAM_FD)
{
	auto &h = std::get<bpftime::bpf_map_handler>(
		bpftime::shm_holder.global_shared_memory.get_handler(fd));
	auto rs = h.try_get_record_stream_map_impl();
	return rs ? *rs : nullptr;
}

// The owner: rounds of writer kernels as in the reader's tests (threads x
// rounds attempts, one each, round_ns apart), then an application
// synchronize as the hooks count it, a quiet point (ATTEMPTS exact, the
// synchronize covered), the outcomes to a file and the exit passes (the
// exit handler's own, or exit()). stall: slot 7 of buffer 0 held before
// W4 (the STALL writers), released after the writers ended, taken late
// before the quiet point; never: never released (pending at exit).
int run_agent_owner(u32 threads, u32 rounds, u32 round_ns, bool stall,
		    bool real_exit, bool never = false, bool fail_mid = false)
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context()) {
		printf("no GPU\n");
		return 92;
	}
	auto *rs = stream_impl();
	if (rs == nullptr)
		return 93;
	const CUdeviceptr block = bpftime::recstream_agent::make_block(rs);
	u64 packed = 0;
	if (block == 0 ||
	    bpftime::recstream_agent::find_block(rs, &packed) != block ||
	    !info_has_buffers(packed)) {
		printf("no full block (%llx, packed %llx)\n",
		       (unsigned long long)block, (unsigned long long)packed);
		return 3;
	}
	const u64 cap = info_entries(packed), s = info_value_size(packed);
	const u32 rec_words = (u32)(s / 8);
	// the status words add up over owners
	const u64 base_attempts = rs->status_load(SW_ATTEMPTS);
	// DELIVERIES counts this owner's consumed passes (after its claim's)
	const u64 base_deliveries = rs->status_load(SW_DELIVERIES);
	const bool absent = getenv(ABSENT_ENV) != nullptr;
	CUmodule mw = load_module(stall ? RECSTREAM_TEST_PTX_STALL :
					  RECSTREAM_TEST_PTX_BASE);
	CUfunction f_writers, f_late;
	CK(cuModuleGetFunction(&f_writers, mw, "recstream_k_writers"));
	CK(cuModuleGetFunction(&f_late, mw, "recstream_k_late_commit"));
	if (stall) {
		const u64 key = test_stall_key(0, STALL_SLOT);
		CK(cuMemcpyHtoD(block + header_offset(HDR_TEST_STALL), &key,
				8));
	}
	const u64 attempts = (u64)threads * rounds;
	dev_mem hctl(8 * H_WORDS), outcomes(attempts);
	constexpr u32 POOL_A = 4;
	CUstream ws[POOL_A];
	for (auto &w : ws)
		CK(cuStreamCreate(&w, CU_STREAM_NON_BLOCKING));
	const auto t0 = std::chrono::steady_clock::now();
	for (u32 r = 0; r < rounds; r++) {
		CUstream st = ws[r % POOL_A];
		if (r > 0)
			CK(cuStreamSynchronize(ws[(r - 1) % POOL_A]));
		wparams p{ (u64)block,
			   make_geom(cap, s / 8, rec_words),
			   (u64)hctl.p,
			   (u64)outcomes.p,
			   (u64)r * threads,
			   threads,
			   1,
			   round_ns,
			   0 };
		void *args[] = { &p };
		CK(cuLaunchKernel(f_writers, (threads + 255) / 256, 1, 1, 256,
				  1, 1, 0, st, args, nullptr));
		// the application synchronizes while it runs: a pass that
		// sealed and took every slot covers it
		if (r > 0)
			bpftime::attach::launch_activity().note_app_sync();
		// fail_mid: the reader fails halfway (a staging header of
		// another pass, found by the consume step)
		if (fail_mid && r == rounds / 2)
			bpftime::recstream_agent::fail_next_header_for_test();
	}
	// covered while the writers ran (records flowing, the queue drained)
	const u64 mid_covered = rs->status_load(SW_SYNCS_COVERED);
	for (auto &w : ws)
		CK(cuStreamSynchronize(w));
	const double run_s = std::chrono::duration<double>(
				     std::chrono::steady_clock::now() - t0)
				     .count();
	int bad = 0;
	if (hctl.read<u64>()[H_THREADS] != attempts) {
		printf("attempts that did not finish\n");
		bad++;
	}
	auto wait_passes = [](u64 n) {
		const u64 p0 = bpftime::recstream_agent::passes_for_test();
		const auto end = std::chrono::steady_clock::now() +
				 std::chrono::seconds(5);
		while (bpftime::recstream_agent::passes_for_test() < p0 + n &&
		       std::chrono::steady_clock::now() < end)
			usleep(1000);
	};
	if (fail_mid) {
		// no pass after the failure; READER_STATE says why
		usleep(100000);
		const u64 p0 = bpftime::recstream_agent::passes_for_test(),
			  l0 = bpftime::recstream_agent::launches_for_test();
		usleep(300000);
		const u64 p1 = bpftime::recstream_agent::passes_for_test(),
			  l1 = bpftime::recstream_agent::launches_for_test();
		// the pass that failed was the last one launched
		printf("failed reader: READER_STATE %llu, passes %llu then %llu, "
		       "launched %llu then %llu\n",
		       (unsigned long long)rs->status_load(SW_READER_STATE),
		       (unsigned long long)p0, (unsigned long long)p1,
		       (unsigned long long)l0, (unsigned long long)l1);
		if (rs->status_load(SW_READER_STATE) != RD_FAILED_QUERY ||
		    p1 != p0 || l1 != l0 || l0 != p0 + 1)
			bad++;
	}
	if (stall) {
		// the shard held by the pending buffer meanwhile (row B)
		wait_passes(3);
		const u64 pending = rs->status_load(SW_PENDING);
		void *a[] = { (void *)&block, nullptr };
		u32 k0 = 0;
		a[1] = &k0;
		if (!never)
			launch(f_late, 1, 1, a);
		printf("pending before the release %llu\n",
		       (unsigned long long)pending);
		if (pending != 1)
			bad++;
	}
	// an application synchronize (the hooks would count it after the
	// application's cuStreamSynchronize returned)
	bpftime::attach::launch_activity().note_app_sync();
	const u64 syncs = bpftime::attach::launch_activity().app_sync_count();
	// a quiet point: no attempt since; three passes later ATTEMPTS is
	// exact, the late record taken, the synchronize covered
	if (stall && !never) {
		// the rescans' back-off
		const auto end = std::chrono::steady_clock::now() +
				 std::chrono::seconds(5);
		while (rs->status_load(SW_PENDING) != 0 &&
		       std::chrono::steady_clock::now() < end)
			usleep(1000);
	}
	if (!fail_mid)
		wait_passes(3);
	const u64 at = rs->status_load(SW_ATTEMPTS) - base_attempts;
	printf("writers %.3f s, passes %llu, ATTEMPTS at the quiet point %llu "
	       "of %llu, PENDING %llu, SYNCS_COVERED %llu of %llu (%llu while "
	       "the writers ran)\n",
	       run_s,
	       (unsigned long long)bpftime::recstream_agent::passes_for_test(),
	       (unsigned long long)at, (unsigned long long)attempts,
	       (unsigned long long)rs->status_load(SW_PENDING),
	       (unsigned long long)rs->status_load(SW_SYNCS_COVERED),
	       (unsigned long long)syncs, (unsigned long long)mid_covered);
	if (!fail_mid) {
		if (!absent && !stall && mid_covered == 0)
			bad++;
		// held by a full queue or a slot never committed: no pass
		// after it is complete, so the last synchronize is not
		// covered
		const u64 covered = rs->status_load(SW_SYNCS_COVERED);
		if (at != attempts ||
		    rs->status_load(SW_PENDING) != (never ? 1u : 0u) ||
		    (absent || never ? covered >= syncs : covered != syncs))
			bad++;
	}
	if (!fail_mid && !stall) {
		// the application idle (and, absent, the shard held): passes
		// at the idle cadence, 200 ms, not the record timer's 5 ms
		const u64 p0 = bpftime::recstream_agent::passes_for_test();
		usleep(1000000);
		const u64 dp = bpftime::recstream_agent::passes_for_test() - p0;
		printf("idle: %llu passes in 1 s\n", (unsigned long long)dp);
		if (dp > 15)
			bad++;
	}
	// a second process may want the claim held meanwhile
	if (const char *hold = getenv(HOLD_ENV)) {
		const auto e2 = std::chrono::steady_clock::now() +
				std::chrono::seconds(60);
		while (access(hold, F_OK) != 0 &&
		       std::chrono::steady_clock::now() < e2)
			usleep(5000);
	}
	const auto oc = outcomes.read<unsigned char>();
	if (const char *out = getenv(OUT_ENV)) {
		FILE *f = fopen(out, "wb");
		if (f == nullptr || fwrite(oc.data(), 1, oc.size(), f) != oc.size())
			bad++;
		if (f)
			fclose(f);
	}
	fflush(stdout);
	if (real_exit)
		exit(bad ? 1 : 0); // the exit handler's passes
	bpftime::recstream_agent::exit_now_for_test();
	{
		// only this process moved DELIVERIES (other processes'
		// counters-only passes do not): one count per consumed pass,
		// then two more, the exit's (or a failure's) and the release's
		const u64 p = bpftime::recstream_agent::passes_for_test();
		const u64 d = rs->status_load(SW_DELIVERIES) - base_deliveries;
		printf("DELIVERIES %llu for %llu passes\n",
		       (unsigned long long)d, (unsigned long long)p);
		if (d != p + 2)
			bad++;
	}
	fflush(stdout);
	return bad ? 1 : 0;
}

// A second process: a counters-only block; its routed calls would count
// NORING (and refusals: n / 16 SIZE, n / 8 ALIGN, n / 32 UNROUTED), then
// its exit passes. fail: its reader fails at its first pass (its counts
// then never reach the map, and nothing of the owner's changes).
int run_agent_noring(u32 n, bool fail = false)
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context())
		return 92;
	auto *rs = stream_impl();
	if (rs == nullptr)
		return 93;
	const CUdeviceptr block = bpftime::recstream_agent::make_block(rs);
	u64 packed = 0;
	bpftime::recstream_agent::find_block(rs, &packed);
	if (block == 0 || info_has_buffers(packed) ||
	    info_entries(packed) != rs->entries()) {
		printf("no counters-only block (%llx, packed %llx)\n",
		       (unsigned long long)block, (unsigned long long)packed);
		return 3;
	}
	if (fail)
		bpftime::recstream_agent::fail_next_query_for_test();
	CUmodule mw = load_module(RECSTREAM_TEST_PTX_BASE);
	CUfunction f_count;
	CK(cuModuleGetFunction(&f_count, mw, "recstream_k_count"));
	dev_mem out(8 * (size_t)n);
	for (u64 row : { (u64)CTR_NORING, (u64)CTR_SIZE, (u64)CTR_ALIGN,
			 (u64)CTR_UNROUTED }) {
		u64 bp = block, rw = row, op = out.p;
		u32 nt = row == CTR_NORING ? n :
			 row == CTR_SIZE   ? n / 16 :
			 row == CTR_ALIGN  ? n / 8 :
					     n / 32;
		void *a[] = { &bp, &rw, &nt, &op };
		launch(f_count, (nt + 255) / 256, 256, a);
	}
	bpftime::recstream_agent::exit_now_for_test();
	printf("counted %u NORING, %u SIZE, %u ALIGN, %u UNROUTED%s\n", n,
	       n / 16, n / 8, n / 32, fail ? " (the reader failed)" : "");
	fflush(stdout);
	return 0;
}

// A process whose staging is refused: no block, the claim given back.
int run_agent_refused()
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context())
		return 92;
	auto *rs = stream_impl();
	if (rs == nullptr)
		return 93;
	bpftime::recstream_agent::refuse_staging_for_test(true);
	const CUdeviceptr block = bpftime::recstream_agent::make_block(rs);
	u64 packed = 1;
	const CUdeviceptr found =
		bpftime::recstream_agent::find_block(rs, &packed);
	printf("block %llx found %llx packed %llx\n", (unsigned long long)block,
	       (unsigned long long)found, (unsigned long long)packed);
	fflush(stdout);
	return block == 0 && found == 0 && packed == 0 ? 0 : 1;
}

// One process owning two maps (fd 100 and 101): rounds alternate between
// them (attempt ids shared), a quiet point (each map's ATTEMPTS exact),
// the exit passes of both.
int run_agent_two_maps(u32 threads, u32 rounds, u32 round_ns)
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context())
		return 92;
	auto *ra = stream_impl(STREAM_FD), *rb = stream_impl(STREAM_FD + 1);
	if (ra == nullptr || rb == nullptr)
		return 93;
	const CUdeviceptr ba = bpftime::recstream_agent::make_block(ra),
			  bb = bpftime::recstream_agent::make_block(rb);
	u64 pa = 0, pb = 0;
	bpftime::recstream_agent::find_block(ra, &pa);
	bpftime::recstream_agent::find_block(rb, &pb);
	if (!ba || !bb || !info_has_buffers(pa) || !info_has_buffers(pb)) {
		printf("no full blocks\n");
		return 3;
	}
	CUmodule mw = load_module(RECSTREAM_TEST_PTX_BASE);
	CUfunction f_writers;
	CK(cuModuleGetFunction(&f_writers, mw, "recstream_k_writers"));
	dev_mem hctl(8 * H_WORDS), outcomes((u64)threads * rounds);
	CUstream ws[4];
	for (auto &w : ws)
		CK(cuStreamCreate(&w, CU_STREAM_NON_BLOCKING));
	for (u32 r = 0; r < rounds; r++) {
		if (r > 0)
			CK(cuStreamSynchronize(ws[(r - 1) % 4]));
		const u64 b = r % 2 ? bb : ba, packed = r % 2 ? pb : pa;
		wparams p{ (u64)b,
			   make_geom(info_entries(packed),
				     info_value_size(packed) / 8,
				     info_value_size(packed) / 8),
			   (u64)hctl.p,
			   (u64)outcomes.p,
			   (u64)r * threads,
			   threads,
			   1,
			   round_ns,
			   0 };
		void *args[] = { &p };
		CK(cuLaunchKernel(f_writers, (threads + 255) / 256, 1, 1, 256,
				  1, 1, 0, ws[r % 4], args, nullptr));
	}
	for (auto &w : ws)
		CK(cuStreamSynchronize(w));
	const u64 p0 = bpftime::recstream_agent::passes_for_test();
	const auto end =
		std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (bpftime::recstream_agent::passes_for_test() < p0 + 6 &&
	       std::chrono::steady_clock::now() < end)
		usleep(1000);
	const u64 half = (u64)threads * rounds / 2;
	printf("two maps: ATTEMPTS %llu and %llu of %llu each\n",
	       (unsigned long long)ra->status_load(SW_ATTEMPTS),
	       (unsigned long long)rb->status_load(SW_ATTEMPTS),
	       (unsigned long long)half);
	fflush(stdout);
	const bool ok = ra->status_load(SW_ATTEMPTS) == half &&
			rb->status_load(SW_ATTEMPTS) == half;
	bpftime::recstream_agent::exit_now_for_test();
	return ok ? 0 : 1;
}

// A second map registered while another context than the delivery's is
// current: refused before its claim.
int run_agent_other_ctx()
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context())
		return 92;
	auto *ra = stream_impl(STREAM_FD), *rb = stream_impl(STREAM_FD + 1);
	if (ra == nullptr || rb == nullptr)
		return 93;
	const CUdeviceptr ba = bpftime::recstream_agent::make_block(ra);
	CUcontext primary = nullptr, other = nullptr;
	CUdevice dev = 0;
	CK(cuCtxGetCurrent(&primary));
	CK(cuCtxGetDevice(&dev));
	CK(cuCtxCreate(&other, nullptr, 0, dev));
	const CUdeviceptr bb = bpftime::recstream_agent::make_block(rb);
	CK(cuCtxSetCurrent(primary));
	CK(cuCtxDestroy(other));
	printf("blocks %llx and %llx\n", (unsigned long long)ba,
	       (unsigned long long)bb);
	fflush(stdout);
	bpftime::recstream_agent::exit_now_for_test();
	return ba != 0 && bb == 0 ? 0 : 1;
}

// The cadence while the shard is held (no consumer): a second of counts
// changing (the count function's UNROUTED row, 32 calls every 2 ms) keeps
// passes at 20 ms (BPFTIME_GPU_DELIVERY_BUSY_MS); a quiet second after it
// falls to 200 ms.
int run_agent_busy()
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context())
		return 92;
	auto *rs = stream_impl();
	if (rs == nullptr)
		return 93;
	const CUdeviceptr block = bpftime::recstream_agent::make_block(rs);
	u64 packed = 0;
	bpftime::recstream_agent::find_block(rs, &packed);
	if (block == 0 || !info_has_buffers(packed))
		return 3;
	const u64 cap = info_entries(packed), s = info_value_size(packed);
	CUmodule mw = load_module(RECSTREAM_TEST_PTX_BASE);
	CUfunction f_writers, f_count;
	CK(cuModuleGetFunction(&f_writers, mw, "recstream_k_writers"));
	CK(cuModuleGetFunction(&f_count, mw, "recstream_k_count"));
	// fill the queue and the open buffer: the shard held (row H)
	const u32 threads = 1024, rounds = 20;
	dev_mem hctl(8 * H_WORDS), outcomes((u64)threads * rounds);
	for (u32 r = 0; r < rounds; r++) {
		wparams p{ (u64)block,
			   make_geom(cap, s / 8, (u32)(s / 8)),
			   (u64)hctl.p,
			   (u64)outcomes.p,
			   (u64)r * threads,
			   threads,
			   1,
			   500000,
			   0 };
		void *args[] = { &p };
		launch(f_writers, (threads + 255) / 256, 256, args);
	}
	usleep(300000);
	dev_mem out(8 * 32);
	const u64 p0 = bpftime::recstream_agent::passes_for_test();
	const auto t0 = std::chrono::steady_clock::now();
	while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1)) {
		u64 bp = block, rw = CTR_UNROUTED, op = out.p;
		u32 nt = 32;
		void *a[] = { &bp, &rw, &nt, &op };
		launch(f_count, 1, 32, a);
		usleep(2000);
	}
	const u64 busy = bpftime::recstream_agent::passes_for_test() - p0;
	usleep(300000);
	const u64 p1 = bpftime::recstream_agent::passes_for_test();
	usleep(1000000);
	const u64 idle = bpftime::recstream_agent::passes_for_test() - p1;
	printf("held: %llu passes in a second of changing counts, %llu in a "
	       "quiet one, HELD_PASSES %llu\n",
	       (unsigned long long)busy, (unsigned long long)idle,
	       (unsigned long long)rs->status_load(SW_HELD_PASSES));
	fflush(stdout);
	bpftime::recstream_agent::exit_now_for_test();
	return busy >= 25 && busy <= 80 && idle <= 15 ? 0 : 1;
}

// The guard counts a pass's CPU work, not a held launch call (S8). The
// shard held as in run_agent_busy, counts changing every 2 ms (cadence
// 20 ms); one pass's launch held 300 ms inside the agent's launch; the
// window is the second after that pass was consumed. Predicted passes in
// it: sleeping hold, CPU guard 25-80 (the cadence); spinning hold, CPU
// guard 0 (guard about 1.2 s); sleeping hold, the wall-time control 0.
int run_agent_hold(bool spin, bool wall)
{
	bpftime_initialize_global_shm(bpftime::shm_open_type::SHM_OPEN_ONLY);
	if (!primary_context())
		return 92;
	auto *rs = stream_impl();
	if (rs == nullptr)
		return 93;
	bpftime::recstream_agent::guard_wall_for_test(wall);
	const CUdeviceptr block = bpftime::recstream_agent::make_block(rs);
	u64 packed = 0;
	bpftime::recstream_agent::find_block(rs, &packed);
	if (block == 0 || !info_has_buffers(packed))
		return 3;
	const u64 cap = info_entries(packed), s = info_value_size(packed);
	CUmodule mw = load_module(RECSTREAM_TEST_PTX_BASE);
	CUfunction f_writers, f_count;
	CK(cuModuleGetFunction(&f_writers, mw, "recstream_k_writers"));
	CK(cuModuleGetFunction(&f_count, mw, "recstream_k_count"));
	const u32 threads = 1024, rounds = 20;
	dev_mem hctl(8 * H_WORDS), outcomes((u64)threads * rounds);
	for (u32 r = 0; r < rounds; r++) {
		wparams p{ (u64)block,
			   make_geom(cap, s / 8, (u32)(s / 8)),
			   (u64)hctl.p,
			   (u64)outcomes.p,
			   (u64)r * threads,
			   threads,
			   1,
			   500000,
			   0 };
		void *args[] = { &p };
		launch(f_writers, (threads + 255) / 256, 256, args);
	}
	usleep(300000);
	dev_mem out(8 * 32);
	auto count_for = [&](std::chrono::milliseconds d,
			     const std::function<bool()> &until) {
		const auto t0 = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - t0 < d) {
			u64 bp = block, rw = CTR_UNROUTED, op = out.p;
			u32 nt = 32;
			void *a[] = { &bp, &rw, &nt, &op };
			launch(f_count, 1, 32, a);
			usleep(2000);
			if (until && until())
				return true;
		}
		return false;
	};
	count_for(std::chrono::milliseconds(300), nullptr);
	// The held launch takes the hold as it starts; one pass in flight and
	// no failure here, so every earlier pass is consumed then and the
	// held pass is consumed when the passes reach the launches + 1.
	bpftime::recstream_agent::hold_next_launch_for_test(300000000ull, spin);
	if (!count_for(std::chrono::seconds(5), [&] {
		    return !bpftime::recstream_agent::hold_pending_for_test();
	    }))
		return 4;
	const u64 target = bpftime::recstream_agent::launches_for_test() + 1;
	if (!count_for(std::chrono::seconds(5), [&] {
		    return bpftime::recstream_agent::passes_for_test() >=
			   target;
	    }))
		return 5;
	const u64 p0 = bpftime::recstream_agent::passes_for_test();
	if (p0 != target)
		return 6;
	count_for(std::chrono::seconds(1), nullptr);
	const u64 n = bpftime::recstream_agent::passes_for_test() - p0;
	printf("hold %s, guard %s: %llu passes in the second after the held "
	       "pass\n",
	       spin ? "spinning" : "sleeping", wall ? "wall (control)" : "CPU",
	       (unsigned long long)n);
	fflush(stdout);
	bpftime::recstream_agent::exit_now_for_test();
	if (!spin && !wall)
		return n >= 25 && n <= 80 ? 0 : 1;
	return n == 0 ? 0 : 1;
}

int run_agent(const std::string &w)
{
	if (w == "a-owner")
		return run_agent_owner(1024, 200, 500000, false, false);
	if (w == "a-owner-exit")
		return run_agent_owner(1024, 200, 500000, false, true);
	if (w == "a-owner-stall")
		return run_agent_owner(1024, 200, 500000, true, false);
	if (w == "a-owner-never")
		return run_agent_owner(1024, 200, 500000, true, false, true);
	if (w == "a-owner-fail")
		return run_agent_owner(1024, 200, 500000, false, false, false,
				       true);
	if (w == "a-noring")
		return run_agent_noring(4096);
	if (w == "a-noring-fail")
		return run_agent_noring(4096, true);
	if (w == "a-busy")
		return run_agent_busy();
	if (w == "a-hold-sleep")
		return run_agent_hold(false, false);
	if (w == "a-hold-spin")
		return run_agent_hold(true, false);
	if (w == "a-hold-sleep-wall")
		return run_agent_hold(false, true);
	if (w == "a-two-maps")
		return run_agent_two_maps(1024, 200, 500000);
	if (w == "a-other-ctx")
		return run_agent_other_ctx();
	if (w == "a-refused")
		return run_agent_refused();
	printf("unknown agent configuration %s\n", w.c_str());
	return 99;
}

// ------------------------------------------------- a routed module (B6)
// A probe function as llvmbpf emits one, with three bpf_perf_event_output
// calls on map 21 (a record stream): the record { tid, record_word(tid, 1) }
// at %SP + 48 with the constant size 16 (routed: emit), the same with a
// size read from memory (left to the trampoline: UNROUTED, -95), and with
// the constant size 24 (above S: the SIZE count, -7). Routed by the pass,
// wrapped with the trampoline, as a patched module is; out[3 t + k] holds
// call k's result.
const char REC_ROUTED_PROBE[] = R"PTX(
.visible .global .align 8 .u64 test_out;
.visible .global .align 8 .u64 test_size;
.visible .func __retprobe_func__rec_k()
{
	.local .align 8 .b8 	__local_depot0[64];
	.reg .b64 	%SP;
	.reg .b64 	%SPL;
	.reg .b32 	%r<8>;
	.reg .b64 	%rd<64>;
	mov.u64 	%SPL, __local_depot0;
	cvta.local.u64 	%SP, %SPL;
	add.u64 	%rd2, %SP, 64;
	mov.u32 	%r1, %ctaid.x;
	mov.u32 	%r2, %ntid.x;
	mov.u32 	%r3, %tid.x;
	mad.lo.u32 	%r4, %r1, %r2, %r3;
	cvt.u64.u32 	%rd20, %r4;
	st.u64 	[%rd2+-16], %rd20;
	mul.lo.u64 	%rd21, %rd20, 0x9e3779b97f4a7c15;
	add.u64 	%rd22, %rd21, 0x632be59bd9b4e01a;
	st.u64 	[%rd2+-8], %rd22;
	add.s64 	%rd51, %rd2, -16;
	mov.u64 	%rd3, 0;
	mov.u64 	%rd4, 4294967295;
	mov.u64 	%rd52, 21;
	mov.u64 	%rd60, 16;
	{ // callseq 1, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd3;
	.param .b64 param1;
	st.param.b64 	[param1+0], %rd52;
	.param .b64 param2;
	st.param.b64 	[param2+0], %rd4;
	.param .b64 param3;
	st.param.b64 	[param3+0], %rd51;
	.param .b64 param4;
	st.param.b64 	[param4+0], %rd60;
	.param .b64 retval0;
	call.uni (retval0),
	_bpf_helper_ext_0025,
	(
	param0,
	param1,
	param2,
	param3,
	param4
	);
	ld.param.b64 	%rd55, [retval0+0];
	} // callseq 1
	ld.global.u64 	%rd61, [test_size];
	{ // callseq 2, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd3;
	.param .b64 param1;
	st.param.b64 	[param1+0], %rd52;
	.param .b64 param2;
	st.param.b64 	[param2+0], %rd4;
	.param .b64 param3;
	st.param.b64 	[param3+0], %rd51;
	.param .b64 param4;
	st.param.b64 	[param4+0], %rd61;
	.param .b64 retval0;
	call.uni (retval0),
	_bpf_helper_ext_0025,
	(
	param0,
	param1,
	param2,
	param3,
	param4
	);
	ld.param.b64 	%rd56, [retval0+0];
	} // callseq 2
	mov.u64 	%rd62, 24;
	{ // callseq 3, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd3;
	.param .b64 param1;
	st.param.b64 	[param1+0], %rd52;
	.param .b64 param2;
	st.param.b64 	[param2+0], %rd4;
	.param .b64 param3;
	st.param.b64 	[param3+0], %rd51;
	.param .b64 param4;
	st.param.b64 	[param4+0], %rd62;
	.param .b64 retval0;
	call.uni (retval0),
	_bpf_helper_ext_0025,
	(
	param0,
	param1,
	param2,
	param3,
	param4
	);
	ld.param.b64 	%rd57, [retval0+0];
	} // callseq 3
	ld.global.u64 	%rd23, [test_out];
	mul.lo.u64 	%rd24, %rd20, 24;
	add.u64 	%rd24, %rd23, %rd24;
	st.u64 	[%rd24], %rd55;
	st.u64 	[%rd24+8], %rd56;
	st.u64 	[%rd24+16], %rd57;
	ret;
}
.visible .entry rec_k(.param .u64 n)
{
	.reg .pred 	%p<2>;
	.reg .b32 	%r<5>;
	.reg .b64 	%rd<3>;
	ld.param.u64 	%rd1, [n];
	mov.u32 	%r1, %ctaid.x;
	mov.u32 	%r2, %ntid.x;
	mov.u32 	%r3, %tid.x;
	mad.lo.u32 	%r4, %r1, %r2, %r3;
	cvt.u64.u32 	%rd2, %r4;
	setp.ge.u64 	%p1, %rd2, %rd1;
	@%p1 bra 	$L_end;
	call __retprobe_func__rec_k;
$L_end:
	ret;
}
)PTX";

// The routed probe's configurations (plan step S6 added all but "routed"):
// the word preset before the launch, CAP, threads, and a change to the
// routed text. A control must fail exactly as RULES-s6.md predicts.
enum routed_mutation { RM_NONE, RM_NOCOUNT, RM_ROWS, RM_LANE };
struct routed_config {
	const char *name;
	u64 cap, n, preset;
	routed_mutation mut;
};
const routed_config ROUTED[] = {
	{ "routed", 1024, 512, 0, RM_NONE },
	// every emit attempt refused at the inline hint
	{ "routed-full", 1024, 512, make_word(1024, 0, false, 0), RM_NONE },
	{ "routed-closed", 1024, 512, make_word(0, 0, true, 0), RM_NONE },
	// closed is tested first
	{ "routed-closed-full", 1024, 512, make_word(1024, 0, true, 0),
	  RM_NONE },
	// the word fills while the probes run
	{ "routed-race", 64, 16384, 0, RM_NONE },
	// controls: the inline add deleted, the rows swapped, the lane added
	{ "routed-full-ctl-nocount", 1024, 512, make_word(1024, 0, false, 0),
	  RM_NOCOUNT },
	{ "routed-closed-ctl-nocount", 1024, 512, make_word(0, 0, true, 0),
	  RM_NOCOUNT },
	{ "routed-full-ctl-rows", 1024, 512, make_word(1024, 0, false, 0),
	  RM_ROWS },
	{ "routed-closed-ctl-rows", 1024, 512, make_word(0, 0, true, 0),
	  RM_ROWS },
	{ "routed-full-ctl-lane", 1024, 512, make_word(1024, 0, false, 0),
	  RM_LANE },
};

const routed_config *find_routed(const std::string &name)
{
	for (const auto &c : ROUTED)
		if (name == c.name)
			return &c;
	return nullptr;
}

// the control's change to the routed text of the emit site (bprs0)
void mutate_routed(std::string &t, routed_mutation m)
{
	auto replace = [&](const std::string &a, const std::string &b) {
		const size_t at = t.find(a);
		if (at == std::string::npos ||
		    t.find(a, at + 1) != std::string::npos) {
			printf("mutation text not found once: %s\n", a.c_str());
			fflush(stdout);
			_exit(98);
		}
		t.replace(at, a.size(), b);
	};
	const std::string red = "\tred.relaxed.gpu.global.add.u64 \t[%bprs0_q3], 1;\n";
	const std::string full = std::to_string(counter_offset(CTR_FULL, 0)),
			  closed = std::to_string(counter_offset(CTR_CLOSED, 0));
	switch (m) {
	case RM_NOCOUNT:
		replace(red, "");
		break;
	case RM_ROWS:
		replace("\tselp.u64 \t%bprs0_q4, " + closed + ", " + full + ", ",
			"\tselp.u64 \t%bprs0_q4, " + full + ", " + closed + ", ");
		break;
	case RM_LANE:
		replace(red, "\t{\n\t.reg .b32 \t%ctl_l;\n\t.reg .b64 \t%ctl_w;\n"
			     "\tmov.u32 \t%ctl_l, %laneid;\n"
			     "\tmul.wide.u32 \t%ctl_w, %ctl_l, 8;\n"
			     "\tadd.u64 \t%bprs0_q3, %bprs0_q3, %ctl_w;\n\t}\n" +
				     red);
		break;
	default:
		break;
	}
}

int run_routed(const routed_config &c)
{
	if (!primary_context()) {
		printf("no GPU\n");
		return 92;
	}
	const u64 cap = c.cap, s = 16, n = c.n;
	dev_mem block(device_bytes(cap, s));
	CK(cuMemcpyHtoD(block.p + WORD_OFF, &c.preset, 8));
	bpftime::attach::rec_stream_desc d;
	d.fd = 21;
	d.base = block.p;
	d.packed = pack_map_info(cap, s, true);
	bpftime::attach::thread_local_routing_stats st;
	std::string routed = bpftime::attach::route_thread_local_maps(
		".version 7.8\n.target " + cuda_test::device_sm_arch() +
			"\n.address_size 64\n" + REC_ROUTED_PROBE,
		{ "rec_k" }, {}, 0, &st, {}, {}, { d });
	printf("routed: %d emits, %d counts, %d left, text %d\n", st.rec_emits,
	       st.rec_counts, st.rec_unrouted, st.recstream_text_inserted);
	if (st.rec_emits != 1 || st.rec_counts != 1 || st.rec_unrouted != 1 ||
	    !st.recstream_text_inserted)
		return 4;
	if (routed.find("emit, the refusal inline\n") == std::string::npos)
		return 5;
	// the trampoline brings its own header
	routed.erase(0, routed.find(".address_size 64\n") +
				strlen(".address_size 64\n"));
	mutate_routed(routed, c.mut);
	cuda_test::test_module mod(routed.c_str());
	bpftime::attach::MapBasicInfo info{};
	info.enabled = true;
	info.key_size = 4;
	info.value_size = (int)s;
	info.max_entries = 16;
	info.map_type = 1534;
	info.extra_buffer = (void *)block.p;
	info.max_thread_count = d.packed;
	mod.set_map_info(21, info);
	dev_mem out(24 * n);
	auto set_global = [&](const char *name, u64 v) {
		CUdeviceptr g;
		size_t size;
		CK(cuModuleGetGlobal(&g, &size, mod.module, name));
		CK(cuMemcpyHtoD(g, &v, 8));
	};
	set_global("test_out", out.p);
	set_global("test_size", s);
	mod.launch("rec_k", (unsigned)((n + 255) / 256), 256, { n });
	const auto o = out.read<u64>();
	const auto b = block.read<u64>();
	// the emit call's returns, and the other two calls'
	u64 ok = 0, nospc = 0, again = 0, other = 0, bad_ret = 0;
	for (u64 t = 0; t < n; t++) {
		const u64 r = o[3 * t];
		(r == (u64)RET_OK		? ok :
		 r == (u64)RET_ENOSPC	? nospc :
		 r == (u64)RET_EAGAIN	? again :
					  other)++;
		bad_ret += o[3 * t + 1] != (u64)RET_EOPNOTSUPP ||
			   o[3 * t + 2] != (u64)RET_E2BIG;
	}
	u64 rows[NUM_CTR_ROWS] = {}, off[NUM_CTR_ROWS] = {};
	for (u32 r = 0; r < NUM_CTR_ROWS; r++)
		for (u32 sh = 0; sh < CTR_SHARDS; sh++) {
			rows[r] += b[counter_offset(r, sh) / 8];
			if (sh % CTR_LANES != 0)
				off[r] += b[counter_offset(r, sh) / 8];
		}
	const u64 w = b[WORD_OFF / 8], c0 = count_of(c.preset);
	const u64 adds = count_of(w) - c0;
	// the committed records (an open word): slots [c0, min(count, CAP))
	u64 bad_rec = 0, recs = 0;
	std::vector<char> seen(n, 0);
	if (!is_closed(c.preset)) {
		const u64 top = count_of(w) < cap ? count_of(w) : cap;
		for (u64 i = c0; i < top; i++) {
			const u64 *slot = &b[slot_offset(cap, s, 0, i) / 8];
			const u64 a = slot[1];
			recs++;
			if (slot[0] != make_commit(0, 2, i) || a >= n || seen[a]++ ||
			    slot[2] != record_word(a, 1) || o[3 * a] != (u64)RET_OK)
				bad_rec++;
		}
	}
	printf("RESULT %s: n %llu, word adds %llu, OK %llu, ENOSPC %llu, "
	       "EAGAIN %llu, other %llu, bad returns %llu, records %llu, bad "
	       "records %llu, FULL %llu (off the SM word %llu), CLOSED %llu "
	       "(%llu), SIZE %llu (%llu), UNROUTED %llu, ALIGN %llu, NORING "
	       "%llu\n",
	       c.name, (unsigned long long)n, (unsigned long long)adds,
	       (unsigned long long)ok, (unsigned long long)nospc,
	       (unsigned long long)again, (unsigned long long)other,
	       (unsigned long long)bad_ret, (unsigned long long)recs,
	       (unsigned long long)bad_rec, (unsigned long long)rows[CTR_FULL],
	       (unsigned long long)off[CTR_FULL],
	       (unsigned long long)rows[CTR_CLOSED],
	       (unsigned long long)off[CTR_CLOSED],
	       (unsigned long long)rows[CTR_SIZE],
	       (unsigned long long)off[CTR_SIZE],
	       (unsigned long long)rows[CTR_UNROUTED],
	       (unsigned long long)rows[CTR_ALIGN],
	       (unsigned long long)rows[CTR_NORING]);
	fflush(stdout);
	const bool closed = is_closed(c.preset), full = !closed && c0 >= cap;
	if (c.mut != RM_NONE) {
		// the control's predicted outcome (RULES-s6.md)
		bool predicted = false;
		if (c.mut == RM_NOCOUNT)
			predicted = rows[CTR_FULL] == 0 && rows[CTR_CLOSED] == 0 &&
				    adds == 0 && (closed ? again : nospc) == n;
		else if (c.mut == RM_ROWS)
			predicted = closed ? rows[CTR_CLOSED] == 0 &&
						     rows[CTR_FULL] == n && again == n :
					     rows[CTR_FULL] == 0 &&
						     rows[CTR_CLOSED] == n && nospc == n;
		else if (c.mut == RM_LANE)
			predicted = full && rows[CTR_FULL] == n &&
				    off[CTR_FULL] == n - n / CTR_LANES && nospc == n;
		printf("control %s: %s\n", c.name,
		       predicted ? "failed as predicted" : "NOT as predicted");
		return predicted ? 0 : 1;
	}
	violations v;
	v.add("bad returns of the unrouted or the size call", bad_ret);
	v.add("other returns", other);
	v.add("SIZE != n", rows[CTR_SIZE] != n);
	v.add("UNROUTED != n", rows[CTR_UNROUTED] != n);
	v.add("ALIGN or NORING counted", rows[CTR_ALIGN] + rows[CTR_NORING]);
	v.add("a count off its SM group's word",
	      off[CTR_FULL] + off[CTR_CLOSED] + off[CTR_SIZE]);
	v.add("attempts != word adds + FULL + CLOSED",
	      adds + rows[CTR_FULL] + rows[CTR_CLOSED] != n);
	v.add("bad records", bad_rec);
	if (closed) {
		v.add("a closed word: not every attempt EAGAIN", again != n);
		v.add("a closed word: CLOSED != n", rows[CTR_CLOSED] != n);
		v.add("a closed word counted FULL", rows[CTR_FULL]);
		v.add("a closed word added to", adds);
	} else if (full) {
		v.add("a full word: not every attempt ENOSPC", nospc != n);
		v.add("a full word: FULL != n", rows[CTR_FULL] != n);
		v.add("a full word added to", adds);
	} else {
		const u64 room = cap - c0;
		const u64 want_ok = n < room ? n : room;
		v.add("OK returns != min(n, room)", ok != want_ok);
		v.add("ENOSPC != the rest", nospc != n - ok);
		v.add("EAGAIN on an open word", again);
		v.add("records != OK returns", recs != ok);
		if (n > room)
			v.add("no attempt refused at the inline hint",
			      rows[CTR_FULL] == 0);
		else
			v.add("FULL counted below CAP", rows[CTR_FULL]);
	}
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
	else if (w.rfind("a-", 0) == 0)
		rc = run_agent(w);
	else if (const routed_config *r = find_routed(w))
		rc = run_routed(*r);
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
	for (const char *what : { "ctl1", "ctl2", "ctl3" }) {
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

// ------------------------------------------------- the agent's tests (B5)
namespace
{
// The parent's global segment and its 1534 map (E = 1024: the writers'
// 2M attempts a second fill a buffer between passes).
struct stream_segment {
	std::string name, prev_name, prev_floor;
	bool had_name = false, had_floor = false;
	stream_segment(const char *what, bool two = false)
		: name(std::string("bpftime-recstream-agent-") + what + "-" +
		       std::to_string(getpid()))
	{
		const char *n = getenv("BPFTIME_GLOBAL_SHM_NAME");
		had_name = n != nullptr;
		prev_name = n ? n : "";
		const char *f = getenv("BPFTIME_GPU_REC_MIN_ENTRIES");
		had_floor = f != nullptr;
		prev_floor = f ? f : "";
		bpftime_destroy_global_shm();
		setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
		setenv("BPFTIME_GPU_REC_MIN_ENTRIES", "1024", 1);
		bpftime_initialize_global_shm(
			bpftime::shm_open_type::SHM_REMOVE_AND_CREATE);
		const int fd = bpftime_maps_create(
			STREAM_FD, "stream",
			{ .type = (int)bpftime::bpf_map_type::
				  BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP,
			  .key_size = 4,
			  .value_size = 16,
			  .max_ents = 16 });
		REQUIRE(fd == STREAM_FD);
		if (two)
			REQUIRE(bpftime_maps_create(
					STREAM_FD + 1, "stream2",
					{ .type = (int)bpftime::bpf_map_type::
						  BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP,
					  .key_size = 4,
					  .value_size = 16,
					  .max_ents = 16 }) == STREAM_FD + 1);
	}
	~stream_segment()
	{
		bpftime_destroy_global_shm();
		boost::interprocess::shared_memory_object::remove(name.c_str());
		bpftime_initialize_global_shm(
			bpftime::shm_open_type::SHM_NO_CREATE);
		if (had_name)
			setenv("BPFTIME_GLOBAL_SHM_NAME", prev_name.c_str(), 1);
		else
			unsetenv("BPFTIME_GLOBAL_SHM_NAME");
		if (had_floor)
			setenv("BPFTIME_GPU_REC_MIN_ENTRIES", prev_floor.c_str(),
			       1);
		else
			unsetenv("BPFTIME_GPU_REC_MIN_ENTRIES");
	}
};

struct spawned {
	pid_t pid = -1;
	int fd = -1;
	std::string output;
	int status = -1; // -1 running or killed, -2 a signal
	bool done = false;
};

spawned spawn(const std::string &what,
	      const std::vector<std::pair<std::string, std::string>> &env)
{
	int out[2];
	REQUIRE(pipe(out) == 0);
	spawned s;
	s.pid = fork();
	REQUIRE(s.pid >= 0);
	if (s.pid == 0) {
		dup2(out[1], STDOUT_FILENO);
		close(out[0]);
		close(out[1]);
		setenv(CHILD_ENV, what.c_str(), 1);
		setenv("SPDLOG_LEVEL", "off", 1);
		for (auto &e : env)
			setenv(e.first.c_str(), e.second.c_str(), 1);
		execl("/proc/self/exe", "bpftime_runtime_tests",
		      "[.recstream-gpu-child]", "-o", "/dev/null", nullptr);
		_exit(127);
	}
	close(out[1]);
	s.fd = out[0];
	return s;
}

// Reads what the child printed; reaps it when it ended.
void step(spawned &s)
{
	if (s.done)
		return;
	char buf[4096];
	struct pollfd pfd = { s.fd, POLLIN, 0 };
	while (poll(&pfd, 1, 0) > 0) {
		const ssize_t n = read(s.fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		s.output.append(buf, (size_t)n);
	}
	int st = 0;
	if (waitpid(s.pid, &st, WNOHANG) == s.pid) {
		s.done = true;
		s.status = WIFEXITED(st) ? WEXITSTATUS(st) : -2;
		ssize_t n;
		while ((n = read(s.fd, buf, sizeof(buf))) > 0)
			s.output.append(buf, (size_t)n);
		close(s.fd);
	}
}

void kill_child(spawned &s)
{
	if (s.done)
		return;
	kill(s.pid, SIGKILL);
	int st = 0;
	waitpid(s.pid, &st, 0);
	close(s.fd);
	s.done = true;
}

// The consumer: every record, by attempt.
struct consumer {
	std::vector<unsigned> times; // deliveries per attempt
	u64 records = 0, torn = 0, unknown = 0, out_of_order = 0, late = 0;
	u64 last_key = 0; // (epoch, index) of the last non-LATE record
	u64 slot = 24;
	static int cb(void *p, const bpftime_gpu_stream_batch *b)
	{
		auto *c = (consumer *)p;
		for (u32 i = 0; i < b->count; i++) {
			const u64 *e = (const u64 *)((const uint8_t *)b->data +
						     i * c->slot);
			const u64 a = e[1];
			c->records++;
			if (b->flags & BPFTIME_GPU_STREAM_LATE)
				c->late++;
			else {
				const u64 key = entry_epoch(e[0]) << 24 |
						entry_index(e[0]);
				c->out_of_order += key < c->last_key;
				c->last_key = key;
			}
			if (a >= c->times.size()) {
				c->unknown++;
				continue;
			}
			c->times[a]++;
			for (u32 j = 1; j < b->rec_bytes / 8; j++)
				if (e[1 + j] != record_word(a, j)) {
					c->torn++;
					break;
				}
		}
		return 0;
	}
	void poll_once(int timeout_ms)
	{
		const int n = bpftime_poll_gpu_stream(STREAM_FD, this, cb, 0,
						      timeout_ms);
		REQUIRE(n >= 0);
	}
};

u64 sw(bpftime::nv_gpu_record_stream_map_impl *rs, u32 w,
       int fd = STREAM_FD)
{
	const u32 key = STATUS_KEY_BASE + w;
	const void *p = bpftime_map_lookup_elem(fd, &key);
	REQUIRE(p != nullptr);
	u64 v;
	memcpy(&v, p, 8);
	(void)rs;
	return v;
}

std::string temp_path(const char *what)
{
	return std::string("/tmp/bpftime-recstream-") + what + "-" +
	       std::to_string(getpid());
}

// Runs an owner child (child: its configuration) with the parent consuming
// during the run (or only after it, absent), then checks every record and
// status word.
void owner_run(const char *what, const char *child, bool consumer_present)
{
	stream_segment seg(what);
	auto *rs = stream_impl();
	REQUIRE(rs != nullptr);
	const std::string out = temp_path(what);
	unlink(out.c_str());
	std::vector<std::pair<std::string, std::string>> env = {
		{ OUT_ENV, out }
	};
	if (!consumer_present)
		env.push_back({ ABSENT_ENV, "1" });
	spawned c = spawn(child, env);
	const bool stall = std::string(child) == "a-owner-stall";
	const bool never = std::string(child) == "a-owner-never";
	const bool failing = std::string(child) == "a-owner-fail";
	consumer con;
	con.slot = rs->slot_bytes();
	const u64 attempts = 1024ull * 200;
	con.times.assign(attempts, 0);
	u64 during = 0;
	const auto end = std::chrono::steady_clock::now() +
			 std::chrono::seconds(90);
	while (!c.done && std::chrono::steady_clock::now() < end) {
		if (consumer_present && rs->consumer_pid() != 0 &&
		    rs->consumer_pid() != (u64)getpid())
			break; // not ours: fail below
		if (consumer_present)
			con.poll_once(50);
		else
			usleep(20000);
		step(c);
	}
	during = con.records;
	if (!c.done)
		kill_child(c);
	INFO(c.output);
	REQUIRE(c.status == 0);
	// the rest of the queue
	for (int k = 0; k < 4; k++)
		con.poll_once(0);
	std::vector<unsigned char> oc(attempts, 0);
	{
		FILE *f = fopen(out.c_str(), "rb");
		REQUIRE(f != nullptr);
		CHECK(fread(oc.data(), 1, oc.size(), f) == oc.size());
		fclose(f);
		unlink(out.c_str());
	}
	u64 ok = 0, ok_missing = 0, delivered_not_ok = 0, twice = 0;
	for (u64 a = 0; a < attempts; a++) {
		if (oc[a] == OC_OK) {
			ok++;
			ok_missing += con.times[a] == 0;
		} else if (con.times[a]) {
			delivered_not_ok++;
		}
		twice += con.times[a] > 1;
	}
	const u64 reserved = sw(rs, SW_RESERVED), enq = sw(rs, SW_ENQUEUED),
		  full = sw(rs, SW_DROP_FULL), closed = sw(rs, SW_DROP_CLOSED),
		  lost = sw(rs, SW_LOST_PENDING_AT_EXIT),
		  exit_full = sw(rs, SW_DROP_EXIT_QUEUE_FULL);
	INFO("attempts " << attempts << " OK " << ok << " RESERVED " << reserved
			 << " ENQUEUED " << enq << " CONSUMED "
			 << sw(rs, SW_CONSUMED) << " DROP_FULL " << full
			 << " DROP_CLOSED " << closed << " HELD "
			 << sw(rs, SW_HELD_PASSES) << " exit drops " << exit_full
			 << " lost " << lost << " deliveries "
			 << sw(rs, SW_DELIVERIES) << " records " << con.records
			 << " (during the run " << during << ", late "
			 << con.late << ")");
	if (failing) {
		// the reader failed halfway: no further pass, no exit passes
		// (what the device held is declared, not counted); every record
		// that came is one OK attempt's, once and whole
		CHECK(sw(rs, SW_READER_STATE) == RD_FAILED_QUERY);
		CHECK(sw(rs, SW_EXIT_DELIVERY) == 0);
		CHECK(sw(rs, SW_STATE) == ST_EXITED);
		CHECK(sw(rs, SW_OWNER_PID) == 0);
		CHECK(con.records == enq);
		CHECK(sw(rs, SW_CONSUMED) == enq);
		CHECK(enq > 0);
		CHECK(twice == 0);
		CHECK(delivered_not_ok == 0);
		CHECK(con.torn == 0);
		CHECK(con.unknown == 0);
		return;
	}
	// every attempt in exactly one term (ID1)
	CHECK(sw(rs, SW_ATTEMPTS) == attempts);
	CHECK(sw(rs, SW_OPEN) == 0);
	CHECK(attempts == reserved + full + closed + sw(rs, SW_DROP_SIZE) +
				  sw(rs, SW_DROP_ALIGN) +
				  sw(rs, SW_DROP_UNROUTED));
	// every reservation enqueued, or counted at exit
	CHECK(sw(rs, SW_PENDING) == 0);
	CHECK(sw(rs, SW_DROP_NO_ROOM) == 0);
	CHECK(reserved == enq + exit_full + lost);
	CHECK(sw(rs, SW_CONSUMED) == enq);
	CHECK(con.records == enq);
	// the records: every OK attempt's once and whole, nothing else
	CHECK(ok == reserved);
	CHECK(ok_missing == exit_full + lost);
	CHECK(twice == 0);
	CHECK(delivered_not_ok == 0);
	CHECK(con.torn == 0);
	CHECK(con.unknown == 0);
	CHECK(con.out_of_order == 0);
	CHECK(lost == (never ? 1u : 0u));
	// a stalled writer's record, taken by a rescan: LATE
	CHECK(con.late == (stall ? 1u : 0u));
	// a pending buffer holds the shard in row B, not H (the queue has
	// room): no held pass
	if (stall || never)
		CHECK(sw(rs, SW_HELD_PASSES) == 0);
	// the hand-over and the reader
	CHECK(sw(rs, SW_FAULTS) == 0);
	CHECK(sw(rs, SW_UNACCOUNTED_MAX) == 0);
	CHECK(sw(rs, SW_READER_STATE) == RD_RUNNING);
	CHECK(sw(rs, SW_EXIT_DELIVERY) == 1);
	CHECK(sw(rs, SW_STATE) == ST_EXITED);
	CHECK(sw(rs, SW_OWNER_PID) == 0);
	CHECK(sw(rs, SW_PRODUCERS_REFUSED) == 0);
	if (consumer_present) {
		CHECK(during > 0); // delivered while the writers ran
		CHECK(exit_full == 0);
	} else {
		// the queue held two buffers; the rest was refused at the
		// hint or counted at exit
		CHECK(sw(rs, SW_HELD_PASSES) > 0);
		CHECK(full > 0);
		CHECK(enq <= rs->queue_entries());
	}
}
} // namespace

TEST_CASE("Record stream delivery on the GPU: every attempt counted once "
	  "and every OK record delivered once",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	SECTION("a consumer during the run")
	{
		owner_run("present", "a-owner", true);
	}
	SECTION("no consumer until the producer exited (exit())")
	{
		owner_run("absent", "a-owner-exit", false);
	}
	SECTION("a writer stalled between W3 and W4, released")
	{
		owner_run("stall", "a-owner-stall", true);
	}
	SECTION("a writer stalled between W3 and W4, never released")
	{
		owner_run("never", "a-owner-never", true);
	}
}

TEST_CASE("Record stream delivery on the GPU: a second process counts into "
	  "the map-level words",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	stream_segment seg("two");
	auto *rs = stream_impl();
	REQUIRE(rs != nullptr);
	const std::string out = temp_path("two"), hold = temp_path("hold");
	unlink(hold.c_str());
	spawned a = spawn("a-owner", { { OUT_ENV, out }, { HOLD_ENV, hold } });
	// the owner holds the claim before the second process starts
	const auto end = std::chrono::steady_clock::now() +
			 std::chrono::seconds(60);
	while (sw(rs, SW_OWNER_PID) != (u64)a.pid && !a.done &&
	       std::chrono::steady_clock::now() < end) {
		usleep(5000);
		step(a);
	}
	REQUIRE(sw(rs, SW_OWNER_PID) == (u64)a.pid);
	consumer con;
	con.slot = rs->slot_bytes();
	con.times.assign(1024ull * 200, 0);
	// a second process, then a third whose reader fails, while the owner
	// holds the claim
	spawned b = spawn("a-noring", {});
	while (!b.done && std::chrono::steady_clock::now() < end) {
		con.poll_once(50);
		step(a);
		step(b);
	}
	spawned c = spawn("a-noring-fail", {});
	while (!c.done && std::chrono::steady_clock::now() < end) {
		con.poll_once(50);
		step(a);
		step(c);
	}
	{
		FILE *f = fopen(hold.c_str(), "w");
		if (f)
			fclose(f);
	}
	while (!a.done && std::chrono::steady_clock::now() < end) {
		con.poll_once(50);
		step(a);
	}
	kill_child(a);
	kill_child(b);
	kill_child(c);
	unlink(out.c_str());
	unlink(hold.c_str());
	INFO("owner: " << a.output << "second: " << b.output
		       << "third: " << c.output);
	CHECK(a.status == 0);
	CHECK(b.status == 0);
	CHECK(c.status == 0);
	// the second process's counts, each in its own map-level word; the
	// third's never arrived (its reader failed)
	CHECK(sw(rs, SW_DROP_NORING) == 4096);
	CHECK(sw(rs, SW_NORING_SIZE) == 4096 / 16);
	CHECK(sw(rs, SW_NORING_ALIGN) == 4096 / 8);
	CHECK(sw(rs, SW_NORING_UNROUTED) == 4096 / 32);
	// the third's failure is its own: the owner's reader kept running
	CHECK(sw(rs, SW_READER_STATE) == RD_RUNNING);
	CHECK(sw(rs, SW_EXIT_DELIVERY) == 1);
	// the owner's words are its own
	CHECK(sw(rs, SW_DROP_SIZE) == 0);
	CHECK(sw(rs, SW_ATTEMPTS) == 1024ull * 200);
	CHECK(sw(rs, SW_PRODUCERS_REFUSED) == 0);
	CHECK(sw(rs, SW_STATE) == ST_EXITED);
}

TEST_CASE("Record stream delivery on the GPU: a refused staging leaves the "
	  "claim free",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	stream_segment seg("refused");
	auto *rs = stream_impl();
	REQUIRE(rs != nullptr);
	spawned c = spawn("a-refused", {});
	const auto end = std::chrono::steady_clock::now() +
			 std::chrono::seconds(60);
	while (!c.done && std::chrono::steady_clock::now() < end) {
		usleep(10000);
		step(c);
	}
	kill_child(c);
	INFO(c.output);
	CHECK(c.status == 0);
	CHECK(sw(rs, SW_PRODUCERS_REFUSED) == 1);
	// refused before its claim: the owner's words untouched
	CHECK(sw(rs, SW_OWNER_PID) == 0);
	CHECK(sw(rs, SW_STATE) == ST_NONE);
	CHECK(sw(rs, SW_DELIVERIES) == 0);
	// the next process may claim it
	u64 seed = 0;
	CHECK(rs->claim_producer((u64)getpid(), &seed));
	CHECK(seed == 1);
}

TEST_CASE("Record stream delivery on the GPU: a new owner's epochs follow "
	  "the last owner's",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	stream_segment seg("owners");
	auto *rs = stream_impl();
	REQUIRE(rs != nullptr);
	consumer con;
	con.slot = rs->slot_bytes();
	con.times.assign(1024ull * 200, 0);
	u64 first_epoch_max = 0;
	for (int run = 0; run < 2; run++) {
		INFO("owner " << run);
		spawned c = spawn("a-owner", {});
		const auto end = std::chrono::steady_clock::now() +
				 std::chrono::seconds(90);
		while (!c.done && std::chrono::steady_clock::now() < end) {
			con.poll_once(50);
			step(c);
		}
		kill_child(c);
		INFO(c.output);
		CHECK(c.status == 0);
		for (int k = 0; k < 4; k++)
			con.poll_once(0);
		if (run == 0)
			first_epoch_max = con.last_key >> 24;
	}
	// the second owner's records come after the first's: (epoch, index)
	// keeps rising across owners
	CHECK(con.out_of_order == 0);
	CHECK(con.last_key >> 24 > first_epoch_max);
	CHECK(con.records == sw(rs, SW_ENQUEUED));
	CHECK(sw(rs, SW_ATTEMPTS) == 2 * 1024ull * 200);
	CHECK(sw(rs, SW_STATE) == ST_EXITED);
}

TEST_CASE("Record stream output calls routed by the pass run on the GPU",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const auto &c : ROUTED) {
		SECTION(c.name)
		{
			check_child(c.name, std::chrono::seconds(60));
		}
	}
}

TEST_CASE("Record stream delivery on the GPU: a failed reader stops its "
	  "passes",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	owner_run("fail", "a-owner-fail", true);
}

TEST_CASE("Record stream delivery on the GPU: one process owning two maps",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	stream_segment seg("twomaps", true);
	auto *ra = stream_impl(STREAM_FD), *rb = stream_impl(STREAM_FD + 1);
	REQUIRE(ra != nullptr);
	REQUIRE(rb != nullptr);
	spawned c = spawn("a-two-maps", {});
	consumer ca, cb;
	ca.slot = ra->slot_bytes();
	cb.slot = rb->slot_bytes();
	const u64 attempts = 1024ull * 200;
	ca.times.assign(attempts, 0);
	cb.times.assign(attempts, 0);
	auto poll_both = [&](int timeout_ms) {
		REQUIRE(bpftime_poll_gpu_stream(STREAM_FD, &ca, consumer::cb, 0,
						timeout_ms) >= 0);
		REQUIRE(bpftime_poll_gpu_stream(STREAM_FD + 1, &cb, consumer::cb,
						0, timeout_ms) >= 0);
	};
	const auto end = std::chrono::steady_clock::now() +
			 std::chrono::seconds(90);
	while (!c.done && std::chrono::steady_clock::now() < end) {
		poll_both(25);
		step(c);
	}
	kill_child(c);
	for (int k = 0; k < 4; k++)
		poll_both(0);
	INFO(c.output);
	CHECK(c.status == 0);
	u64 twice = 0, both = 0;
	for (u64 a = 0; a < attempts; a++) {
		twice += ca.times[a] > 1 || cb.times[a] > 1;
		both += ca.times[a] && cb.times[a];
	}
	CHECK(twice == 0);
	CHECK(both == 0); // an attempt's record in one map only
	for (int fd : { STREAM_FD, STREAM_FD + 1 }) {
		INFO("map " << fd);
		auto &con = fd == STREAM_FD ? ca : cb;
		auto *rs = fd == STREAM_FD ? ra : rb;
		CHECK(sw(rs, SW_ATTEMPTS, fd) == attempts / 2);
		CHECK(sw(rs, SW_ENQUEUED, fd) == con.records);
		CHECK(sw(rs, SW_CONSUMED, fd) == con.records);
		CHECK(sw(rs, SW_RESERVED, fd) ==
		      con.records + sw(rs, SW_DROP_EXIT_QUEUE_FULL, fd) +
			      sw(rs, SW_LOST_PENDING_AT_EXIT, fd));
		CHECK(con.records > 0);
		CHECK(con.torn == 0);
		CHECK(con.unknown == 0);
		CHECK(con.out_of_order == 0);
		CHECK(sw(rs, SW_EXIT_DELIVERY, fd) == 1);
		CHECK(sw(rs, SW_STATE, fd) == ST_EXITED);
		CHECK(sw(rs, SW_READER_STATE, fd) == RD_RUNNING);
	}
}

TEST_CASE("Record stream delivery on the GPU: a map registered in another "
	  "context is refused",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	stream_segment seg("otherctx", true);
	auto *ra = stream_impl(STREAM_FD), *rb = stream_impl(STREAM_FD + 1);
	REQUIRE(ra != nullptr);
	REQUIRE(rb != nullptr);
	spawned c = spawn("a-other-ctx", {});
	const auto end = std::chrono::steady_clock::now() +
			 std::chrono::seconds(60);
	while (!c.done && std::chrono::steady_clock::now() < end) {
		usleep(10000);
		step(c);
	}
	kill_child(c);
	INFO(c.output);
	CHECK(c.status == 0);
	CHECK(sw(ra, SW_STATE, STREAM_FD) == ST_EXITED);
	CHECK(sw(ra, SW_PRODUCERS_REFUSED, STREAM_FD) == 0);
	CHECK(sw(rb, SW_PRODUCERS_REFUSED, STREAM_FD + 1) == 1);
	CHECK(sw(rb, SW_OWNER_PID, STREAM_FD + 1) == 0);
	CHECK(sw(rb, SW_STATE, STREAM_FD + 1) == ST_NONE);
}

TEST_CASE("Record stream delivery on the GPU: passes every 20 ms while the "
	  "counts change on a held shard",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	stream_segment seg("busy");
	spawned c = spawn("a-busy", { { ABSENT_ENV, "1" } });
	const auto end = std::chrono::steady_clock::now() +
			 std::chrono::seconds(60);
	while (!c.done && std::chrono::steady_clock::now() < end) {
		usleep(10000);
		step(c);
	}
	kill_child(c);
	INFO(c.output);
	CHECK(c.status == 0);
}

TEST_CASE("Record stream delivery on the GPU: the guard counts a pass's CPU "
	  "work, not a held launch call",
	  "[gpu-recstream-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *w : { "a-hold-sleep", "a-hold-spin",
			       "a-hold-sleep-wall" }) {
		stream_segment seg(w);
		spawned c = spawn(w, { { ABSENT_ENV, "1" } });
		const auto end = std::chrono::steady_clock::now() +
				 std::chrono::seconds(60);
		while (!c.done && std::chrono::steady_clock::now() < end) {
			usleep(10000);
			step(c);
		}
		kill_child(c);
		INFO(w << ": " << c.output);
		CHECK(c.status == 0);
	}
}
