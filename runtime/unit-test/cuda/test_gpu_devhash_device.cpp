// GPU tests of the device hash map's functions (1533; plan results
// gpu/hash-build-plan-20261127, step S3): round two's stress runs and
// controls (results gpu/hash-round2-20261127, c5) on the shipped functions
// (attach/nv_attach_impl/devhash/devhash.cu, as devhash_ptx.h and the test
// modules of devhash_test_ptx.h), and the trampoline's 1533 branches.
//
// Every stress configuration runs in its own process (this binary, exec'd
// with a hidden tag) under a total deadline: a hung kernel cannot be stopped
// from inside a process, and the CUDA state of one run must not reach the
// next. The parent reads the child's exit status: 0 when the configuration
// met what it expects (no violation for the protocol; the named violation
// for a control). Skipped without a GPU.
#include "cuda_test_support.hpp"
#include "devhash_ptx.h"
#include "devhash_test_ptx.h"
#include "bpf_map/gpu/nv_gpu_device_hash_map.hpp"
#include "bpf_map/gpu/nv_gpu_model_maps.hpp"
#include "nv_thread_local_routing.hpp"
#include "nv_attach_impl.hpp"
#include "nv_attach_private_data.hpp"
#include <stdexcept>
#include "trampoline/gpu_devhash_layout.h"
#include "bpf_attach_ctx.hpp"
#include "bpf_map/array_map_binding.hpp"
#include "bpftime_config.hpp"
#include "bpftime_shm.hpp"
#include "bpftime_shm_internal.hpp"
#include "handler/map_handler.hpp"
#include "probed_launch_activity.hpp"
#include <linux/bpf.h>
#include <fcntl.h>
#include <atomic>
#include <optional>
#include <thread>
#include <utility>
#include <boost/interprocess/managed_shared_memory.hpp>
#include <array>
#include <chrono>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

using namespace bpftime;
using namespace bpftime_devhash;
using namespace boost::interprocess;
using cuda_test::counting_host;
using cuda_test::device_buffer;
using cuda_test::use_primary_context;

namespace
{
typedef uint64_t u64;
typedef uint32_t u32;
constexpr u64 SHARDS = 256; // pow2(SMs) x 32 on the Orin (8 SMs)
constexpr u32 BLOCK = 256;

// as devhash.cu and devhash_harness.cu number them
enum : u32 {
	OC_NONE = 0,
	OC_HIT = 1,
	OC_WON = 2,
	OC_EEXIST_LIVE = 3,
	OC_EEXIST_WAITED = 4,
	OC_EEXIST_UNSTABLE = 5,
	OC_E2BIG = 6,
	OC_ANOM_ROW = 8,
	OC_EINVAL = 9,
	OC_FLAG_THEN_NULL = 0x10,
};
enum : u32 {
	D_KEY_CHANGED = 0,
	D_ROW_OVERFLOW,
	D_REFUSED_PUBLISHED,
	D_NEXT_ROW,
	D_GIVEBACK,
	D_LOST_SAME,
	D_LOST_OTHER,
	D_WAITS,
	D_E2BIG_PRECHECK,
	D_PRECHECK_SLOT_TAKEN,
	D_E2BIG_SAW_REFUSED,
	D_E2BIG_AFTER_ADD,
	D_E2BIG_FULLDIR,
	D_WAIT_MAX_NS,
	D_WALK_SAW_CLAIMING,
	D_N
};
enum : u32 {
	H_BLOCKS_DONE = 0,
	H_EEXIST_THEN_NULL,
	H_UNSTABLE_THEN_NULL,
	R_POLLS,
	R_LIVE_CHECKS,
	R_ZERO_SUM,
	R_DECREASE,
	R_TRANSITIONS,
	R_TIMED_OUT,
	R_TRANSITION_SUM_MIN,
	H_WORDS
};
// devhash_harness.cu's params
struct harness_params {
	u64 block;
	u64 max_entries, shards;
	u64 hctl;
	u64 eexist, e2big, unstable;
	u64 outcomes;
	u32 n_threads, nkeys;
	u32 key_mul, key_add;
};

enum {
	V_TWO_SLOTS = 0,
	V_LIVE_GT_MAX,
	V_LIVE_COUNT,
	V_LEFT_CLAIMING,
	V_KEY_SUM,
	V_TOTAL_SUM,
	V_GARBAGE,
	V_ROW_DUP,
	V_ROW_RANGE,
	V_BOOKKEEPING,
	V_WINNERS,
	V_TALLY,
	V_EEXIST_THEN_NULL,
	V_CHAIN,
	V_ORPHAN,
	V_ANOM,
	V_READER_ZERO,
	V_READER_DECREASE,
	V_KEY_CHANGED,
	V_E2BIG_WITH_ROOM,
	V_E2BIG_LIVE_KEY,
	V_EEXIST_NOT_LIVE,
	V_N
};
const char *vname[V_N] = { "key_in_two_slots",	   "live_gt_max",
			   "live_ne_expected",	   "left_claiming",
			   "key_sum_mismatch",	   "total_sum_mismatch",
			   "garbage_header",	   "row_in_two_headers",
			   "row_out_of_range",	   "bookkeeping",
			   "winners_ne_1",	   "tally_ne_counter",
			   "eexist_then_null",	   "probe_chain_gap",
			   "orphan_adds",	   "anomaly",
			   "reader_zero_sum",	   "reader_decrease",
			   "key_changed",	   "e2big_with_room",
			   "e2big_on_live_key",	   "eexist_on_key_not_live" };

enum class seeding { none, prefill, takeover };

struct stress_config {
	const char *name;
	const char *ptx;
	bool test_build; // an outcome channel and diagnostics
	int fault; // 0, or the control's number
	u32 max_entries, keys; // keys 0: one per thread
	u32 trials, launches, threads;
	bool reader;
	seeding seed;
	int opaque_key; // >= 0: opaque slots on that key's path (one key)
	int expect; // -1: no violation; else the violation kind expected
};

const stress_config CONFIGS[] = {
	// S3.1: round two's runs
	{ "a", DEVHASH_TEST_PTX_TEST, true, 0, 128, 64, 51, 10, 1000000, false,
	  seeding::none, -1, -1 },
	{ "b", DEVHASH_TEST_PTX_TEST, true, 0, 64, 64, 51, 10, 1000000, false,
	  seeding::none, -1, -1 },
	{ "c", DEVHASH_TEST_PTX_TEST, true, 0, 48, 64, 51, 10, 1000000, false,
	  seeding::none, -1, -1 },
	{ "e", DEVHASH_TEST_PTX_TEST, true, 0, 1024, 0, 6, 10, 1000000, false,
	  seeding::none, -1, -1 },
	{ "g", DEVHASH_TEST_PTX_WAIT0, true, 0, 128, 64, 51, 10, 1000000,
	  false, seeding::none, -1, -1 },
	{ "h", DEVHASH_TEST_PTX_TEST, true, 0, 128, 64, 51, 10, 1000000, true,
	  seeding::none, -1, -1 },
	// S3.2, S3.3: run d on S2's images
	{ "d-image", DEVHASH_TEST_PTX_TEST, true, 0, 128, 64, 51, 10, 1000000,
	  false, seeding::prefill, -1, -1 },
	{ "d-takeover", DEVHASH_TEST_PTX_TEST, true, 0, 128, 64, 51, 10,
	  1000000, false, seeding::takeover, -1, -1 },
	// S3.4: the controls, each must fail the check round two names
	{ "ctl1", DEVHASH_TEST_PTX_FAULT1, true, 1, 128, 64, 201, 10, 1000000,
	  false, seeding::none, -1, V_WINNERS },
	{ "ctl2", DEVHASH_TEST_PTX_FAULT2, true, 2, 48, 64, 201, 10, 1000000,
	  false, seeding::none, -1, V_LIVE_GT_MAX },
	// control 5 at 16 keys and max 16: more threads per key when the map
	// fills. At 64 and 64 (round two's run) it fired in 2 of 201 trials on
	// this build (a miss in about 1 of 8 runs); at 16, 35 of 201; at 8, 27.
	{ "ctl5", DEVHASH_TEST_PTX_FAULT5, true, 5, 16, 16, 201, 10, 1000000,
	  false, seeding::none, -1, V_E2BIG_LIVE_KEY },
	{ "ctl6", DEVHASH_TEST_PTX_FAULT6, true, 6, 128, 64, 201, 10, 1000000,
	  false, seeding::none, -1, V_E2BIG_WITH_ROOM },
	// S3.5: the shipped build, checks without the outcome channel; and
	// those checks see control 6
	{ "shipped-a", DEVHASH_TEST_PTX_SHIPPED, false, 0, 128, 64, 51, 10,
	  1000000, false, seeding::none, -1, -1 },
	{ "shipped-b", DEVHASH_TEST_PTX_SHIPPED, false, 0, 64, 64, 51, 10,
	  1000000, false, seeding::none, -1, -1 },
	{ "shipped-checks-ctl6", DEVHASH_TEST_PTX_SHIPPEDFAULT6, false, 6, 128, 64,
	  51, 10, 1000000, false, seeding::none, -1, V_E2BIG_WITH_ROOM },
	// S3.6: termination, one key per thread at max 48 (the directory fills)
	{ "f", DEVHASH_TEST_PTX_TEST, true, 0, 48, 0, 6, 10, 1000000, false,
	  seeding::none, -1, -1 },
	// S3.8: opaque slots on the path of key 0 and of key 1000
	{ "opaque-0", DEVHASH_TEST_PTX_TEST, true, 0, 64, 1, 3, 2, 4096, false,
	  seeding::none, 0, -1 },
	{ "opaque-1000", DEVHASH_TEST_PTX_TEST, true, 0, 64, 1, 3, 2, 4096,
	  false, seeding::none, 1000, -1 },
};

const stress_config *find_config(const std::string &name)
{
	for (auto &c : CONFIGS)
		if (name == c.name)
			return &c;
	return nullptr;
}

u64 splitmix64(u64 x)
{
	x += 0x9E3779B97F4A7C15ull;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
	return x ^ (x >> 31);
}
u32 keyidx_of_tid(u32 tid, u32 nkeys, u32 n_threads)
{
	if (nkeys == n_threads)
		return tid;
	return (u32)(((u64)(tid * 2654435761u) * nkeys) >> 32);
}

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

CUmodule load_module(const std::string &ptx)
{
	CUmodule m;
	char log[16384] = {};
	CUjit_option opts[] = { CU_JIT_ERROR_LOG_BUFFER,
				CU_JIT_ERROR_LOG_BUFFER_SIZE_BYTES };
	void *vals[] = { log, (void *)(uintptr_t)sizeof(log) };
	const CUresult r = cuModuleLoadDataEx(&m, ptx.c_str(), 2, opts, vals);
	if (r != CUDA_SUCCESS) {
		printf("module load failed (%d): %s\n", (int)r, log);
		fflush(stdout);
		_exit(91);
	}
	return m;
}

// The image a device copy starts from, made by S2's code (CPU object in a
// scratch segment): the agent's first copy of a prefilled table, or a
// takeover's image of a delivered mirror.
struct seeded_image {
	devhash_image img;
	std::vector<char> prefilled; // per key index
	std::vector<u64> seeded; // per key index: value seeded
	u64 live = 0;
};

seeded_image make_image(const stress_config &c, u32 nkeys, u32 key_mul,
			u32 key_add)
{
	seeded_image s;
	s.prefilled.assign(nkeys, 0);
	s.seeded.assign(nkeys, 0);
	const std::string name =
		"bpftime-devhash-gpu-seed-" + std::to_string(getpid());
	shared_memory_object::remove(name.c_str());
	managed_shared_memory seg(create_only, name.c_str(), 64 << 20);
	auto *map = seg.construct<nv_gpu_device_hash_map_impl>(
		anonymous_instance)(seg, c.max_entries);
	auto key_at = [&](u32 j) { return j * key_mul + key_add; };
	if (c.seed == seeding::prefill) {
		// 16 keys, j = 4p, value 5: the loader's prefill
		for (u32 p = 0; p < 16; p++) {
			const u32 j = (4 * p) % nkeys, k = key_at(j);
			const u64 v = 5;
			if (map->elem_update(&k, &v, 1 /*BPF_NOEXIST*/) != 0) {
				printf("prefill failed\n");
				_exit(92);
			}
			s.prefilled[j] = 1;
			s.seeded[j] = 5;
		}
		if (!map->seal_and_build(s.img)) {
			printf("image failed\n");
			_exit(93);
		}
	} else {
		// a mirror delivered by a dead owner: 16 keys live (j = 4p,
		// value 5) in rows 1..16, and key index 1 claiming (a claim
		// that died after taking row 0: a gap in the rows)
		devhash_image empty;
		if (!map->seal_and_build(empty)) {
			printf("seal failed\n");
			_exit(94);
		}
		map->seed_mirror(empty);
		map->publish_device_phase();
		const layout l = layout_for(c.max_entries, SHARDS);
		const staging_layout st = staging_for(c.max_entries);
		std::vector<uint8_t> buf(st.total, 0);
		std::vector<u64> hdr(l.slots, 0), val(l.slots, 0);
		auto place = [&](u32 k, u64 h, u64 v) {
			u64 i = home_slot(k, l.log_slots);
			while (hdr[i])
				i = (i + 1) & (l.slots - 1);
			hdr[i] = h;
			val[i] = v;
		};
		place(key_at(1), make_header(key_at(1), 0, ST_CLAIMING), 0);
		for (u32 p = 0; p < 16; p++) {
			const u32 j = (4 * p) % nkeys;
			place(key_at(j), make_header(key_at(j), p + 1, ST_LIVE),
			      5);
			s.prefilled[j] = 1;
			s.seeded[j] = 5;
		}
		for (u64 i = 0; i < l.slots; i++) {
			std::memcpy(&buf[staging_header_offset(i)], &hdr[i], 8);
			std::memcpy(&buf[staging_value_offset(i)], &val[i], 8);
		}
		const u64 count = 17;
		std::memcpy(&buf[st.count], &count, 8);
		map->apply_delivery(buf.data());
		map->finish_delivery();
		s.img = map->takeover_image();
	}
	for (u64 h : s.img.headers)
		s.live += state_of(h) == ST_LIVE;
	seg.destroy_ptr(map);
	shared_memory_object::remove(name.c_str());
	return s;
}

struct totals {
	u64 trials = 0, trials_with_violation = 0;
	u64 viol[V_N] = {};
	u64 e2big = 0, eexist = 0, unstable = 0, then_null_unstable = 0;
	u64 refused_max = 0, live_min = ~0ull, live_max = 0;
	u64 reader_live = 0, reader_min_transition = ~0ull;
	u64 counter_unstable_e2big = 0, counter_lookup_fullwalk = 0;
};

// One configuration, in this (child) process. Returns 0 when it met its
// expectation.
int run_stress(const stress_config &c)
{
	if (!use_primary_context()) {
		printf("no GPU\n");
		return 0;
	}
	const u32 n_threads = c.threads;
	const u32 nkeys = c.keys ? c.keys : n_threads;
	const layout l = layout_for(c.max_entries, SHARDS);
	const u32 grid = (n_threads + BLOCK - 1) / BLOCK;
	CUmodule mod = load_module(c.ptx);
	CUfunction k_ops, k_reader;
	CK(cuModuleGetFunction(&k_ops, mod, "devhash_k_ops"));
	CK(cuModuleGetFunction(&k_reader, mod, "devhash_k_reader"));
	CUstream s_ops, s_reader;
	CK(cuStreamCreate(&s_ops, CU_STREAM_NON_BLOCKING));
	CK(cuStreamCreate(&s_reader, CU_STREAM_NON_BLOCKING));
	CUdeviceptr d_block, d_eex, d_e2b, d_uns, d_out, d_hctl;
	CK(cuMemAlloc(&d_block, l.total));
	CK(cuMemAlloc(&d_eex, 8ull * nkeys));
	CK(cuMemAlloc(&d_e2b, 8ull * nkeys));
	CK(cuMemAlloc(&d_uns, 8ull * nkeys));
	CK(cuMemAlloc(&d_out, (size_t)c.launches * n_threads));
	CK(cuMemAlloc(&d_hctl, 8ull * H_WORDS));
	std::vector<u64> attempts(nkeys, 0), per_launch(nkeys, 0);
	for (u32 t = 0; t < n_threads; t++)
		per_launch[keyidx_of_tid(t, nkeys, n_threads)]++;
	u64 keys_used = 0;
	for (u32 j = 0; j < nkeys; j++) {
		attempts[j] = per_launch[j] * c.launches;
		keys_used += per_launch[j] != 0;
	}
	const u64 expect_live =
		keys_used < c.max_entries ? keys_used : c.max_entries;
	std::vector<u64> block(l.total / 8), eex(nkeys), e2b(nkeys), uns(nkeys),
		hctl(H_WORDS);
	std::vector<unsigned char> outc((size_t)c.launches * n_threads);
	std::vector<u64> outcome_addr(c.launches);
	totals G;
	for (u32 tr = 0; tr < c.trials; tr++) {
		// the key set: round two's on trial 0, then another per trial
		u32 key_mul = 7919u, key_add = 1000u;
		if (tr > 0) {
			key_mul = (u32)splitmix64(tr * 2 + 1) | 1u;
			key_add = (u32)splitmix64(tr * 2 + 2);
		}
		if (c.opaque_key >= 0) {
			key_mul = 0;
			key_add = (u32)c.opaque_key;
		}
		auto key_at = [&](u32 j) { return j * key_mul + key_add; };
		std::unordered_map<u32, u32> index_of;
		index_of.reserve(nkeys * 2);
		for (u32 j = 0; j < nkeys; j++)
			index_of.emplace(key_at(j), j);
		auto jidx = [&](u32 k) -> int {
			auto it = index_of.find(k);
			return it == index_of.end() ? -1 : (int)it->second;
		};
		CK(cuMemsetD8(d_block, 0, l.total));
		CK(cuMemsetD8(d_eex, 0, 8ull * nkeys));
		CK(cuMemsetD8(d_e2b, 0, 8ull * nkeys));
		CK(cuMemsetD8(d_uns, 0, 8ull * nkeys));
		CK(cuMemsetD8(d_out, 0, (size_t)c.launches * n_threads));
		CK(cuMemsetD8(d_hctl, 0, 8ull * H_WORDS));
		const u64 ones = ~0ull;
		CK(cuMemcpyHtoD(d_hctl + 8ull * R_TRANSITION_SUM_MIN, &ones, 8));
		// seeding
		seeded_image seed;
		seed.prefilled.assign(nkeys, 0);
		seed.seeded.assign(nkeys, 0);
		u64 seed_count = 0;
		if (c.seed != seeding::none) {
			seed = make_image(c, nkeys, key_mul, key_add);
			std::vector<u64> dir(l.slots);
			for (u64 i = 0; i < l.slots; i++) {
				dir[i] = seed.img.headers[i];
				if (state_of(dir[i]) == ST_LIVE) {
					const u64 v = seed.img.values[i];
					CK(cuMemcpyHtoD(
						d_block + value_offset(
								  l, row_of(dir[i]),
								  0),
						&v, 8));
				}
			}
			CK(cuMemcpyHtoD(d_block + l.dir, dir.data(), 8 * l.slots));
			seed_count = seed.img.count;
			CK(cuMemcpyHtoD(d_block + ctl_offset(CTL_COUNT),
					&seed_count, 8));
		}
		if (c.opaque_key >= 0) {
			// three opaque slots from the key's home
			const u32 h = home_slot((u32)c.opaque_key, l.log_slots);
			for (u32 i = 0; i < 3; i++) {
				const u64 w = OPAQUE_WORD;
				CK(cuMemcpyHtoD(d_block + slot_offset(
								  l, (h + i) &
									     (l.slots -
									      1)),
						&w, 8));
			}
		}
		CK(cuCtxSynchronize());
		harness_params P{};
		P.block = d_block;
		P.max_entries = c.max_entries;
		P.shards = SHARDS;
		P.hctl = d_hctl;
		P.eexist = d_eex;
		P.e2big = d_e2b;
		P.unstable = d_uns;
		P.n_threads = n_threads;
		P.nkeys = nkeys;
		P.key_mul = key_mul;
		P.key_add = key_add;
		u64 total_blocks = (u64)grid * c.launches, tmax = 20000000000ull;
		if (c.reader) {
			void *args[] = { &P, &total_blocks, &tmax };
			CK(cuLaunchKernel(k_reader, (u32)((l.slots + 31) / 32), 1,
					  1, 32, 1, 1, 0, s_reader, args,
					  nullptr));
		}
		for (u32 ln = 0; ln < c.launches; ln++) {
			outcome_addr[ln] = d_out + (u64)ln * n_threads;
			if (c.test_build)
				CK(cuMemcpyHtoDAsync(
					d_block + ctl_offset(CTL_TEST_OUTCOMES),
					&outcome_addr[ln], 8, s_ops));
			P.outcomes = outcome_addr[ln];
			void *args[] = { &P };
			CK(cuLaunchKernel(k_ops, grid, 1, 1, BLOCK, 1, 1, 0, s_ops,
					  args, nullptr));
			CK(cuStreamSynchronize(s_ops)); // P and the address live on
		}
		CK(cuCtxSynchronize());
		CK(cuMemcpyDtoH(block.data(), d_block, l.total));
		CK(cuMemcpyDtoH(eex.data(), d_eex, 8ull * nkeys));
		CK(cuMemcpyDtoH(e2b.data(), d_e2b, 8ull * nkeys));
		CK(cuMemcpyDtoH(uns.data(), d_uns, 8ull * nkeys));
		CK(cuMemcpyDtoH(hctl.data(), d_hctl, 8ull * H_WORDS));
		CK(cuMemcpyDtoH(outc.data(), d_out, outc.size()));
		const u64 *ctlw = block.data();
		auto diag = [&](u32 d) { return ctlw[CTL_TEST_DIAG + d]; };
		auto counter = [&](u32 cnt) {
			u64 s = 0;
			for (u64 k = 0; k < SHARDS; k++)
				s += block[counter_offset(l, cnt, (u32)k) / 8];
			return s;
		};
		auto row_sum = [&](u64 row) {
			if (row >= l.r)
				return block[value_offset(l, row, 0) / 8];
			u64 s = 0;
			for (u64 k = 0; k < SHARDS; k++)
				s += block[value_offset(l, row, (u32)k) / 8];
			return s;
		};
		// ------------------------------------------------ checks
		u64 V[V_N] = {};
		std::vector<int> nslots(nkeys, 0);
		std::vector<char> live_of(nkeys, 0);
		std::vector<u64> delivered(nkeys, 0);
		std::vector<int> row_used(c.max_entries, 0);
		u64 nlive = 0, nrefused = 0, nclaiming = 0, seeded_live = 0;
		for (u64 s = 0; s < l.slots; s++) {
			const u64 h = block[(l.dir + 8 * s) / 8];
			const u64 st = state_of(h);
			if (h == 0)
				continue;
			if (h == OPAQUE_WORD)
				continue; // occupied, no key
			if (st == ST_EMPTY || st > ST_REFUSED) {
				V[V_GARBAGE]++;
				continue;
			}
			const u32 k = bpftime_devhash::key_of(h);
			const int j = jidx(k);
			if (j < 0) {
				V[V_GARBAGE]++;
				continue;
			}
			if (++nslots[j] == 2)
				V[V_TWO_SLOTS]++;
			// the probe chain from K's home is non-empty
			for (u64 i = home_slot(k, l.log_slots); i != s;
			     i = (i + 1) & (l.slots - 1))
				if (block[(l.dir + 8 * i) / 8] == 0) {
					V[V_CHAIN]++;
					break;
				}
			if (st == ST_CLAIMING) {
				nclaiming++;
				continue;
			}
			if (st == ST_REFUSED) {
				nrefused++;
				continue;
			}
			nlive++;
			live_of[j] = 1;
			const u64 row = row_of(h);
			if (row >= c.max_entries) {
				V[V_ROW_RANGE]++;
				continue;
			}
			if (row_used[row]++)
				V[V_ROW_DUP]++;
			delivered[j] += row_sum(row);
			if (seed.prefilled[j])
				seeded_live++;
		}
		if (nlive > c.max_entries)
			V[V_LIVE_GT_MAX]++;
		if (nlive != expect_live)
			V[V_LIVE_COUNT]++;
		if (nclaiming)
			V[V_LEFT_CLAIMING]++;
		u64 all_rows = 0, ref_rows = 0;
		for (u64 r = 0; r < c.max_entries; r++) {
			const u64 s = row_sum(r);
			all_rows += s;
			if (row_used[r])
				ref_rows += s;
		}
		if (all_rows != ref_rows)
			V[V_ORPHAN]++;
		const u64 count = ctlw[CTL_COUNT];
		if (c.fault == 0 || c.fault == 2 || c.fault == 5) {
			// every winner adds once to the count
			if (count != seed_count + (nlive - seeded_live) + nrefused)
				V[V_BOOKKEEPING]++;
			if (c.test_build && diag(D_REFUSED_PUBLISHED) != nrefused)
				V[V_BOOKKEEPING]++;
		}
		if (c.fault == 6 && c.test_build && diag(D_NEXT_ROW) != nlive)
			V[V_BOOKKEEPING]++;
		if (c.test_build && diag(D_ROW_OVERFLOW))
			V[V_ANOM]++;
		if (c.test_build && diag(D_KEY_CHANGED))
			V[V_KEY_CHANGED]++;
		// outcome tallies
		std::vector<std::array<u64, 10>> T(nkeys);
		for (auto &a : T)
			a.fill(0);
		for (u32 ln = 0; ln < c.launches; ln++)
			for (u32 t = 0; t < n_threads; t++) {
				const u32 oc = outc[(size_t)ln * n_threads + t];
				u32 b = oc & 0xF;
				T[keyidx_of_tid(t, nkeys, n_threads)][b < 10 ? b : 0]++;
			}
		if (hctl[H_EEXIST_THEN_NULL])
			V[V_EEXIST_THEN_NULL]++;
		u64 tot_att = 0, tot_eex = 0, tot_e2b = 0, tot_uns = 0,
		    tot_del = 0, tot_seed = 0;
		for (u32 j = 0; j < nkeys; j++) {
			const u64 pv = seed.seeded[j];
			const u64 expect = pv + attempts[j] - eex[j] - e2b[j];
			tot_att += attempts[j];
			tot_eex += eex[j];
			tot_e2b += e2b[j];
			tot_uns += uns[j];
			tot_del += delivered[j];
			tot_seed += live_of[j] ? pv : 0;
			if (delivered[j] != expect && live_of[j])
				V[V_KEY_SUM]++;
			const u64 t_eex = T[j][OC_EEXIST_LIVE] +
					  T[j][OC_EEXIST_WAITED] +
					  T[j][OC_EEXIST_UNSTABLE];
			if (t_eex != eex[j] || T[j][OC_E2BIG] != e2b[j] ||
			    T[j][OC_EEXIST_UNSTABLE] != uns[j] ||
			    T[j][OC_NONE] != 0)
				V[V_TALLY]++;
			if (pv + T[j][OC_HIT] + T[j][OC_WON] != delivered[j] &&
			    nslots[j] <= 1 && live_of[j])
				V[V_TALLY]++;
			const u64 want_won =
				(live_of[j] && !seed.prefilled[j]) ? 1 : 0;
			if (T[j][OC_WON] != want_won)
				V[V_WINNERS]++;
			if (e2b[j] && live_of[j])
				V[V_E2BIG_LIVE_KEY]++;
			if (eex[j] > uns[j] && !live_of[j])
				V[V_EEXIST_NOT_LIVE]++;
		}
		if (tot_e2b && (nlive < c.max_entries || keys_used <= c.max_entries))
			V[V_E2BIG_WITH_ROOM]++;
		if (tot_del != tot_seed + tot_att - tot_eex - tot_e2b)
			V[V_TOTAL_SUM]++;
		if (c.reader) {
			if (hctl[R_ZERO_SUM])
				V[V_READER_ZERO]++;
			if (hctl[R_DECREASE])
				V[V_READER_DECREASE]++;
			G.reader_live += hctl[R_LIVE_CHECKS];
			G.reader_min_transition =
				std::min(G.reader_min_transition,
					 hctl[R_TRANSITION_SUM_MIN]);
		}
		u64 nv = 0;
		for (int v = 0; v < V_N; v++) {
			nv += V[v];
			G.viol[v] += V[v] ? 1 : 0; // trials with this kind
		}
		G.trials++;
		G.trials_with_violation += nv ? 1 : 0;
		G.e2big += tot_e2b;
		G.eexist += tot_eex;
		G.unstable += tot_uns;
		G.then_null_unstable += hctl[H_UNSTABLE_THEN_NULL];
		G.refused_max = std::max(G.refused_max, nrefused);
		G.live_min = std::min(G.live_min, nlive);
		G.live_max = std::max(G.live_max, nlive);
		G.counter_unstable_e2big += counter(CNT_UNSTABLE_E2BIG);
		G.counter_lookup_fullwalk += counter(CNT_LOOKUP_FULLWALK);
		// the device's own loss counts agree with the harness's
		if (counter(CNT_EEXIST) != tot_eex ||
		    counter(CNT_E2BIG) != tot_e2b ||
		    (c.test_build &&
		     counter(CNT_UNSTABLE_EEXIST) != tot_uns)) {
			G.viol[V_TALLY]++;
			if (!nv)
				G.trials_with_violation++;
		}
		if (nv && G.trials_with_violation <= 3) {
			printf("trial %u violations:", tr);
			for (int v = 0; v < V_N; v++)
				if (V[v])
					printf(" %s=%" PRIu64, vname[v], V[v]);
			printf(" (live %" PRIu64 " refused %" PRIu64
			       " count %" PRIu64 ")\n",
			       nlive, nrefused, count);
		}
	}
	printf("RESULT %s: trials %" PRIu64 ", with violations %" PRIu64
	       "; E2BIG %" PRIu64 ", EEXIST %" PRIu64 " (unstable %" PRIu64
	       ", unstable then NULL %" PRIu64 "); live %" PRIu64 "-%" PRIu64
	       ", refused max %" PRIu64 "; unstable E2BIG %" PRIu64
	       ", lookup full walks %" PRIu64,
	       c.name, G.trials, G.trials_with_violation, G.e2big, G.eexist,
	       G.unstable, G.then_null_unstable, G.live_min, G.live_max,
	       G.refused_max, G.counter_unstable_e2big,
	       G.counter_lookup_fullwalk);
	if (c.reader)
		printf("; reader live checks %" PRIu64
		       ", smallest sum at a transition %" PRIu64,
		       G.reader_live, G.reader_min_transition);
	printf("\nviolations by kind (trials):");
	for (int v = 0; v < V_N; v++)
		if (G.viol[v])
			printf(" %s=%" PRIu64, vname[v], G.viol[v]);
	printf("\n");
	fflush(stdout);
	if (c.expect < 0)
		return G.trials_with_violation == 0 ? 0 : 1;
	return G.viol[c.expect] > 0 ? 0 : 1;
}

// A directory with no empty slot (all opaque) and the count below
// max_entries: inserts of new keys end, E2BIG counted unstable (S3.7).
int run_full_directory()
{
	if (!use_primary_context())
		return 0;
	const u64 max = 48;
	const layout l = layout_for(max, SHARDS);
	CUmodule mod = load_module(DEVHASH_TEST_PTX_TEST);
	CUfunction k_ops;
	CK(cuModuleGetFunction(&k_ops, mod, "devhash_k_ops"));
	CUdeviceptr d_block, d_eex, d_e2b, d_uns, d_out, d_hctl;
	const u32 n = 512, nkeys = 64;
	CK(cuMemAlloc(&d_block, l.total));
	CK(cuMemsetD8(d_block, 0, l.total));
	std::vector<u64> dir(l.slots, OPAQUE_WORD);
	CK(cuMemcpyHtoD(d_block + l.dir, dir.data(), 8 * l.slots));
	CK(cuMemAlloc(&d_eex, 8 * nkeys));
	CK(cuMemAlloc(&d_e2b, 8 * nkeys));
	CK(cuMemAlloc(&d_uns, 8 * nkeys));
	CK(cuMemAlloc(&d_out, n));
	CK(cuMemAlloc(&d_hctl, 8 * H_WORDS));
	for (auto p : { d_eex, d_e2b, d_uns, d_hctl })
		CK(cuMemsetD8(p, 0, 8 * (p == d_hctl ? H_WORDS : nkeys)));
	harness_params P{ d_block, max,	  SHARDS, d_hctl, d_eex, d_e2b,
			  d_uns,   d_out, n,	  nkeys,  7919u, 1000u };
	void *args[] = { &P };
	CK(cuLaunchKernel(k_ops, n / BLOCK, 1, 1, BLOCK, 1, 1, 0, nullptr, args,
			  nullptr));
	CK(cuCtxSynchronize());
	std::vector<u64> block(l.total / 8), e2b(nkeys);
	CK(cuMemcpyDtoH(block.data(), d_block, l.total));
	CK(cuMemcpyDtoH(e2b.data(), d_e2b, 8 * nkeys));
	u64 tot = 0, unstable = 0, fullwalk = 0;
	for (u64 v : e2b)
		tot += v;
	for (u64 k = 0; k < SHARDS; k++) {
		unstable += block[counter_offset(l, CNT_UNSTABLE_E2BIG, (u32)k) / 8];
		fullwalk +=
			block[counter_offset(l, CNT_INSERT_FULLWALK, (u32)k) / 8];
	}
	printf("RESULT full-directory: E2BIG %" PRIu64 " of %u, unstable E2BIG %" PRIu64
	       ", insert full walks %" PRIu64 "\n",
	       tot, n, unstable, fullwalk);
	fflush(stdout);
	return tot == n && unstable == n && fullwalk == n ? 0 : 1;
}

// The hash snapshot (S4.1) over a hand-built block: every state, rows below
// and at or above r, known shards and counters. Rows of slots that are not
// live hold decoy values the snapshot must not read.
int run_hash_snapshot()
{
	if (!use_primary_context())
		return 0;
	const u64 max = 600; // r = 512: rows 512..599 are single words
	const layout l = layout_for(max, SHARDS);
	const staging_layout st = staging_for(max);
	std::vector<u64> blk(l.total / 8, 0);
	auto row_word = [&](u64 row, u64 shard) -> u64 & {
		return blk[value_offset(l, row, (u32)shard) / 8];
	};
	auto hdr = [&](u64 slot) -> u64 & {
		return blk[slot_offset(l, slot) / 8];
	};
	std::map<u64, u64> want; // slot -> staged value
	// live, sharded row 3: shard s holds s + 1
	hdr(12) = make_header(6, 3, ST_LIVE);
	for (u64 s = 0; s < SHARDS; s++)
		row_word(3, s) = s + 1;
	want[12] = SHARDS * (SHARDS + 1) / 2;
	// live, single row 550
	hdr(13) = make_header(7, 550, ST_LIVE);
	row_word(550, 0) = 12345;
	want[13] = 12345;
	// live key 0, row 4: shard s holds 2
	hdr(16) = make_header(0, 4, ST_LIVE);
	for (u64 s = 0; s < SHARDS; s++)
		row_word(4, s) = 2;
	want[16] = 2 * SHARDS;
	// not live, with decoys in the rows their header names
	hdr(11) = make_header(5, 7, ST_CLAIMING);
	hdr(14) = make_header(8, 9, ST_REFUSED);
	hdr(15) = OPAQUE_WORD; // row 0
	hdr(17) = make_header(9, 2, 6); // no such state
	hdr(18) = make_header(10, 560, ST_CLAIMING); // a single row
	for (u64 row : { 0ull, 2ull, 7ull, 9ull })
		for (u64 s = 0; s < SHARDS; s++)
			row_word(row, s) = 1000;
	row_word(560, 0) = 1000;
	// counters: counter c, shard s holds c * 1000 + s + 1
	for (u32 c = 0; c < NUM_COUNTERS; c++)
		for (u64 s = 0; s < SHARDS; s++)
			blk[counter_offset(l, c, (u32)s) / 8] = c * 1000 + s + 1;
	blk[ctl_offset(CTL_COUNT) / 8] = 77;
	// slack after the block: a snapshot reading a row at or above r as
	// sharded reads zeros there instead of faulting
	const u64 slack = 4ull << 20;
	CUdeviceptr d_block, d_staging;
	CK(cuMemAlloc(&d_block, l.total + slack));
	CK(cuMemsetD8(d_block, 0, l.total + slack));
	CK(cuMemcpyHtoD(d_block, blk.data(), l.total));
	CK(cuMemAlloc(&d_staging, st.total));
	CK(cuMemsetD8(d_staging, 0xee, st.total));
	if (!gpu_model::hash_snapshot_for_test(d_block, max, SHARDS,
					       d_staging)) {
		printf("RESULT hash-snapshot: launch failed\n");
		return 2;
	}
	std::vector<u64> out(st.total / 8);
	CK(cuMemcpyDtoH(out.data(), d_staging, st.total));
	u64 bad_hdr = 0, bad_val = 0;
	for (u64 s = 0; s < l.slots; s++) {
		const u64 h = out[staging_header_offset(s) / 8];
		const u64 v = out[staging_value_offset(s) / 8];
		if (h != hdr(s))
			bad_hdr++;
		const u64 w = want.count(s) ? want[s] : 0;
		if (v != w) {
			if (bad_val < 8)
				printf("slot %" PRIu64 ": value %" PRIu64
				       " want %" PRIu64 "\n",
				       s, v, w);
			bad_val++;
		}
	}
	u64 bad_cnt = 0;
	for (u32 c = 0; c < NUM_COUNTERS; c++) {
		const u64 w = c * 1000 * SHARDS + SHARDS * (SHARDS + 1) / 2;
		if (out[(st.counters + 8 * c) / 8] != w)
			bad_cnt++;
	}
	const u64 count = out[st.count / 8];
	printf("RESULT hash-snapshot: slots %" PRIu64 ", wrong headers %" PRIu64
	       ", wrong values %" PRIu64 ", wrong counters %" PRIu64
	       ", count %" PRIu64 "\n",
	       l.slots, bad_hdr, bad_val, bad_cnt, count);
	fflush(stdout);
	return bad_hdr == 0 && bad_val == 0 && bad_cnt == 0 && count == 77 ? 0 :
									      1;
}

// ---------------------------------------------------- S6: routed calls
// A probe function as llvmbpf emits one (helper calls of map 14 with the
// key on the stack), routed by the pass and loaded, wrapped with the
// trampoline, as a patched module is. Thread i takes keys[i]: out[3 i] is
// the routed lookup's pointer, out[3 i + 1] the walk's own
// (__bpftime_devhash_lookup, from the inserted text), out[3 i + 2] the
// routed update's result (value 1, flags from test_flags).
const char ROUTED_PROBE[] = R"PTX(
.visible .global .align 8 .u64 test_keys;
.visible .global .align 8 .u64 test_out;
.visible .global .align 8 .u64 test_flags;
.visible .global .align 8 .u64 test_base;
.visible .func __retprobe_func__routed_k()
{
	.local .align 8 .b8 	__local_depot0[64];
	.reg .b64 	%SP;
	.reg .b64 	%SPL;
	.reg .pred 	%p<4>;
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
	ld.global.u64 	%rd21, [test_keys];
	shl.b64 	%rd22, %rd20, 2;
	add.u64 	%rd22, %rd21, %rd22;
	ld.u32 	%r5, [%rd22];
	st.u32 	[%rd2+-8], %r5;
	add.s64 	%rd51, %rd2, -8;
	mov.u64 	%rd52, 14;
	{ // callseq 1, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd52;
	.param .b64 param1;
	st.param.b64 	[param1+0], %rd51;
	.param .b64 param2;
	st.param.b64 	[param2+0], %rd40;
	.param .b64 param3;
	st.param.b64 	[param3+0], %rd41;
	.param .b64 param4;
	st.param.b64 	[param4+0], %rd42;
	.param .b64 retval0;
	call.uni (retval0),
	_bpf_helper_ext_0001,
	(
	param0,
	param1,
	param2,
	param3,
	param4
	);
	ld.param.b64 	%rd55, [retval0+0];
	} // callseq 1
	ld.global.u64 	%rd23, [test_out];
	mul.lo.u64 	%rd24, %rd20, 24;
	add.u64 	%rd24, %rd23, %rd24;
	st.u64 	[%rd24], %rd55;
	ld.global.u64 	%rd25, [test_base];
	cvt.u64.u32 	%rd26, %r5;
	mov.u64 	%rd27, ROUTED_MAX;
	mov.u64 	%rd28, ROUTED_SHARDS;
	{
	.param .b64 ra0;
	st.param.b64 	[ra0], %rd25;
	.param .b64 ra1;
	st.param.b64 	[ra1], %rd26;
	.param .b64 ra2;
	st.param.b64 	[ra2], %rd27;
	.param .b64 ra3;
	st.param.b64 	[ra3], %rd28;
	.param .b64 rr;
	call (rr), __bpftime_devhash_lookup, (ra0, ra1, ra2, ra3);
	ld.param.b64 	%rd56, [rr];
	}
	st.u64 	[%rd24+8], %rd56;
	mov.u64 	%rd30, 1;
	st.u64 	[%rd2+-16], %rd30;
	add.s64 	%rd31, %rd2, -16;
	ld.global.u64 	%rd32, [test_flags];
	{ // callseq 2, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd52;
	.param .b64 param1;
	st.param.b64 	[param1+0], %rd51;
	.param .b64 param2;
	st.param.b64 	[param2+0], %rd31;
	.param .b64 param3;
	st.param.b64 	[param3+0], %rd32;
	.param .b64 param4;
	st.param.b64 	[param4+0], %rd42;
	.param .b64 retval0;
	call.uni (retval0),
	_bpf_helper_ext_0002,
	(
	param0,
	param1,
	param2,
	param3,
	param4
	);
	ld.param.b64 	%rd57, [retval0+0];
	} // callseq 2
	st.u64 	[%rd24+16], %rd57;
	ret;
}
.visible .entry routed_k(.param .u64 n)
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
	call __retprobe_func__routed_k;
$L_end:
	ret;
}
)PTX";

// The routed module over a seeded directory (S6, GPU). max_entries 600
// (r = 512: rows 512..599 are single words), every row taken (count = max,
// so a new key's insert is E2BIG); at their homes: live keys, a claiming,
// a refused and an opaque slot (its key live in the next slot), key 0
// live; most other slots empty. Threads: every seeded key, the special
// ones, and absent keys, 10^4 in all.
int run_routed()
{
	if (!use_primary_context())
		return 0;
	const u64 max = 600;
	const layout l = layout_for(max, SHARDS);
	std::vector<u64> blk(l.total / 8, 0);
	auto hdr = [&](u64 s) -> u64 & { return blk[slot_offset(l, s) / 8]; };
	// live keys at their homes, distinct homes, rows 0..max-1 (key 0
	// among them)
	std::vector<u32> live;
	std::set<u64> used;
	u32 claiming_key = 0, refused_key = 0, opaque_key = 0;
	for (u32 k = 0; live.size() < max - 1; k++) {
		const u64 h = home_slot(k, l.log_slots);
		if (used.count(h) || used.count((h + 1) & (l.slots - 1)))
			continue;
		used.insert(h);
		live.push_back(k);
	}
	u64 row = 0;
	for (u32 k : live) {
		hdr(home_slot(k, l.log_slots)) = make_header(k, row, ST_LIVE);
		for (u64 s = 0; s < (row < l.r ? SHARDS : 1); s++)
			blk[value_offset(l, row, (u32)s) / 8] = row * 1000 + s;
		row++;
	}
	// special keys at free homes (the next slot free too)
	auto free_home = [&](u32 from) {
		for (u32 k = from;; k++) {
			const u64 h = home_slot(k, l.log_slots);
			if (!used.count(h) && !used.count((h + 1) & (l.slots - 1)) &&
			    !used.count((h - 1) & (l.slots - 1))) {
				used.insert(h);
				used.insert((h + 1) & (l.slots - 1));
				return k;
			}
		}
	};
	claiming_key = free_home(100000);
	hdr(home_slot(claiming_key, l.log_slots)) =
		make_header(claiming_key, 0, ST_CLAIMING);
	refused_key = free_home(200000);
	hdr(home_slot(refused_key, l.log_slots)) =
		make_header(refused_key, 0, ST_REFUSED);
	opaque_key = free_home(300000);
	{
		const u64 h = home_slot(opaque_key, l.log_slots);
		hdr(h) = OPAQUE_WORD;
		hdr((h + 1) & (l.slots - 1)) =
			make_header(opaque_key, row, ST_LIVE); // the last row
		blk[value_offset(l, row, 0) / 8] = 4242;
		live.push_back(opaque_key);
		row++;
	}
	blk[ctl_offset(CTL_COUNT) / 8] = row; // = max: the map is full
	if (row != max) {
		printf("RESULT routed: seeding made %" PRIu64 " rows\n", row);
		return 3;
	}
	// threads: every live key, the special ones, absent keys
	std::vector<u32> keys(live.begin(), live.end());
	keys.push_back(claiming_key);
	keys.push_back(refused_key);
	for (u32 k = 400000; keys.size() < 10000; k++)
		keys.push_back(k);
	const u64 n = keys.size();
	// the module: routed by the pass, wrapped with the trampoline
	std::string probe = ROUTED_PROBE;
	auto put = [&](const std::string &what, u64 v) {
		const size_t at = probe.find(what);
		probe.replace(at, what.size(), std::to_string(v));
	};
	put("ROUTED_MAX", max);
	put("ROUTED_SHARDS", SHARDS);
	CUdeviceptr d_block, d_keys, d_out;
	CK(cuMemAlloc(&d_block, l.total));
	CK(cuMemcpyHtoD(d_block, blk.data(), l.total));
	attach::hash_map_desc h;
	h.fd = 14;
	h.base = d_block;
	h.max_entries = max;
	h.shards = SHARDS;
	attach::thread_local_routing_stats st;
	std::string routed = attach::route_thread_local_maps(
		".version 7.8\n.target " + cuda_test::device_sm_arch() +
			"\n.address_size 64\n" + probe,
		{ "routed_k" }, {}, 0, &st, {}, { h });
	if (st.hash_lookups != 1 || st.hash_inserts != 1 ||
	    !st.devhash_text_inserted) {
		printf("RESULT routed: not routed (lookups %d, inserts %d)\n",
		       st.hash_lookups, st.hash_inserts);
		return 4;
	}
	// the trampoline brings its own header
	routed.erase(0, routed.find(".address_size 64\n") +
				strlen(".address_size 64\n"));
	cuda_test::test_module mod(routed.c_str());
	CK(cuMemAlloc(&d_keys, 4 * n));
	CK(cuMemcpyHtoD(d_keys, keys.data(), 4 * n));
	CK(cuMemAlloc(&d_out, 24 * n));
	auto set_global = [&](const char *name, u64 v) {
		CUdeviceptr g;
		size_t size;
		CK(cuModuleGetGlobal(&g, &size, mod.module, name));
		CK(cuMemcpyHtoD(g, &v, 8));
	};
	set_global("test_keys", d_keys);
	set_global("test_out", d_out);
	set_global("test_base", d_block);
	int bad = 0;
	for (u64 flags : { 1ull, 0ull }) {
		set_global("test_flags", flags);
		CK(cuMemsetD8(d_out, 0, 24 * n));
		mod.launch("routed_k", (unsigned)((n + 255) / 256), 256, { n });
		std::vector<u64> out(3 * n);
		CK(cuMemcpyDtoH(out.data(), d_out, 24 * n));
		u64 differ = 0, found = 0, wrong_rc = 0;
		std::set<u32> live_set(live.begin(), live.end());
		for (u64 i = 0; i < n; i++) {
			const u64 routed_p = out[3 * i], walk_p = out[3 * i + 1];
			const int64_t rc = (int64_t)out[3 * i + 2];
			if (routed_p != walk_p) {
				if (differ < 5)
					printf("key %u: routed %#" PRIx64
					       ", walk %#" PRIx64 "\n",
					       keys[i], routed_p, walk_p);
				differ++;
			}
			found += walk_p != 0;
			const bool is_live = live_set.count(keys[i]) > 0;
			const bool claimed = keys[i] == claiming_key ||
					     keys[i] == refused_key;
			int64_t want = flags != 1 ? -22 :
				       is_live	  ? -17 :
				       claimed	  ? (keys[i] == refused_key ? -7 :
									-17) :
						    -7;
			if (rc != want) {
				if (wrong_rc < 5)
					printf("key %u flags %" PRIu64
					       ": update %" PRId64 ", want %" PRId64
					       "\n",
					       keys[i], flags, rc, want);
				wrong_rc++;
			}
		}
		printf("RESULT routed flags %" PRIu64 ": %" PRIu64
		       " threads, pointers differ %" PRIu64 ", found %" PRIu64
		       " (live %zu), wrong update results %" PRIu64 "\n",
		       flags, n, differ, found, live.size(), wrong_rc);
		if (differ || found != live.size() || wrong_rc)
			bad++;
	}
	// the emitted hash is the layout's home_slot: every live key was found
	// inline at its home (a wrong slot would read an empty one: NULL)
	fflush(stdout);
	return bad == 0 ? 0 : 1;
}

// Plan step S5: constant keys' words. The probe looks key KW_KEY up with a
// constant key (routed: the word, then today's path) and calls the walk for
// it; each thread writes both pointers. max_entries 600 (r = 512); KW_KEY
// live at row kw_row (below r: one shard per (SM, lane); above: one word),
// key KW_OTHER live at row 3. The word is preset through cuModuleGetGlobal.
const char KEYWORD_PROBE[] = R"PTX(
.visible .global .align 8 .u64 test_out;
.visible .global .align 8 .u64 test_base;
.visible .func __retprobe_func__kw_k()
{
	.local .align 8 .b8 	__local_depot0[64];
	.reg .b64 	%SP;
	.reg .b64 	%SPL;
	.reg .pred 	%p<4>;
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
	mov.u32 	%r5, KW_KEY;
	st.u32 	[%rd2+-8], %r5;
	add.s64 	%rd51, %rd2, -8;
	mov.u64 	%rd52, 14;
	{ // callseq 1, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd52;
	.param .b64 param1;
	st.param.b64 	[param1+0], %rd51;
	.param .b64 param2;
	st.param.b64 	[param2+0], %rd40;
	.param .b64 param3;
	st.param.b64 	[param3+0], %rd41;
	.param .b64 param4;
	st.param.b64 	[param4+0], %rd42;
	.param .b64 retval0;
	call.uni (retval0),
	_bpf_helper_ext_0001,
	(
	param0,
	param1,
	param2,
	param3,
	param4
	);
	ld.param.b64 	%rd55, [retval0+0];
	} // callseq 1
	ld.global.u64 	%rd23, [test_out];
	mul.lo.u64 	%rd24, %rd20, 16;
	add.u64 	%rd24, %rd23, %rd24;
	st.u64 	[%rd24], %rd55;
	ld.global.u64 	%rd25, [test_base];
	mov.u64 	%rd26, KW_KEY;
	mov.u64 	%rd27, KW_MAX;
	mov.u64 	%rd28, KW_SHARDS;
	{
	.param .b64 ra0;
	st.param.b64 	[ra0], %rd25;
	.param .b64 ra1;
	st.param.b64 	[ra1], %rd26;
	.param .b64 ra2;
	st.param.b64 	[ra2], %rd27;
	.param .b64 ra3;
	st.param.b64 	[ra3], %rd28;
	.param .b64 rr;
	call (rr), __bpftime_devhash_lookup, (ra0, ra1, ra2, ra3);
	ld.param.b64 	%rd56, [rr];
	}
	st.u64 	[%rd24+8], %rd56;
	ret;
}
.visible .entry kw_k(.param .u64 n)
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
	call __retprobe_func__kw_k;
$L_end:
	ret;
}
)PTX";

constexpr u32 KW_KEY = 77, KW_OTHER = 78;
enum kw_mutation { KW_NONE, KW_ZERO, KW_ROW, KW_NOKEY };

// the control's change to the routed lookup (bph...0: the function's
// first lookup)
void kw_mutate(std::string &t, kw_mutation m)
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
	const std::string branch = "\t@%bph_p0 bra \t$Lbph_hit_0;\n\txor.b64";
	switch (m) {
	case KW_ZERO: // an unbound word taken as an empty slot: NULL
		replace(branch,
			"\t@%bph_p0 bra \t$Lbph_hit_0;\n"
			"\tsetp.eq.u64 \t%bph_q0, %bph_x0, 0;\n"
			"\t@%bph_q0 mov.u64 \t%bph_v0, 0;\n"
			"\t@%bph_q0 bra \t$Lbph_join_0;\n\txor.b64");
		break;
	case KW_ROW: // the bound branch's row + 1 (header + 8)
		replace(branch, "\t@%bph_p0 add.u64 \t%bph_h0, %bph_h0, 8;\n" +
					branch);
		break;
	case KW_NOKEY: // the key test dropped
		replace("\tsetp.eq.and.u32 \t%bph_p0, %bph_hk0, " +
				std::to_string(KW_KEY) + ", %bph_p0;\n",
			"");
		break;
	default:
		break;
	}
}

// One configuration: KW_KEY's row below r ("kw-below") or above
// ("kw-above"); a control on the above layout. Returns 0 when every check
// holds (a control: when it fails exactly as predicted).
int run_keyword(const std::string &what)
{
	if (!use_primary_context())
		return 0;
	const bool below = what == "kw-below";
	const kw_mutation mut = what == "kw-ctl-zero"  ? KW_ZERO :
				what == "kw-ctl-row"   ? KW_ROW :
				what == "kw-ctl-nokey" ? KW_NOKEY :
							 KW_NONE;
	const u64 max = 600;
	const layout l = layout_for(max, SHARDS);
	const u64 kw_row = below ? 5 : 550, other_row = 3;
	if (home_slot(KW_KEY, l.log_slots) == home_slot(KW_OTHER, l.log_slots)) {
		printf("RESULT keyword: the two keys share a home slot\n");
		return 3;
	}
	std::vector<u64> blk(l.total / 8, 0);
	const u64 live = make_header(KW_KEY, kw_row, ST_LIVE),
		  other = make_header(KW_OTHER, other_row, ST_LIVE);
	blk[slot_offset(l, home_slot(KW_KEY, l.log_slots)) / 8] = live;
	blk[slot_offset(l, home_slot(KW_OTHER, l.log_slots)) / 8] = other;
	for (u64 r : { kw_row, other_row })
		for (u64 sh = 0; sh < (r < l.r ? SHARDS : 1); sh++)
			blk[value_offset(l, r, (u32)sh) / 8] = r * 1000 + sh;
	blk[ctl_offset(CTL_COUNT) / 8] = 600;
	std::string probe = KEYWORD_PROBE;
	auto put = [&](const std::string &w, u64 v) {
		for (size_t at; (at = probe.find(w)) != std::string::npos;)
			probe.replace(at, w.size(), std::to_string(v));
	};
	put("KW_KEY", KW_KEY);
	put("KW_MAX", max);
	put("KW_SHARDS", SHARDS);
	CUdeviceptr d_block, d_out;
	CK(cuMemAlloc(&d_block, l.total));
	CK(cuMemcpyHtoD(d_block, blk.data(), l.total));
	attach::hash_map_desc h;
	h.fd = 14;
	h.base = d_block;
	h.max_entries = max;
	h.shards = SHARDS;
	h.live_header = [&](u32 k) { return k == KW_KEY ? live : 0; };
	attach::thread_local_routing_stats st;
	std::string routed = attach::route_thread_local_maps(
		".version 7.8\n.target " + cuda_test::device_sm_arch() +
			"\n.address_size 64\n" + probe,
		{ "kw_k" }, {}, 0, &st, {}, { h });
	if (st.hash_lookups != 1 || st.hash_key_words != 1 ||
	    st.hash_key_words_bound != 1) {
		printf("RESULT keyword: lookups %d, words %d, bound %d\n",
		       st.hash_lookups, st.hash_key_words,
		       st.hash_key_words_bound);
		return 4;
	}
	routed.erase(0, routed.find(".address_size 64\n") +
				strlen(".address_size 64\n"));
	kw_mutate(routed, mut);
	cuda_test::test_module mod(routed.c_str());
	const u64 n = 1024;
	CK(cuMemAlloc(&d_out, 16 * n));
	auto set_global = [&](const char *name, u64 v) {
		CUdeviceptr g;
		size_t size;
		CK(cuModuleGetGlobal(&g, &size, mod.module, name));
		CK(cuMemcpyHtoD(g, &v, 8));
	};
	set_global("test_out", d_out);
	set_global("test_base", d_block);
	const std::string word = "__bpftime_dhk_14_" + std::to_string(KW_KEY);
	struct result {
		u64 differ = 0, null_routed = 0, null_walk = 0;
		std::vector<u64> routed;
	};
	auto launch = [&](u64 preset) {
		set_global(word.c_str(), preset);
		CK(cuMemsetD8(d_out, 0, 16 * n));
		mod.launch("kw_k", (unsigned)(n / 256), 256, { n });
		std::vector<u64> out(2 * n);
		CK(cuMemcpyDtoH(out.data(), d_out, 16 * n));
		result r;
		for (u64 i = 0; i < n; i++) {
			r.routed.push_back(out[2 * i]);
			r.differ += out[2 * i] != out[2 * i + 1];
			r.null_routed += out[2 * i] == 0;
			r.null_walk += out[2 * i + 1] == 0;
		}
		return r;
	};
	const struct {
		const char *name;
		u64 v;
	} presets[] = {
		{ "live", live },
		{ "0", 0 },
		{ "claiming", make_header(KW_KEY, 0, ST_CLAIMING) },
		{ "refused", make_header(KW_KEY, 0, ST_REFUSED) },
		{ "opaque", OPAQUE_WORD },
		{ "another key", other },
		{ "low half", live & 0xffffffffull },
		{ "high half", live & ~0xffffffffull },
	};
	int bad = 0;
	if (mut == KW_NONE) {
		for (const auto &p : presets) {
			const result r = launch(p.v);
			printf("RESULT %s preset %s: %" PRIu64
			       " threads, pointers differ %" PRIu64
			       ", routed NULL %" PRIu64 ", walk NULL %" PRIu64 "\n",
			       what.c_str(), p.name, n, r.differ, r.null_routed,
			       r.null_walk);
			if (r.differ || r.null_walk)
				bad++;
		}
		// the bound branch ran: K's slot emptied, the bound word still
		// answers, the unbound one gives NULL (today's path finds the
		// slot empty)
		const u64 zero = 0;
		CK(cuMemcpyHtoD(d_block + slot_offset(l, home_slot(KW_KEY,
								  l.log_slots)),
				&zero, 8));
		const result b = launch(live), u = launch(0);
		const u64 lo = d_block + value_offset(l, kw_row, 0),
			  hi = d_block + value_offset(l, kw_row,
						      kw_row < l.r ? SHARDS - 1 : 0);
		u64 outside = 0;
		for (u64 a : b.routed)
			outside += a < lo || a > hi;
		printf("RESULT %s slot emptied: bound word NULL %" PRIu64
		       ", outside K's row %" PRIu64 "; unbound word NULL %" PRIu64
		       " of %" PRIu64 "\n",
		       what.c_str(), b.null_routed, outside, u.null_routed, n);
		if (b.null_routed || outside || u.null_routed != n)
			bad++;
	} else {
		// the predicted outcomes (RULES-s5.md)
		bool predicted = false;
		if (mut == KW_ZERO) {
			const result r = launch(0);
			printf("RESULT %s preset 0: differ %" PRIu64
			       ", routed NULL %" PRIu64 "\n",
			       what.c_str(), r.differ, r.null_routed);
			predicted = r.differ == n && r.null_routed == n;
		} else if (mut == KW_ROW) {
			const result r = launch(live), z = launch(0);
			printf("RESULT %s preset live: differ %" PRIu64
			       "; preset 0: differ %" PRIu64 "\n",
			       what.c_str(), r.differ, z.differ);
			predicted = r.differ == n && z.differ == 0;
		} else if (mut == KW_NOKEY) {
			const result r = launch(other), k = launch(live);
			printf("RESULT %s preset another key: differ %" PRIu64
			       "; preset live: differ %" PRIu64 "\n",
			       what.c_str(), r.differ, k.differ);
			predicted = r.differ == n && k.differ == 0;
		}
		printf("control %s: %s\n", what.c_str(),
		       predicted ? "failed as predicted" : "NOT as predicted");
		bad = predicted ? 0 : 1;
	}
	cuMemFree(d_out);
	cuMemFree(d_block);
	fflush(stdout);
	return bad == 0 ? 0 : 1;
}

// The shipped text called as the routing pass will call it (S3.9).
const char ABI_KERNELS[] = R"PTX(
.visible .entry devhash_abi_insert(
	.param .u64 p_block, .param .u64 p_key, .param .u64 p_flags,
	.param .u64 p_max, .param .u64 p_shards, .param .u64 p_out)
{
	.local .align 8 .b8 depot[8];
	.reg .b64 %rd<12>;
	ld.param.u64 %rd1, [p_block];
	ld.param.u64 %rd2, [p_key];
	ld.param.u64 %rd3, [p_flags];
	ld.param.u64 %rd4, [p_max];
	ld.param.u64 %rd5, [p_shards];
	ld.param.u64 %rd6, [p_out];
	mov.u64 %rd7, depot;
	cvta.local.u64 %rd8, %rd7;
	mov.u64 %rd9, 1;
	st.local.u64 [depot], %rd9;
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %rd2;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd8;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd3;
	.param .b64 param4;
	st.param.b64 [param4+0], %rd4;
	.param .b64 param5;
	st.param.b64 [param5+0], %rd5;
	.param .b64 retval0;
	call.uni (retval0), __bpftime_devhash_insert, (param0, param1, param2, param3, param4, param5);
	ld.param.b64 %rd10, [retval0+0];
	}
	st.u64 [%rd6], %rd10;
	ret;
}
.visible .entry devhash_abi_lookup(
	.param .u64 p_block, .param .u64 p_key, .param .u64 p_max,
	.param .u64 p_shards, .param .u64 p_out)
{
	.reg .b64 %rd<10>;
	ld.param.u64 %rd1, [p_block];
	ld.param.u64 %rd2, [p_key];
	ld.param.u64 %rd3, [p_max];
	ld.param.u64 %rd4, [p_shards];
	ld.param.u64 %rd5, [p_out];
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %rd2;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd3;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd4;
	.param .b64 retval0;
	call.uni (retval0), __bpftime_devhash_lookup, (param0, param1, param2, param3);
	ld.param.b64 %rd6, [retval0+0];
	}
	st.u64 [%rd5], %rd6;
	ret;
}
)PTX";

int run_abi()
{
	if (!use_primary_context())
		return 0;
	const std::string ptx = ".version 7.8\n.target " +
				cuda_test::device_sm_arch() +
				"\n.address_size 64\n" + DEVHASH_PTX + ABI_KERNELS;
	CUmodule mod = load_module(ptx);
	CUfunction ins, look;
	CK(cuModuleGetFunction(&ins, mod, "devhash_abi_insert"));
	CK(cuModuleGetFunction(&look, mod, "devhash_abi_lookup"));
	const u64 max = 1;
	const layout l = layout_for(max, SHARDS);
	CUdeviceptr d_block, d_out;
	CK(cuMemAlloc(&d_block, l.total));
	CK(cuMemsetD8(d_block, 0, l.total));
	CK(cuMemAlloc(&d_out, 8));
	auto insert = [&](u64 block, u64 key, u64 flags) {
		u64 shards = SHARDS, out = d_out, m = max;
		void *args[] = { &block, &key, &flags, &m, &shards, &out };
		CK(cuLaunchKernel(ins, 1, 1, 1, 1, 1, 1, 0, nullptr, args,
				  nullptr));
		CK(cuCtxSynchronize());
		u64 r;
		CK(cuMemcpyDtoH(&r, d_out, 8));
		return r;
	};
	auto lookup = [&](u64 block, u64 key) {
		u64 shards = SHARDS, out = d_out, m = max;
		void *args[] = { &block, &key, &m, &shards, &out };
		CK(cuLaunchKernel(look, 1, 1, 1, 1, 1, 1, 0, nullptr, args,
				  nullptr));
		CK(cuCtxSynchronize());
		u64 r;
		CK(cuMemcpyDtoH(&r, d_out, 8));
		return r;
	};
	int bad = 0;
	auto expect = [&](const char *what, u64 got, u64 want) {
		if (got != want) {
			printf("%s: got %" PRId64 ", want %" PRId64 "\n", what,
			       (int64_t)got, (int64_t)want);
			bad++;
		}
	};
	expect("insert", insert(d_block, 7, 1), 0);
	expect("insert again: EEXIST", insert(d_block, 7, 1), (u64)-17);
	expect("another key, map full: E2BIG", insert(d_block, 8, 1), (u64)-7);
	expect("BPF_ANY: EINVAL", insert(d_block, 9, 0), (u64)-22);
	expect("no device copy: -1", insert(0, 7, 1), (u64)-1);
	expect("lookup without a copy", lookup(0, 7), 0);
	const u64 p = lookup(d_block, 7);
	if (p < d_block + l.rows || p >= d_block + l.rows + 8 * SHARDS) {
		printf("lookup returned %#" PRIx64 ", not a shard of row 0\n",
		       p);
		bad++;
	}
	std::vector<u64> block(l.total / 8);
	CK(cuMemcpyDtoH(block.data(), d_block, l.total));
	u64 bad_flags = 0;
	for (u64 k = 0; k < SHARDS; k++)
		bad_flags += block[counter_offset(l, CNT_BAD_FLAGS, (u32)k) / 8];
	expect("bad-flags count", bad_flags, 1);
	printf("RESULT abi: %d wrong\n", bad);
	fflush(stdout);
	return bad == 0 ? 0 : 1;
}

// ------------------------------------------------- S5: copy and delivery
// Each child is an agent: it builds the segment as the syscall server would
// (maps, a cuda__ program with its perf event and link), opens it again as
// the agent does, and runs init_attach_ctx_from_handlers, whose pre-pass
// makes the 1533 copies (plan D11a); create_map_basic_info then runs under
// the binding guard, as init's CUDA-link loop calls it. No nv attach is
// registered: the link itself is not instantiated, only the gate sees it.
constexpr int S5_PROG_FD = 40;
constexpr int S5_HASH_FD = 20, S5_COMP_FD = 21;
const ebpf_inst S5_PROG[] = { { 0xb7, 0, 0, 0, 0 }, { 0x95, 0, 0, 0, 0 } };
const int S5_ARRAY = (int)bpftime::bpf_map_type::BPF_MAP_TYPE_ARRAY;
const int S5_HASH = (int)bpftime::bpf_map_type::BPF_MAP_TYPE_GPU_DEVICE_HASH_MAP;
const int S5_SUM = (int)bpftime::bpf_map_type::BPF_MAP_TYPE_GPU_SUM_ARRAY_MAP;

// several children of one test share a segment named by the parent
std::string s5_segment_name(const char *tag)
{
	if (const char *n = getenv("BPFTIME_DEVHASH_S5_SHM"))
		return n;
	return std::string("bpftime-s5-") + tag + "-" + std::to_string(getpid());
}

// The server's side: a new segment with the program, its perf event and
// its link.
bool s5_create_segment(const std::string &name)
{
	bpftime_destroy_global_shm();
	setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
	bpftime_initialize_global_shm(shm_open_type::SHM_REMOVE_AND_CREATE);
	runtime_config config;
	config.set_vm_name("llvm");
	shm_holder.global_shared_memory.set_runtime_config(std::move(config));
	if (bpftime_progs_create(S5_PROG_FD, S5_PROG, 2, "cuda__probe",
				 BPF_PROG_TYPE_KPROBE) != S5_PROG_FD) {
		printf("no program\n");
		return false;
	}
	// a CUDA probe's event, as the server makes one (a kprobe on the
	// kernel's name: type 8, the CUDA probe attach type)
	const int perf = bpftime_kprobe_create(-1, "s5_kernel", 0, false, 0);
	if (perf < 0) {
		printf("no perf event\n");
		return false;
	}
	bpf_link_create_args a{};
	a.prog_fd = S5_PROG_FD;
	a.target_fd = (u32)perf;
	if (bpftime_link_create(-1, &a) < 0) {
		printf("no link\n");
		return false;
	}
	return true;
}

bool s5_map(int fd, const char *name, int type, u32 key, u32 value, u32 max)
{
	const bool ok = bpftime_maps_create(fd, name,
					    { .type = type,
					      .key_size = key,
					      .value_size = value,
					      .max_ents = max }) == fd;
	if (!ok)
		printf("map %s (fd %d) not created\n", name, fd);
	return ok;
}

// The CUDA attach types' implementation in these agents: records what
// init's link loop gives a CUDA link (create_map_basic_info, under the
// binding guard), where nv_attach_impl would patch modules with it.
struct s5_stub_attach final : attach::base_attach_impl {
	static inline std::atomic<u64> hash_base{ 0 }, hash_shards{ 0 },
		links{ 0 };
	int detach_by_id(int) override
	{
		return 0;
	}
	int create_attach_with_ebpf_callback(attach::ebpf_run_callback &&,
					     const attach::attach_private_data &pd,
					     int) override
	{
		const auto &nv =
			dynamic_cast<const attach::nv_attach_private_data &>(pd);
		if (nv.map_basic_info.size() > (size_t)S5_HASH_FD) {
			hash_base = (u64)(uintptr_t)nv.map_basic_info[S5_HASH_FD]
					    .extra_buffer;
			hash_shards = nv.map_basic_info[S5_HASH_FD].max_thread_count;
		}
		links++;
		return allocate_id();
	}
};

// The agent's side.
struct s5_agent {
	std::optional<bpf_attach_ctx> ctx;
	// reopen the segment as the agent does (no creation); the agent
	// handles the CUDA attach types unless cuda_attach is false
	void open(const std::string &name, bool cuda_attach = true)
	{
		bpftime_destroy_global_shm();
		setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
		bpftime_initialize_global_shm(shm_open_type::SHM_OPEN_ONLY);
		ctx.emplace();
		if (!cuda_attach)
			return;
		ctx->register_attach_impl(
			{ attach::ATTACH_CUDA_PROBE, attach::ATTACH_CUDA_RETPROBE },
			std::make_unique<s5_stub_attach>(),
			[](const std::string_view &sv, int &err) {
				auto p = std::make_unique<
					attach::nv_attach_private_data>();
				if (int e = p->initialize_from_string(sv); e < 0) {
					err = e;
					return std::unique_ptr<
						attach::attach_private_data>();
				}
				return std::unique_ptr<attach::attach_private_data>(
					std::move(p));
			});
	}
	int init()
	{
		return ctx->init_attach_ctx_from_handlers(
			bpftime_get_runtime_config());
	}
	std::vector<attach::MapBasicInfo> basic_info()
	{
		auto memory = shm_holder.global_shared_memory.retain_mapping();
		map_binding_guard g(map_binding_mutex(*memory));
		return ctx->create_map_basic_info(1024);
	}
};

nv_gpu_device_hash_map_impl *s5_hash(int fd)
{
	const auto &h =
		shm_holder.global_shared_memory.get_manager()->get_handler(fd);
	if (!std::holds_alternative<bpf_map_handler>(h))
		return nullptr;
	auto impl = std::get<bpf_map_handler>(h).try_get_device_hash_map_impl();
	return impl ? *impl : nullptr;
}

u64 s5_word(nv_gpu_device_hash_map_impl *m, u64 i)
{
	return __atomic_load_n(m->status_word(i), __ATOMIC_ACQUIRE);
}

// D16's rule: SYNCS_COVERED reaches n, then one more delivery.
bool s5_wait_delivery(nv_gpu_device_hash_map_impl *m, u64 n)
{
	const auto end =
		std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (s5_word(m, DEVHASH_STATUS_SYNCS_COVERED) < n) {
		if (std::chrono::steady_clock::now() > end)
			return false;
		usleep(1000);
	}
	const u64 d = s5_word(m, DEVHASH_STATUS_DELIVERIES);
	while (s5_word(m, DEVHASH_STATUS_DELIVERIES) <= d) {
		if (std::chrono::steady_clock::now() > end)
			return false;
		usleep(1000);
	}
	return true;
}

// the slot holding key live in a block read back, or -1
int64_t s5_find(const std::vector<u64> &b, const layout &l, u32 key)
{
	u64 s = home_slot(key, l.log_slots);
	for (u64 i = 0; i < l.slots; i++, s = (s + 1) & (l.slots - 1)) {
		const u64 h = b[slot_offset(l, s) / 8];
		if (h == 0)
			return -1;
		if (state_of(h) == ST_LIVE && key_of(h) == key)
			return (int64_t)s;
	}
	return -1;
}
u64 s5_value(const std::vector<u64> &b, const layout &l, u64 row)
{
	if (row >= l.r)
		return b[value_offset(l, row, 0) / 8];
	u64 sum = 0;
	for (u64 s = 0; s < l.shards; s++)
		sum += b[value_offset(l, row, (u32)s) / 8];
	return sum;
}
std::vector<u64> s5_read(CUdeviceptr block, const layout &l)
{
	std::vector<u64> b(l.total / 8);
	CK(cuMemcpyDtoH(b.data(), block, l.total));
	return b;
}

// the copy checks that map_binding_mutex is free while it runs (D16): a
// thread of the copy's process could take it
std::atomic<int> s5_hook_calls{ 0 }, s5_hook_mutex_free{ 0 };
void s5_check_binding_mutex_free(nv_gpu_device_hash_map_impl *)
{
	s5_hook_calls++;
	std::thread t([] {
		auto memory = shm_holder.global_shared_memory.retain_mapping();
		auto &mu = map_binding_mutex(*memory);
		if (mu.try_lock()) {
			mu.unlock();
			s5_hook_mutex_free++;
		}
	});
	t.join();
}

void s5_throwing_hook(nv_gpu_device_hash_map_impl *)
{
	throw std::runtime_error("a test's exception in the copy");
}

// another process claims the map now (a fork child: claims make no CUDA
// call); 0 when it would make the first copy
int s5_other_claims(nv_gpu_device_hash_map_impl *m, devhash_path want)
{
	const pid_t p = fork();
	if (p == 0) {
		const devhash_path path = m->claim(false);
		_exit(path == want ? 0 : 10 + (int)path);
	}
	int st = 0;
	waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

struct s5_checks {
	int bad = 0;
	void expect(const char *what, u64 got, u64 want)
	{
		if (got != want) {
			printf("%s: got %" PRIu64 " (%#" PRIx64 "), want %" PRIu64
			       "\n",
			       what, got, got, want);
			bad++;
		}
	}
	void expect_true(const char *what, bool ok)
	{
		if (!ok) {
			printf("%s: false\n", what);
			bad++;
		}
	}
};

// Test 1 and 1b: the first copy, and later links that keep its base.
int run_s5_first()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("first");
	s5_checks c;
	const u64 max = 600;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, (u32)max) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	// the tool's prefill: inserted, updated, some deleted
	for (u32 k = 1; k <= 40; k++) {
		u64 v = k * 10;
		c.expect("prefill insert", bpftime_map_update_elem(S5_HASH_FD, &k,
								   &v, BPF_ANY),
			 0);
	}
	for (u32 k = 1; k <= 10; k++) {
		u64 v = k * 100;
		c.expect("prefill update", bpftime_map_update_elem(S5_HASH_FD, &k,
								   &v, BPF_EXIST),
			 0);
	}
	for (u32 k = 31; k <= 40; k++)
		c.expect("prefill delete", bpftime_map_delete_elem(S5_HASH_FD, &k),
			 0);
	s5_agent a;
	a.open(name);
	gpu_model::set_devhash_copy_hook_for_test(s5_check_binding_mutex_free);
	c.expect("init", (u64)a.init(), 0);
	gpu_model::set_devhash_copy_hook_for_test(nullptr);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr) {
		printf("no 1533 object\n");
		return 3;
	}
	u64 shards = 0;
	const CUdeviceptr block = gpu_model::find_device_hash_copy(m, &shards);
	c.expect_true("a device copy", block != 0);
	c.expect("its shards", shards, SHARDS);
	c.expect("PHASE", m->get_phase(), DEVHASH_PHASE_DEVICE);
	c.expect("the copy ran once", (u64)s5_hook_calls.load(), 1);
	c.expect("binding mutex free during the copy",
		 (u64)s5_hook_mutex_free.load(), 1);
	c.expect("companion bound", (u64)m->get_companion(), S5_COMP_FD);
	c.expect("registered", gpu_model::registered_hash_count_for_test(), 1);
	// what init's own link loop gave the CUDA link (D11a: the copy made
	// before it, so never base 0)
	c.expect("CUDA links instantiated", s5_stub_attach::links.load(), 1);
	c.expect("the link's 1533 base", s5_stub_attach::hash_base.load(),
		 block);
	c.expect("the link's 1533 shards", s5_stub_attach::hash_shards.load(),
		 shards);
	if (block == 0)
		return 1;
	auto info = a.basic_info();
	c.expect("map_basic_info extra_buffer",
		 (u64)(uintptr_t)info[S5_HASH_FD].extra_buffer, block);
	c.expect("map_basic_info max_thread_count",
		 info[S5_HASH_FD].max_thread_count, shards);
	// the prefill on the device, at the image's slots
	const layout l = layout_for(max, shards);
	auto b = s5_read(block, l);
	for (u32 k = 1; k <= 40; k++) {
		const int64_t s = s5_find(b, l, k);
		if (k > 30) {
			c.expect("deleted key absent", s < 0, 1);
			continue;
		}
		if (s < 0) {
			printf("key %u missing on the device\n", k);
			c.bad++;
			continue;
		}
		const u64 h = b[slot_offset(l, (u64)s) / 8];
		c.expect("prefilled value", s5_value(b, l, row_of(h)),
			 k <= 10 ? k * 100 : k * 10);
	}
	c.expect("count", b[ctl_offset(CTL_COUNT) / 8], 30);
	c.expect("magic", b[ctl_offset(CTL_MAGIC) / 8], MAGIC);
	// the device copy is the map now
	{
		u32 k = 50;
		u64 v = 1;
		errno = 0;
		const long r = bpftime_map_update_elem(S5_HASH_FD, &k, &v, BPF_ANY);
		c.expect_true("CPU update refused", r != 0);
		c.expect("with EPERM", (u64)errno, EPERM);
	}
	// 1b: later links (auto-refresh, another tool, an epoch retry)
	c.expect("second init", (u64)a.init(), 0);
	auto info2 = a.basic_info();
	c.expect("second pre-pass keeps the copy",
		 gpu_model::find_device_hash_copy(m, nullptr), block);
	c.expect("second map_basic_info keeps the base",
		 (u64)(uintptr_t)info2[S5_HASH_FD].extra_buffer, block);
	c.expect("second map_basic_info shards",
		 info2[S5_HASH_FD].max_thread_count, shards);
	c.expect("no second registration",
		 gpu_model::registered_hash_count_for_test(), 1);
	c.expect("no second copy", (u64)s5_hook_calls.load(), 1);
	printf("RESULT s5-first: %d wrong\n", c.bad);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// GPU inserts with NOEXIST (value 1), then adds of 2 through a lookup, by
// every thread on key keys[tid % nkeys]: rc[tid] = the insert's result,
// added[tid] = 2 when its add was made.
const char S5_E2E_KERNEL[] = R"PTX(
.visible .entry s5_e2e(
	.param .u64 p_block, .param .u64 p_keys, .param .u64 p_nkeys,
	.param .u64 p_max, .param .u64 p_shards, .param .u64 p_rc,
	.param .u64 p_added, .param .u64 p_n)
{
	.local .align 8 .b8 depot[8];
	.reg .pred %p<3>;
	.reg .b32 %r<6>;
	.reg .b64 %rd<32>;
	mov.u32 %r1, %ctaid.x;
	mov.u32 %r2, %ntid.x;
	mov.u32 %r3, %tid.x;
	mad.lo.s32 %r4, %r1, %r2, %r3;
	cvt.u64.u32 %rd20, %r4;
	ld.param.u64 %rd21, [p_n];
	setp.ge.u64 %p1, %rd20, %rd21;
	@%p1 bra $L_done;
	ld.param.u64 %rd1, [p_block];
	ld.param.u64 %rd11, [p_keys];
	ld.param.u64 %rd12, [p_nkeys];
	rem.u64 %rd13, %rd20, %rd12;
	shl.b64 %rd14, %rd13, 2;
	add.u64 %rd15, %rd11, %rd14;
	ld.global.u32 %r5, [%rd15];
	cvt.u64.u32 %rd2, %r5;
	mov.u64 %rd3, 1;
	ld.param.u64 %rd4, [p_max];
	ld.param.u64 %rd5, [p_shards];
	mov.u64 %rd7, depot;
	cvta.local.u64 %rd8, %rd7;
	mov.u64 %rd9, 1;
	st.local.u64 [depot], %rd9;
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %rd2;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd8;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd3;
	.param .b64 param4;
	st.param.b64 [param4+0], %rd4;
	.param .b64 param5;
	st.param.b64 [param5+0], %rd5;
	.param .b64 retval0;
	call.uni (retval0), __bpftime_devhash_insert, (param0, param1, param2, param3, param4, param5);
	ld.param.b64 %rd10, [retval0+0];
	}
	ld.param.u64 %rd16, [p_rc];
	shl.b64 %rd17, %rd20, 3;
	add.u64 %rd18, %rd16, %rd17;
	st.global.u64 [%rd18], %rd10;
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %rd2;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd4;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd5;
	.param .b64 retval0;
	call.uni (retval0), __bpftime_devhash_lookup, (param0, param1, param2, param3);
	ld.param.b64 %rd22, [retval0+0];
	}
	setp.eq.u64 %p2, %rd22, 0;
	@%p2 bra $L_done;
	mov.u64 %rd23, 2;
	cvta.to.global.u64 %rd27, %rd22;
	atom.global.add.u64 %rd24, [%rd27], %rd23;
	ld.param.u64 %rd25, [p_added];
	add.u64 %rd26, %rd25, %rd17;
	st.global.u64 [%rd26], %rd23;
$L_done:
	ret;
}
)PTX";

struct s5_gpu_run {
	std::vector<u32> keys;
	std::vector<u64> rc, added;
	std::map<u32, u64> want; // key -> delivered value
	u64 eexist = 0, e2big = 0;
};

// runs the kernel on a copy, then the application's sync and its note
s5_gpu_run s5_gpu_inserts(CUdeviceptr block, u64 max, u64 shards, u32 nkeys,
			  u32 n, u32 key_mul, u32 key_add)
{
	s5_gpu_run g;
	for (u32 j = 0; j < nkeys; j++)
		g.keys.push_back(j * key_mul + key_add);
	const std::string ptx = ".version 7.8\n.target " +
				cuda_test::device_sm_arch() +
				"\n.address_size 64\n" + DEVHASH_PTX + S5_E2E_KERNEL;
	CUmodule mod = load_module(ptx);
	CUfunction fn;
	CK(cuModuleGetFunction(&fn, mod, "s5_e2e"));
	CUdeviceptr d_keys, d_rc, d_added;
	CK(cuMemAlloc(&d_keys, 4ull * nkeys));
	CK(cuMemAlloc(&d_rc, 8ull * n));
	CK(cuMemAlloc(&d_added, 8ull * n));
	CK(cuMemcpyHtoD(d_keys, g.keys.data(), 4ull * nkeys));
	CK(cuMemsetD8(d_rc, 0, 8ull * n));
	CK(cuMemsetD8(d_added, 0, 8ull * n));
	u64 a_block = block, a_keys = d_keys, a_nkeys = nkeys, a_max = max,
	    a_shards = shards, a_rc = d_rc, a_added = d_added, a_n = n;
	void *args[] = { &a_block, &a_keys, &a_nkeys, &a_max,
			 &a_shards, &a_rc,  &a_added, &a_n };
	CK(cuLaunchKernel(fn, (n + BLOCK - 1) / BLOCK, 1, 1, BLOCK, 1, 1, 0,
			  nullptr, args, nullptr));
	CK(cuCtxSynchronize());
	attach::launch_activity().note_app_sync();
	g.rc.resize(n);
	g.added.resize(n);
	CK(cuMemcpyDtoH(g.rc.data(), d_rc, 8ull * n));
	CK(cuMemcpyDtoH(g.added.data(), d_added, 8ull * n));
	for (u32 t = 0; t < n; t++) {
		const u32 k = g.keys[t % nkeys];
		u64 &w = g.want[k];
		if (g.rc[t] == 0)
			w += 1;
		else if (g.rc[t] == (u64)-17)
			g.eexist++;
		else if (g.rc[t] == (u64)-7)
			g.e2big++;
		w += g.added[t];
	}
	cuMemFree(d_keys);
	cuMemFree(d_rc);
	cuMemFree(d_added);
	return g;
}

// Test 6: GPU inserts and adds, the application's sync, the delivery; the
// mirror and the companion exact.
int run_s5_e2e()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("e2e");
	s5_checks c;
	const u64 max = 600; // rows 512..599 are single words
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, (u32)max) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0) {
		printf("no device copy\n");
		return 3;
	}
	auto g = s5_gpu_inserts(block, max, shards, 600, 2048, 7919u, 1000u);
	const u64 n = attach::launch_activity().app_sync_count();
	if (getenv("BPFTIME_GPU_DELIVERY_AT_SYNC") != nullptr) {
		// the delivery ran inside the sync's note: checked at once
		c.expect_true("covered when the sync returned",
			      s5_word(m, DEVHASH_STATUS_SYNCS_COVERED) >= n);
		c.expect_true("delivered when the sync returned",
			      s5_word(m, DEVHASH_STATUS_DELIVERIES) >= 1);
	} else {
		c.expect_true("delivered by D16's rule", s5_wait_delivery(m, n));
	}
	u64 wrong = 0, sum = 0;
	for (auto &[k, want] : g.want) {
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
		if (v == nullptr || *v != want) {
			if (wrong++ < 5)
				printf("key %u: mirror %" PRIu64 ", want %" PRIu64
				       "\n",
				       k, v ? *v : 0, want);
		}
		sum += want;
	}
	c.expect("mirror values wrong", wrong, 0);
	auto word = [&](u32 i) -> u64 {
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_COMP_FD, &i);
		return v ? *v : ~0ull;
	};
	c.expect_true("companion deliveries", word(0) >= 1);
	c.expect("companion owner", word(2), (u64)getpid());
	c.expect_true("companion syncs covered", word(3) >= n);
	c.expect("companion EEXIST", word(6 + CNT_EEXIST), g.eexist);
	c.expect("companion E2BIG", word(6 + CNT_E2BIG), g.e2big);
	c.expect("companion bad flags", word(6 + CNT_BAD_FLAGS), 0);
	c.expect("companion count", word(13), 600);
	c.expect("companion live", word(14), 600);
	c.expect("companion refused", word(15), 0);
	// the sums: 2048 inserts of 1, less the EEXIST and E2BIG ones
	u64 adds = 0;
	for (u64 x : g.added)
		adds += x;
	c.expect("total delivered", sum, 2048 - g.eexist - g.e2big + adds);
	printf("RESULT s5-e2e: %d wrong (EEXIST %" PRIu64 ", adds %" PRIu64
	       ")\n",
	       c.bad, g.eexist, adds / 2);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// Plan step S7: a delivery skips the directory when the reservation count,
// read first, is the one of the last full delivery and that one left no
// claiming slot. The runs: a 600-entry map, 20 keys prefilled, the agent's
// copy; GPU rounds (s5_gpu_inserts: each thread inserts its key, then adds
// 2 through a lookup) with the application's sync; a round on keys already
// live inserts nothing (EEXIST) and only adds.
struct s7_run {
	std::string name;
	s5_checks c;
	nv_gpu_device_hash_map_impl *m = nullptr;
	CUdeviceptr block = 0;
	u64 shards = 0, max = 600;
	std::map<u32, u64> want; // key -> value the mirror must hold
	s5_agent a;
	// deliveries only after syncs (no timer): wait for the sync's own
	// delivery, not D16's "one more"
	bool sync_only = false;
	bool wait_delivery(u64 n, u64 d0)
	{
		if (!sync_only)
			return s5_wait_delivery(m, n);
		const auto end = std::chrono::steady_clock::now() +
				 std::chrono::seconds(10);
		while (s5_word(m, DEVHASH_STATUS_SYNCS_COVERED) < n ||
		       s5_word(m, DEVHASH_STATUS_DELIVERIES) <= d0) {
			if (std::chrono::steady_clock::now() > end)
				return false;
			usleep(1000);
		}
		return true;
	}
	bool open(const char *tag)
	{
		name = s5_segment_name(tag);
		if (!s5_create_segment(name) ||
		    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, (u32)max) ||
		    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
			return false;
		for (u32 k = 1; k <= 20; k++) {
			u64 v = k;
			c.expect("prefill",
				 bpftime_map_update_elem(S5_HASH_FD, &k, &v, BPF_ANY),
				 0);
			want[k] = v;
		}
		a.open(name);
		c.expect("init", (u64)a.init(), 0);
		m = s5_hash(S5_HASH_FD);
		block = m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
		return block != 0;
	}
	// one GPU round and the delivery that covers its sync
	void round(u32 nkeys, u32 key_mul, u32 key_add)
	{
		const u64 d0 = s5_word(m, DEVHASH_STATUS_DELIVERIES);
		auto g = s5_gpu_inserts(block, max, shards, nkeys, 1024, key_mul,
					key_add);
		for (auto &[k, v] : g.want)
			want[k] += v;
		const u64 n = attach::launch_activity().app_sync_count();
		c.expect_true("delivered", wait_delivery(n, d0));
	}
	// one more delivery with nothing new on the GPU
	void quiet()
	{
		const u64 d0 = s5_word(m, DEVHASH_STATUS_DELIVERIES);
		attach::launch_activity().note_app_sync();
		const u64 n = attach::launch_activity().app_sync_count();
		c.expect_true("delivered", wait_delivery(n, d0));
	}
	u64 wrong(const char *what)
	{
		u64 bad = 0;
		for (auto &[k, w] : want) {
			auto v = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
			if (v == nullptr || *v != w) {
				if (bad++ < 5)
					printf("%s: key %u mirror %" PRIu64
					       ", want %" PRIu64 "\n",
					       what, k, v ? *v : 0, w);
			}
		}
		return bad;
	}
	bool in_mirror(u32 k)
	{
		return bpftime_map_lookup_elem(S5_HASH_FD, &k) != nullptr;
	}
	~s7_run()
	{
		a.ctx.reset();
		shared_memory_object::remove(name.c_str());
	}
};

// a key whose home slot is empty in the block now (and the next one)
u32 s7_free_key(CUdeviceptr block, u64 max, u64 shards, u32 from)
{
	const layout l = layout_for(max, shards);
	const auto b = s5_read(block, l);
	for (u32 k = from;; k++) {
		const u64 h = home_slot(k, l.log_slots);
		if (b[slot_offset(l, h) / 8] == 0 &&
		    b[slot_offset(l, (h + 1) & (l.slots - 1)) / 8] == 0)
			return k;
	}
}

// a claim done by hand on the device block: claiming at K's home, then
// (complete) the count's add, the value at the row, live
void s7_write(CUdeviceptr a, u64 v)
{
	CK(cuMemcpyHtoD(a, &v, 8));
}
u64 s7_read_word(CUdeviceptr a)
{
	u64 v = 0;
	CK(cuMemcpyDtoH(&v, a, 8));
	return v;
}
void s7_claim(CUdeviceptr block, u64 max, u64 shards, u32 k)
{
	const layout l = layout_for(max, shards);
	s7_write(block + slot_offset(l, home_slot(k, l.log_slots)),
		 make_header(k, 0, ST_CLAIMING));
}
u64 s7_complete(CUdeviceptr block, u64 max, u64 shards, u32 k, u64 value)
{
	const layout l = layout_for(max, shards);
	const u64 row = s7_read_word(block + ctl_offset(CTL_COUNT));
	s7_write(block + ctl_offset(CTL_COUNT), row + 1);
	s7_write(block + value_offset(l, row, 0), value);
	s7_write(block + slot_offset(l, home_slot(k, l.log_slots)),
		 make_header(k, row, ST_LIVE));
	return row;
}

// the hook of s7-order: once armed, make key K live where it is called
std::atomic<int> s7_armed{ 0 };
std::atomic<u32> s7_key{ 0 };
CUdeviceptr s7_block = 0;
u64 s7_max = 0, s7_shards = 0;
void s7_hook(devhash_hook_point p, uint64_t)
{
	if (p != devhash_hook_point::delivery_count_read)
		return;
	int one = 1;
	if (!s7_armed.compare_exchange_strong(one, 0))
		return;
	s7_claim(s7_block, s7_max, s7_shards, s7_key.load());
	s7_complete(s7_block, s7_max, s7_shards, s7_key.load(), 777);
}

int run_s7(const std::string &what)
{
	if (!use_primary_context())
		return 0;
	// the order tests: deliveries only after the application's syncs (no
	// timer deliveries), so each quiet() is exactly one delivery
	if (what == "s7-order" || what == "s7-ctl-order") {
		setenv("BPFTIME_GPU_DELIVERY_BUSY_MS", "1000000", 1);
		setenv("BPFTIME_GPU_DELIVERY_IDLE_MS", "1000000", 1);
	}
	s7_run r;
	r.sync_only = what == "s7-order" || what == "s7-ctl-order";
	if (!r.open(what.c_str())) {
		printf("no device copy\n");
		return 3;
	}
	const u32 MUL = 7919u, ADD = 1000u;
	// new keys (count moves), then the same keys (count still)
	r.round(300, MUL, ADD);
	const u64 s0 = gpu_model::devhash_skipped_deliveries_for_test();
	r.round(300, MUL, ADD);
	r.round(300, MUL, ADD);
	const u64 s1 = gpu_model::devhash_skipped_deliveries_for_test();
	r.c.expect("values after the skipped rounds", r.wrong("skip"), 0);
	printf("RESULT %s: skipped %" PRIu64 " over two rounds of adds\n",
	       what.c_str(), s1 - s0);
	if (what == "s7-skip") {
		r.c.expect_true("at least two skipped deliveries", s1 - s0 >= 2);
	} else if (what == "s7-newkey") {
		r.round(50, MUL, 900000u); // 50 new keys
		const u64 s2 = gpu_model::devhash_skipped_deliveries_for_test();
		r.c.expect("values after the new keys", r.wrong("newkey"), 0);
		r.round(50, MUL, 900000u);
		r.round(50, MUL, 900000u);
		const u64 s3 = gpu_model::devhash_skipped_deliveries_for_test();
		r.c.expect("values after their adds", r.wrong("newkey adds"), 0);
		printf("RESULT %s: skipped %" PRIu64 " after the new keys\n",
		       what.c_str(), s3 - s2);
		r.c.expect_true("skips again after the new keys", s3 - s2 >= 2);
	} else if (what == "s7-held") {
		// a claim held before its add, seen by a full delivery (one new
		// key moves the count in the same round)
		const u32 k = s7_free_key(r.block, r.max, r.shards, 500000u);
		s7_claim(r.block, r.max, r.shards, k);
		r.round(1, MUL, 950000u);
		const u64 s2 = gpu_model::devhash_skipped_deliveries_for_test();
		r.quiet(); // count unchanged, but not clean: full
		const u64 s3 = gpu_model::devhash_skipped_deliveries_for_test();
		r.c.expect("no skip while a claim is held", s3 - s2, 0);
		r.c.expect_true("the held key not in the mirror", !r.in_mirror(k));
		// the claim completes: count + 1, value, live
		s7_complete(r.block, r.max, r.shards, k, 4242);
		r.want[k] = 4242;
		r.quiet(); // the count moved: full
		r.c.expect("values after the claim completed", r.wrong("held"), 0);
		r.quiet();
		r.quiet();
		const u64 s4 = gpu_model::devhash_skipped_deliveries_for_test();
		printf("RESULT %s: skipped %" PRIu64 " while held, %" PRIu64
		       " after\n",
		       what.c_str(), s3 - s2, s4 - s3);
		r.c.expect_true("skips again after", s4 - s3 >= 1);
	} else if (what == "s7-order" || what == "s7-ctl-order") {
		const bool ctl = what == "s7-ctl-order";
		gpu_model::set_devhash_count_after_snapshot_for_test(ctl);
		const u32 k = s7_free_key(r.block, r.max, r.shards, 600000u);
		s7_block = r.block;
		s7_max = r.max;
		s7_shards = r.shards;
		s7_key = k;
		set_devhash_hook_for_test(s7_hook);
		s7_armed = 1;
		// one new key moves the count: a full delivery; the hook makes K
		// live between its count read and its directory read (the
		// control: after the directory read)
		r.round(1, MUL, 960000u);
		const u64 s2 = gpu_model::devhash_skipped_deliveries_for_test();
		for (int i = 0; i < 3; i++)
			r.quiet();
		const u64 s3 = gpu_model::devhash_skipped_deliveries_for_test();
		set_devhash_hook_for_test(nullptr);
		gpu_model::set_devhash_count_after_snapshot_for_test(false);
		const bool k_in = r.in_mirror(k);
		u64 kv = 0;
		if (k_in)
			kv = *(const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
		printf("RESULT %s: hook ran %s, K in the mirror %s (value %" PRIu64
		       "), skipped %" PRIu64 " of the 3 quiet deliveries\n",
		       what.c_str(), s7_armed.load() == 0 ? "yes" : "no",
		       k_in ? "yes" : "no", kv, s3 - s2);
		if (!ctl) {
			r.c.expect_true("the hook ran", s7_armed.load() == 0);
			r.c.expect_true("K delivered", k_in && kv == 777);
			r.c.expect_true("skips again", s3 - s2 >= 1);
		} else {
			// predicted: K never in the mirror, the quiet deliveries
			// skipped
			const bool predicted = s7_armed.load() == 0 && !k_in &&
					       s3 - s2 == 3;
			printf("control %s: %s\n", what.c_str(),
			       predicted ? "failed as predicted" :
					   "NOT as predicted");
			return predicted ? 0 : 1;
		}
	}
	printf("RESULT %s: %d wrong\n", what.c_str(), r.c.bad);
	return r.c.bad == 0 ? 0 : 1;
}

// Test 4, first child: the owner prefills, copies, takes GPU inserts and
// deliveries, then exits cleanly (the exit delivery).
int run_s5_owner_exit()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	s5_checks c;
	const u64 max = 600;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, (u32)max) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	for (u32 k = 1; k <= 20; k++) {
		u64 v = k;
		c.expect("prefill", bpftime_map_update_elem(S5_HASH_FD, &k, &v,
							    BPF_ANY),
			 0);
	}
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0) {
		printf("no device copy\n");
		return 3;
	}
	s5_gpu_inserts(block, max, shards, 300, 1024, 104729u, 5000u);
	const u64 n = attach::launch_activity().app_sync_count();
	c.expect_true("delivered", s5_wait_delivery(m, n));
	gpu_model::deliver_now(true); // what the exit handler runs
	c.expect("EXIT_DELIVERY", s5_word(m, DEVHASH_STATUS_EXIT_DELIVERY), 1);
	printf("RESULT s5-owner-exit: %d wrong\n", c.bad);
	return c.bad == 0 ? 0 : 1; // _exit: a clean exit, the locks go
}

// The mirror's view before the next owner's copy: every live key's value.
std::map<u32, u64> s5_mirror(nv_gpu_device_hash_map_impl *m)
{
	std::map<u32, u64> out;
	const devhash_image img = m->takeover_image();
	for (size_t s = 0; s < img.headers.size(); s++)
		if (state_of(img.headers[s]) == ST_LIVE)
			out[key_of(img.headers[s])] = img.values[s];
	return out;
}

// Test 5 (takeover part): registration fails on a takeover: PHASE stays 2,
// lookups unchanged, the claim given back.
int run_s5_takeover_fail()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	s5_checks c;
	s5_agent a;
	a.open(name);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	const auto before = s5_mirror(m);
	c.expect("PHASE before", m->get_phase(), DEVHASH_PHASE_DEVICE);
	gpu_model::set_devhash_delivery_failures_for_test(false, true);
	c.expect("init", (u64)a.init(), 0);
	gpu_model::set_devhash_delivery_failures_for_test(false, false);
	c.expect("no copy", gpu_model::find_device_hash_copy(m, nullptr), 0);
	c.expect("PHASE kept", m->get_phase(), DEVHASH_PHASE_DEVICE);
	c.expect("OWNER released", m->get_owner_pid(), 0);
	u64 changed = 0;
	for (auto &[k, v] : before) {
		auto p = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
		changed += p == nullptr || *p != v;
	}
	c.expect("lookups changed", changed, 0);
	c.expect_true("keys there", before.size() >= 300);
	c.expect("another process takes over",
		 (u64)s5_other_claims(m, devhash_path::takeover), 0);
	printf("RESULT s5-takeover-fail: %d wrong\n", c.bad);
	return c.bad == 0 ? 0 : 1;
}

// Test 4, second child: the takeover's copy has the same live slots and
// values, each live row its slot-order rank.
int run_s5_takeover()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	s5_checks c;
	s5_agent a;
	a.open(name);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	const devhash_image img = m->takeover_image();
	const auto before = s5_mirror(m);
	c.expect("init", (u64)a.init(), 0);
	u64 shards = 0;
	const CUdeviceptr block = gpu_model::find_device_hash_copy(m, &shards);
	if (block == 0) {
		printf("no copy taken over\n");
		return 4;
	}
	c.expect("PHASE", m->get_phase(), DEVHASH_PHASE_DEVICE);
	c.expect("OWNER", m->get_owner_pid(), (u64)getpid());
	const layout l = layout_for(m->get_max_entries(), shards);
	auto b = s5_read(block, l);
	u64 rank = 0, wrong_slot = 0, wrong_row = 0, wrong_value = 0;
	for (u64 s = 0; s < l.slots; s++) {
		const u64 h = b[slot_offset(l, s) / 8];
		const bool live = state_of(h) == ST_LIVE;
		const bool was = state_of(img.headers[s]) == ST_LIVE;
		if (live != was ||
		    (live && key_of(h) != key_of(img.headers[s]))) {
			wrong_slot++;
			continue;
		}
		if (!live)
			continue;
		if (row_of(h) != rank)
			wrong_row++;
		auto it = before.find(key_of(h));
		if (it == before.end() || s5_value(b, l, row_of(h)) != it->second)
			wrong_value++;
		rank++;
	}
	c.expect("slots differing", wrong_slot, 0);
	c.expect("rows not their slot-order rank", wrong_row, 0);
	c.expect("values differing", wrong_value, 0);
	c.expect("live keys", rank, before.size());
	c.expect("count", b[ctl_offset(CTL_COUNT) / 8], rank);
	c.expect_true("prefill and GPU keys kept", rank >= 320);
	for (u32 k = 1; k <= 20; k++)
		c.expect_true("prefilled key kept", s5_find(b, l, k) >= 0);
	const char *ec = getenv("BPFTIME_DEVHASH_S5_EXPECT_COMPANION");
	const int64_t want_comp = ec ? strtoll(ec, nullptr, 10) : S5_COMP_FD;
	c.expect("companion", (u64)m->get_companion(), (u64)want_comp);
	if (want_comp < 0) {
		// the map now in the companion's slot is never written
		attach::launch_activity().note_app_sync();
		c.expect_true("delivered", s5_wait_delivery(
						   m, attach::launch_activity()
							      .app_sync_count()));
		for (u32 i : { 0u, 2u, 14u }) {
			auto v = (const u64 *)bpftime_map_lookup_elem(S5_COMP_FD,
								      &i);
			c.expect("reused slot untouched", v ? *v : 1, 0);
		}
	}
	printf("RESULT s5-takeover: %d wrong (%" PRIu64 " live)\n", c.bad,
	       rank);
	a.ctx.reset();
	return c.bad == 0 ? 0 : 1;
}

// Test 5: a copy failure and a registration failure on a first copy roll
// back; then a phase-0 delete and a successful copy.
int run_s5_fail()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("fail");
	s5_checks c;
	const u64 max = 64;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, (u32)max))
		return 2;
	for (u32 k = 1; k <= 8; k++) {
		u64 v = k * 3;
		c.expect("prefill", bpftime_map_update_elem(S5_HASH_FD, &k, &v,
							    BPF_ANY),
			 0);
	}
	s5_agent a;
	a.open(name);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	auto rolled_back = [&](const char *what) {
		printf("-- %s\n", what);
		c.expect("no copy", gpu_model::find_device_hash_copy(m, nullptr),
			 0);
		c.expect("PHASE 0", m->get_phase(), DEVHASH_PHASE_CPU);
		c.expect("mirror empty", s5_mirror(m).size(), 0);
		c.expect("OWNER released", m->get_owner_pid(), 0);
		c.expect("no registration",
			 gpu_model::registered_hash_count_for_test(), 0);
		c.expect("another process can make the first copy",
			 (u64)s5_other_claims(m, devhash_path::first_copy), 0);
		u32 k = 3;
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
		c.expect("CPU lookups", v ? *v : 0, 9);
	};
	gpu_model::set_devhash_copy_failure_for_test(true);
	c.expect("init", (u64)a.init(), 0);
	gpu_model::set_devhash_copy_failure_for_test(false);
	rolled_back("copy failure");
	gpu_model::set_devhash_delivery_failures_for_test(false, true);
	c.expect("init", (u64)a.init(), 0);
	gpu_model::set_devhash_delivery_failures_for_test(false, false);
	rolled_back("registration failure");
	gpu_model::set_devhash_copy_hook_for_test(s5_throwing_hook);
	c.expect("init", (u64)a.init(), 0);
	gpu_model::set_devhash_copy_hook_for_test(nullptr);
	rolled_back("an exception in the copy");
	{
		u32 k = 5;
		c.expect("phase-0 delete", bpftime_map_delete_elem(S5_HASH_FD, &k),
			 0);
	}
	c.expect("init", (u64)a.init(), 0);
	u64 shards = 0;
	const CUdeviceptr block = gpu_model::find_device_hash_copy(m, &shards);
	c.expect_true("the copy now", block != 0);
	if (block != 0) {
		const layout l = layout_for(max, shards);
		auto b = s5_read(block, l);
		for (u32 k = 1; k <= 8; k++) {
			const int64_t s = s5_find(b, l, k);
			if (k == 5) {
				c.expect("deleted key absent", s < 0, 1);
				continue;
			}
			c.expect("key on the device", s >= 0, 1);
			if (s >= 0)
				c.expect("value", s5_value(b, l,
							   row_of(b[slot_offset(
									    l,
									    (u64)s) /
								    8])),
					 k * 3);
		}
		c.expect("count", b[ctl_offset(CTL_COUNT) / 8], 7);
	}
	printf("RESULT s5-fail: %d wrong\n", c.bad);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// Test 10: companion binding.
int run_s5_companion()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("companion");
	s5_checks c;
	struct m_ {
		int fd;
		const char *name;
		int type;
		u32 value;
	};
	const m_ maps[] = {
		{ 19, "alpha_st", S5_ARRAY, 8 }, // before its hash map
		{ 20, "alpha", S5_HASH, 8 },
		{ 22, "beta", S5_HASH, 8 },
		{ 23, "beta_st", S5_ARRAY, 8 }, // after
		{ 24, "gamma", S5_HASH, 8 },
		{ 25, "gamma_st", S5_ARRAY, 8 }, // two candidates
		{ 26, "gamma_st", S5_ARRAY, 8 },
		{ 27, "deltadeltadeA", S5_HASH, 8 }, // one 12-byte prefix
		{ 28, "deltadeltadeB", S5_HASH, 8 },
		{ 29, "deltadeltade_st", S5_ARRAY, 8 },
		{ 30, "epsilonepsilon1", S5_HASH, 8 }, // 15 characters
		{ 31, "epsilonepsil_st", S5_ARRAY, 8 },
		{ 32, "zeta", S5_HASH, 8 },
		{ 33, "zeta_st", S5_ARRAY, 4 }, // not 8-byte values
	};
	if (!s5_create_segment(name))
		return 2;
	for (auto &x : maps)
		if (!s5_map(x.fd, x.name, x.type, 4, x.value, 16))
			return 2;
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	const std::pair<int, int64_t> want[] = { { 20, 19 }, { 22, 23 },
						 { 24, -1 }, { 27, -1 },
						 { 28, -1 }, { 30, 31 },
						 { 32, -1 } };
	for (auto &[fd, comp] : want) {
		nv_gpu_device_hash_map_impl *m = s5_hash(fd);
		if (m == nullptr) {
			printf("fd %d: no 1533 object\n", fd);
			c.bad++;
			continue;
		}
		c.expect_true("copied", gpu_model::find_device_hash_copy(
						m, nullptr) != 0);
		if (m->get_companion() != comp) {
			printf("fd %d: companion %" PRId64 ", want %" PRId64 "\n",
			       fd, m->get_companion(), comp);
			c.bad++;
		}
	}
	// the words through bpf_map_lookup_elem, after a delivery
	attach::launch_activity().note_app_sync();
	for (int comp : { 19, 23, 31 }) {
		const auto end = std::chrono::steady_clock::now() +
				 std::chrono::seconds(10);
		u64 got = 0;
		for (;;) {
			u32 k = 0;
			auto v = (const u64 *)bpftime_map_lookup_elem(comp, &k);
			got = v ? *v : 0;
			if (got >= 1 || std::chrono::steady_clock::now() > end)
				break;
			usleep(1000);
		}
		if (got < 1) {
			printf("companion fd %d: no deliveries word\n", comp);
			c.bad++;
		}
		u32 k = 2;
		auto v = (const u64 *)bpftime_map_lookup_elem(comp, &k);
		c.expect("companion owner word", v ? *v : 0, (u64)getpid());
	}
	// unbound candidates stay untouched
	for (int fd : { 25, 26, 29 }) {
		u32 k = 0;
		auto v = (const u64 *)bpftime_map_lookup_elem(fd, &k);
		c.expect("unbound array untouched", v ? *v : 1, 0);
	}
	printf("RESULT s5-companion: %d wrong\n", c.bad);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// Test 11: the hash module fails to load; a 1531 map in the same process
// keeps being delivered.
int run_s5_isolation()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("isolation");
	s5_checks c;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 16) ||
	    !s5_map(S5_COMP_FD, "sums", S5_SUM, 4, 8, 4))
		return 2;
	gpu_model::set_devhash_delivery_failures_for_test(true, false);
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	c.expect_true("hash copy",
		      m && gpu_model::find_device_hash_copy(m, nullptr) != 0);
	auto info = a.basic_info();
	const CUdeviceptr sums = (CUdeviceptr)info[S5_COMP_FD].extra_buffer;
	const u64 s = info[S5_COMP_FD].max_thread_count;
	if (sums == 0 || s == 0) {
		printf("no 1531 copy\n");
		return 3;
	}
	const u64 v77 = 77;
	CK(cuMemcpyHtoD(sums + (1 * s + 0) * 8, &v77, 8));
	CK(cuCtxSynchronize());
	attach::launch_activity().note_app_sync();
	const auto end =
		std::chrono::steady_clock::now() + std::chrono::seconds(10);
	u64 got = 0;
	for (;;) {
		u32 k = 1;
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_COMP_FD, &k);
		got = v ? *v : 0;
		if (got == 77 || std::chrono::steady_clock::now() > end)
			break;
		usleep(1000);
	}
	c.expect("1531 delivered", got, 77);
	c.expect("1533 not delivered", m ? s5_word(m, DEVHASH_STATUS_DELIVERIES) : 1,
		 0);
	c.expect("1533 PHASE", m ? m->get_phase() : 0, DEVHASH_PHASE_DEVICE);
	printf("RESULT s5-isolation: %d wrong\n", c.bad);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// ---- owners that stay, stop, exec or die (tests 2 and 3)
// The owner's data, as in test 4: keys 1..20 prefilled (value k), then
// 300 GPU keys (104729 j + 5000) delivered.
constexpr u32 S5_GPU_KEYS = 300, S5_GPU_MUL = 104729u, S5_GPU_ADD = 5000u;

bool s5_owner_segment(const std::string &name)
{
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 600) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return false;
	// two candidates: the owner binds none
	if (getenv("BPFTIME_DEVHASH_S5_TWO_COMPANIONS") != nullptr &&
	    !s5_map(S5_COMP_FD + 1, "counts_st", S5_ARRAY, 4, 8, 16))
		return false;
	for (u32 k = 1; k <= 20; k++) {
		u64 v = k;
		if (bpftime_map_update_elem(S5_HASH_FD, &k, &v, BPF_ANY) != 0)
			return false;
	}
	return true;
}

std::atomic<int> s5_stop_at{ -1 };
std::atomic<bool> s5_writer_in_flight{ false };
thread_local bool s5_stuck_writer = false;
void s5_hook(devhash_hook_point p, uint64_t arg)
{
	// between passes B and C only in a delivery whose pass B filled slots
	if (p == devhash_hook_point::delivery_between_b_c && arg == 0)
		return;
	if (p == devhash_hook_point::writer_after_inflight_inc &&
	    s5_stuck_writer) {
		s5_writer_in_flight = true;
		for (;;)
			pause(); // in flight until the process dies
	}
	int want = (int)p;
	if (s5_stop_at.compare_exchange_strong(want, -1)) {
		printf("STOPPED %d\n", (int)p);
		fflush(stdout);
		raise(SIGSTOP);
	}
}

void s5_exec_sleep(int)
{
	execl("/bin/sleep", "sleep", "60", (char *)nullptr);
	_exit(98);
}

// The owner that stays: prefill, copy, GPU keys delivered, then READY;
// SIGUSR1 makes it exec sleep (its descriptions are close-on-exec).
int run_s5_hold()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	if (!s5_owner_segment(name))
		return 2;
	s5_agent a;
	a.open(name);
	if (a.init() != 0)
		return 2;
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0) {
		printf("no device copy\n");
		return 3;
	}
	s5_gpu_inserts(block, 600, shards, S5_GPU_KEYS, 1024, S5_GPU_MUL,
		       S5_GPU_ADD);
	if (!s5_wait_delivery(m, attach::launch_activity().app_sync_count())) {
		printf("no delivery\n");
		return 4;
	}
	signal(SIGUSR1, s5_exec_sleep);
	printf("READY %d\n", (int)getpid());
	fflush(stdout);
	for (int i = 0; i < 900; i++)
		usleep(100000); // 90 s at most
	return 0;
}

// Test 2: another agent while the owner holds its claim gets no copy and
// leaves the companion's binding alone.
int run_s5_not_owner()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	const char *o = getenv("BPFTIME_DEVHASH_S5_OWNER");
	const u64 owner = o ? strtoull(o, nullptr, 10) : 0;
	s5_checks c;
	s5_agent a;
	a.open(name);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	const int64_t comp = m->get_companion();
	c.expect("init", (u64)a.init(), 0);
	c.expect("no copy", gpu_model::find_device_hash_copy(m, nullptr), 0);
	c.expect("no registration", gpu_model::registered_hash_count_for_test(),
		 0);
	c.expect("OWNER", m->get_owner_pid(), owner);
	c.expect("PHASE", m->get_phase(), DEVHASH_PHASE_DEVICE);
	c.expect("companion binding unchanged", (u64)m->get_companion(),
		 (u64)comp);
	const char *ec = getenv("BPFTIME_DEVHASH_S5_EXPECT_COMPANION");
	c.expect("companion as the owner left it", (u64)comp,
		 (u64)(ec ? strtoll(ec, nullptr, 10) : S5_COMP_FD));
	u32 k = 1;
	auto v = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
	c.expect("lookups read the mirror", v ? *v : 0, 1);
	u64 one = 1;
	errno = 0;
	c.expect_true("CPU update refused",
		      bpftime_map_update_elem(S5_HASH_FD, &k, &one, BPF_ANY) != 0);
	printf("RESULT s5-not-owner: %d wrong\n", c.bad);
	a.ctx.reset();
	return c.bad == 0 ? 0 : 1;
}

// Test 3: the owner stops (and is killed) at BPFTIME_DEVHASH_S5_STOP:
// claim, seal-wait (a writer of its own in flight), after-seal, or
// between-b-c (in its second delivery).
int run_s5_die()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	const char *st = getenv("BPFTIME_DEVHASH_S5_STOP");
	const std::string stop = st ? st : "";
	if (!s5_owner_segment(name))
		return 2;
	s5_agent a;
	a.open(name);
	set_devhash_hook_for_test(s5_hook);
	if (stop == "between-b-c") {
		if (a.init() != 0)
			return 2;
		nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
		u64 shards = 0;
		const CUdeviceptr block =
			m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
		if (block == 0)
			return 3;
		s5_gpu_inserts(block, 600, shards, S5_GPU_KEYS, 1024,
			       S5_GPU_MUL, S5_GPU_ADD);
		if (!s5_wait_delivery(m,
				      attach::launch_activity().app_sync_count()))
			return 4;
		printf("DELIVERED\n");
		fflush(stdout);
		s5_stop_at = (int)devhash_hook_point::delivery_between_b_c;
		// new keys: the next delivery changes headers
		s5_gpu_inserts(block, 600, shards, 100, 256, 7u, 900000u);
		for (int i = 0; i < 200; i++)
			usleep(100000);
		printf("NOT STOPPED\n");
		return 5;
	}
	if (stop == "seal-wait") {
		std::thread([] {
			s5_stuck_writer = true;
			u32 k = 99;
			u64 v = 1;
			bpftime_map_update_elem(S5_HASH_FD, &k, &v, BPF_ANY);
		}).detach();
		for (int i = 0; i < 5000 && !s5_writer_in_flight; i++)
			usleep(1000);
		if (!s5_writer_in_flight) {
			printf("no writer in flight\n");
			return 6;
		}
		s5_stop_at = (int)devhash_hook_point::seal_waiting;
	} else if (stop == "claim") {
		s5_stop_at = (int)devhash_hook_point::after_claim;
	} else if (stop == "after-seal") {
		s5_stop_at = (int)devhash_hook_point::build_image_start;
	} else {
		printf("unknown stop point %s\n", stop.c_str());
		return 7;
	}
	a.init();
	printf("NOT STOPPED\n");
	return 5;
}

// Test 3, the next agent: maps can still be created (BPFTIME_DEVHASH_S5_
// MAP_CREATE), and its copy keeps every prefilled key and (with
// BPFTIME_DEVHASH_S5_GPU_KEYS) every delivered GPU key.
int run_s5_next_owner()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("owner");
	const bool gpu_keys = getenv("BPFTIME_DEVHASH_S5_GPU_KEYS") != nullptr;
	const bool map_create = getenv("BPFTIME_DEVHASH_S5_MAP_CREATE") != nullptr;
	s5_checks c;
	s5_agent a;
	a.open(name);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	printf("PHASE found %" PRIu64 "\n", m->get_phase());
	if (map_create) {
		bool made = false;
		try {
			made = bpftime_maps_create(
				       30, "later",
				       { .type = (int)bpftime::bpf_map_type::
						 BPF_MAP_TYPE_HASH,
					 .key_size = 4,
					 .value_size = 8,
					 .max_ents = 16 }) == 30;
		} catch (const std::exception &e) {
			printf("map creation threw: %s\n", e.what());
		}
		c.expect_true("a map created after the death", made);
	}
	const auto before = s5_mirror(m);
	if (gpu_keys) {
		// the dead owner's pass B: slots occupied, their headers never
		// published
		const devhash_image img = m->takeover_image();
		u64 opaque = 0;
		for (u64 h : img.headers)
			opaque += h == OPAQUE_WORD;
		c.expect_true("pass B's occupancy left by the dead owner",
			      opaque > 0);
	}
	c.expect("init", (u64)a.init(), 0);
	u64 shards = 0;
	const CUdeviceptr block = gpu_model::find_device_hash_copy(m, &shards);
	if (block == 0) {
		printf("no copy\n");
		return 4;
	}
	c.expect("PHASE", m->get_phase(), DEVHASH_PHASE_DEVICE);
	c.expect("OWNER", m->get_owner_pid(), (u64)getpid());
	const layout l = layout_for(m->get_max_entries(), shards);
	auto b = s5_read(block, l);
	for (u32 k = 1; k <= 20; k++) {
		const int64_t s = s5_find(b, l, k);
		c.expect("prefilled key kept", s >= 0, 1);
		if (s >= 0)
			c.expect("prefilled value",
				 s5_value(b, l, row_of(b[slot_offset(l, (u64)s) / 8])),
				 k);
	}
	u64 live = 0;
	for (u64 s = 0; s < l.slots; s++)
		live += state_of(b[slot_offset(l, s) / 8]) == ST_LIVE;
	if (gpu_keys) {
		u64 lost = 0, wrong = 0;
		for (u32 j = 0; j < S5_GPU_KEYS; j++) {
			const u32 k = j * S5_GPU_MUL + S5_GPU_ADD;
			const int64_t s = s5_find(b, l, k);
			if (s < 0) {
				lost++;
				continue;
			}
			auto it = before.find(k);
			if (it == before.end() ||
			    s5_value(b, l, row_of(b[slot_offset(l, (u64)s) / 8])) !=
				    it->second)
				wrong++;
		}
		c.expect("delivered GPU keys lost", lost, 0);
		c.expect("delivered GPU values differing", wrong, 0);
	} else {
		c.expect("live keys: the prefill", live, 20);
	}
	c.expect("count", b[ctl_offset(CTL_COUNT) / 8], live);
	printf("RESULT s5-next-owner: %d wrong (%" PRIu64 " live)\n", c.bad,
	       live);
	a.ctx.reset();
	return c.bad == 0 ? 0 : 1;
}

// Test 7: CPU prefill, the copy, then GPU inserts and adds on the
// prefilled keys and on new ones.
int run_s5_prefill_gpu()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("prefill");
	s5_checks c;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 600) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	std::map<u32, u64> seeded;
	for (u32 j = 0; j < 100; j++) {
		u32 k = j * 7919u + 1000u;
		u64 v = 5;
		seeded[k] = 5;
		c.expect("prefill", bpftime_map_update_elem(S5_HASH_FD, &k, &v,
							    BPF_ANY),
			 0);
	}
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0)
		return 3;
	// keys 0..99 prefilled, 100..199 new
	auto g = s5_gpu_inserts(block, 600, shards, 200, 2048, 7919u, 1000u);
	c.expect_true("delivered",
		      s5_wait_delivery(m, attach::launch_activity().app_sync_count()));
	u64 wrong = 0;
	for (auto &[k, w] : g.want) {
		const u64 want = w + (seeded.count(k) ? 5 : 0);
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
		if (v == nullptr || *v != want) {
			if (wrong++ < 5)
				printf("key %u: mirror %" PRIu64 ", want %" PRIu64
				       "\n",
				       k, v ? *v : 0, want);
		}
	}
	c.expect("mirror values wrong", wrong, 0);
	// one slot per key on the device
	const layout l = layout_for(600, shards);
	auto b = s5_read(block, l);
	std::map<u32, int> slots_of;
	for (u64 s = 0; s < l.slots; s++) {
		const u64 h = b[slot_offset(l, s) / 8];
		if (state_of(h) == ST_LIVE)
			slots_of[key_of(h)]++;
	}
	u64 doubled = 0;
	for (auto &[k, n] : slots_of)
		doubled += n != 1;
	c.expect("keys in two slots", doubled, 0);
	c.expect("live keys", slots_of.size(), 200);
	u32 w6 = 6 + CNT_EEXIST;
	auto e = (const u64 *)bpftime_map_lookup_elem(S5_COMP_FD, &w6);
	c.expect("companion EEXIST", e ? *e : ~0ull, g.eexist);
	printf("RESULT s5-prefill-gpu: %d wrong (EEXIST %" PRIu64 ")\n", c.bad,
	       g.eexist);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// Test 8: more distinct keys than max_entries: the refused ones.
int run_s5_refused()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("refused");
	s5_checks c;
	const u64 max = 64;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, (u32)max) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0)
		return 3;
	auto g = s5_gpu_inserts(block, max, shards, 200, 200, 7919u, 1000u);
	c.expect_true("delivered",
		      s5_wait_delivery(m, attach::launch_activity().app_sync_count()));
	const layout l = layout_for(max, shards);
	auto b = s5_read(block, l);
	u64 refused = 0, live = 0;
	for (u64 s = 0; s < l.slots; s++) {
		const u64 h = b[slot_offset(l, s) / 8];
		refused += state_of(h) == ST_REFUSED;
		live += state_of(h) == ST_LIVE;
	}
	auto word = [&](u32 i) -> u64 {
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_COMP_FD, &i);
		return v ? *v : ~0ull;
	};
	c.expect_true("some refused", g.e2big > 0 && refused > 0);
	c.expect("companion E2BIG", word(6 + CNT_E2BIG), g.e2big);
	c.expect("companion refused slots", word(15), refused);
	c.expect("companion live", word(14), live);
	c.expect("live", live, max);
	u64 wrong = 0;
	for (auto &[k, want] : g.want) {
		auto v = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &k);
		if (want == 0)
			wrong += v != nullptr;
		else
			wrong += v == nullptr || *v != want;
	}
	c.expect("mirror wrong", wrong, 0);
	printf("RESULT s5-refused: %d wrong (E2BIG %" PRIu64 ", refused slots %" PRIu64
	       ")\n",
	       c.bad, g.e2big, refused);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// Test 9: the tool closes its fds while the owner delivers: the pinned
// objects stay.
int run_s5_close()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("close");
	s5_checks c;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 600) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	s5_agent a;
	a.open(name);
	c.expect("init", (u64)a.init(), 0);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0)
		return 3;
	u32 zero = 0;
	auto words = (const u64 *)bpftime_map_lookup_elem(S5_COMP_FD, &zero);
	if (words == nullptr)
		return 3;
	const u64 destroyed = devhash_destroyed_for_test();
	bpftime_close(S5_HASH_FD);
	bpftime_close(S5_COMP_FD);
	c.expect("hash fd closed", bpftime_is_map_fd(S5_HASH_FD), 0);
	c.expect("1533 object destroyed", devhash_destroyed_for_test() - destroyed,
		 0);
	s5_gpu_inserts(block, 600, shards, 100, 512, 7919u, 1000u);
	c.expect_true("delivered after the close",
		      s5_wait_delivery(m, attach::launch_activity().app_sync_count()));
	c.expect_true("companion deliveries", words[0] >= 1);
	c.expect("companion live", words[14], 100);
	c.expect("1533 object destroyed", devhash_destroyed_for_test() - destroyed,
		 0);
	printf("RESULT s5-close: %d wrong\n", c.bad);
	a.ctx.reset();
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// The tool closes one of two companion candidates while the owner runs.
int run_s5_close_candidate()
{
	const std::string name = s5_segment_name("owner");
	bpftime_destroy_global_shm();
	setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
	bpftime_initialize_global_shm(shm_open_type::SHM_OPEN_ONLY);
	bpftime_close(S5_COMP_FD + 1);
	printf("RESULT s5-close-candidate: 0 wrong\n");
	return 0;
}

// Test 10, last case: the tool closes the companion after the owner's
// exit and another map takes its slot.
int run_s5_reuse_companion()
{
	const std::string name = s5_segment_name("owner");
	bpftime_destroy_global_shm();
	setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
	bpftime_initialize_global_shm(shm_open_type::SHM_OPEN_ONLY);
	bpftime_close(S5_COMP_FD);
	if (!s5_map(S5_COMP_FD, "other", S5_ARRAY, 4, 8, 16))
		return 2;
	printf("RESULT s5-reuse-companion: 0 wrong\n");
	return 0;
}

// The claim check's merged locks, end to end: this agent writes before its
// copy with writer slot 255 (another description holds 0..254), so its one
// description holds slot 255 and the claim's byte 256, which the kernel
// shows as one lock range; the owner must keep delivering.
int run_s5_slot255()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("slot255");
	s5_checks c;
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 600) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	s5_agent a;
	a.open(name);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	const int other = open(("/dev/shm/" + name).c_str(), O_RDWR | O_CLOEXEC);
	if (other < 0)
		return 3;
	for (u64 i = 0; i < 255; i++) {
		struct flock fl {};
		fl.l_type = F_WRLCK;
		fl.l_whence = SEEK_SET;
		fl.l_start = (off_t)(m->lock_base() + i);
		fl.l_len = 1;
		if (fcntl(other, F_OFD_SETLK, &fl) != 0)
			return 3;
	}
	u32 k = 1;
	u64 v = 1;
	c.expect("a write before the copy (writer slot 255)",
		 bpftime_map_update_elem(S5_HASH_FD, &k, &v, BPF_ANY), 0);
	c.expect("init", (u64)a.init(), 0);
	u64 shards = 0;
	const CUdeviceptr block = gpu_model::find_device_hash_copy(m, &shards);
	if (block == 0) {
		printf("no copy\n");
		return 4;
	}
	c.expect_true("the claim held", m->still_holds_claim());
	auto g = s5_gpu_inserts(block, 600, shards, 100, 512, 7919u, 1000u);
	c.expect_true("delivered",
		      s5_wait_delivery(m, attach::launch_activity().app_sync_count()));
	u64 wrong = 0;
	for (auto &[key, want] : g.want) {
		auto p = (const u64 *)bpftime_map_lookup_elem(S5_HASH_FD, &key);
		wrong += p == nullptr || *p != want;
	}
	c.expect("mirror wrong", wrong, 0);
	c.expect("still registered", gpu_model::registered_hash_count_for_test(),
		 1);
	printf("RESULT s5-slot255: %d wrong\n", c.bad);
	a.ctx.reset();
	close(other);
	shared_memory_object::remove(name.c_str());
	return c.bad == 0 ? 0 : 1;
}

// A real exit with a 1533 map registered: the exit handler stops the
// delivery and writes the exit words before the segment goes. The agent's
// context is a static, constructed before the delivery's exit handler is
// registered, as the agent's is (its destructor runs after the handler).
int run_s5_exit()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("exit");
	if (!s5_create_segment(name) ||
	    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 600) ||
	    !s5_map(S5_COMP_FD, "counts_st", S5_ARRAY, 4, 8, 16))
		return 2;
	static s5_agent a;
	a.open(name);
	if (a.init() != 0)
		return 2;
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	u64 shards = 0;
	const CUdeviceptr block =
		m ? gpu_model::find_device_hash_copy(m, &shards) : 0;
	if (block == 0)
		return 3;
	s5_gpu_inserts(block, 600, shards, 100, 512, 7919u, 1000u);
	if (!s5_wait_delivery(m, attach::launch_activity().app_sync_count()))
		return 4;
	printf("EXITING %" PRIu64 " syncs\n",
	       attach::launch_activity().app_sync_count());
	fflush(stdout);
	exit(0); // atexit handlers, static destructors, the segment unmapped
}

// After the exit above: the exit words.
int run_s5_after_exit()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("exit");
	s5_checks c;
	bpftime_destroy_global_shm();
	setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
	bpftime_initialize_global_shm(shm_open_type::SHM_OPEN_ONLY);
	nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
	if (m == nullptr)
		return 3;
	c.expect("EXIT_DELIVERY", s5_word(m, DEVHASH_STATUS_EXIT_DELIVERY), 1);
	c.expect("SYNCS_AT_EXIT", s5_word(m, DEVHASH_STATUS_SYNCS_AT_EXIT), 1);
	c.expect("SYNCS_COVERED = SYNCS_AT_EXIT",
		 s5_word(m, DEVHASH_STATUS_SYNCS_COVERED),
		 s5_word(m, DEVHASH_STATUS_SYNCS_AT_EXIT));
	c.expect("LAUNCHES_AFTER_LAST_SYNC",
		 s5_word(m, DEVHASH_STATUS_LAUNCHES_AFTER_LAST_SYNC), 0);
	c.expect("PHASE", m->get_phase(), DEVHASH_PHASE_DEVICE);
	c.expect("keys in the mirror", s5_mirror(m).size(), 100);
	printf("RESULT s5-after-exit: %d wrong\n", c.bad);
	return c.bad == 0 ? 0 : 1;
}

// The pre-pass's gate (D11a): no copy without a CUDA link, nor in the
// direct run (bpftimetool cuda); the map stays the CPU's.
int run_s5_gate()
{
	if (!use_primary_context())
		return 0;
	const std::string name = s5_segment_name("gate");
	const std::string name2 = name + "-direct";
	s5_checks c;
	{
		// the program alone, no link
		bpftime_destroy_global_shm();
		setenv("BPFTIME_GLOBAL_SHM_NAME", name.c_str(), 1);
		bpftime_initialize_global_shm(shm_open_type::SHM_REMOVE_AND_CREATE);
		runtime_config config;
		config.set_vm_name("llvm");
		shm_holder.global_shared_memory.set_runtime_config(
			std::move(config));
		if (bpftime_progs_create(S5_PROG_FD, S5_PROG, 2, "cuda__probe",
					 BPF_PROG_TYPE_KPROBE) != S5_PROG_FD ||
		    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 16))
			return 2;
		s5_agent a;
		a.open(name);
		c.expect("init", (u64)a.init(), 0);
		nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
		if (m == nullptr)
			return 3;
		c.expect("no copy without a CUDA link",
			 gpu_model::find_device_hash_copy(m, nullptr), 0);
		c.expect("PHASE 0", m->get_phase(), DEVHASH_PHASE_CPU);
		u32 k = 1;
		u64 v = 5;
		c.expect("CPU update", bpftime_map_update_elem(S5_HASH_FD, &k, &v,
							       BPF_ANY),
			 0);
		a.ctx.reset();
	}
	const std::string name3 = name + "-noattach";
	{
		// a CUDA link, but this agent handles no CUDA attach
		if (!s5_create_segment(name3) ||
		    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 16))
			return 2;
		s5_agent a;
		a.open(name3, false);
		c.expect("init", (u64)a.init(), 0);
		nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
		if (m == nullptr)
			return 3;
		c.expect("no copy without a CUDA attach",
			 gpu_model::find_device_hash_copy(m, nullptr), 0);
		c.expect("PHASE 0 without a CUDA attach", m->get_phase(),
			 DEVHASH_PHASE_CPU);
		a.ctx.reset();
	}
	// last: the copy registers a delivery, which keeps using this segment
	{
		// a CUDA link, in the direct run; then an agent's init
		if (!s5_create_segment(name2) ||
		    !s5_map(S5_HASH_FD, "counts", S5_HASH, 4, 8, 16))
			return 2;
		s5_agent a;
		a.open(name2);
		a.ctx->set_direct_run(true);
		c.expect("init", (u64)a.init(), 0);
		nv_gpu_device_hash_map_impl *m = s5_hash(S5_HASH_FD);
		if (m == nullptr)
			return 3;
		c.expect("no copy in the direct run",
			 gpu_model::find_device_hash_copy(m, nullptr), 0);
		c.expect("PHASE 0 in the direct run", m->get_phase(),
			 DEVHASH_PHASE_CPU);
		c.expect("no claim in the direct run", m->get_owner_pid(), 0);
		a.ctx->set_direct_run(false);
		c.expect("init", (u64)a.init(), 0);
		c.expect_true("the copy with a CUDA link",
			      gpu_model::find_device_hash_copy(m, nullptr) != 0);
		a.ctx.reset();
	}
	printf("RESULT s5-gate: %d wrong\n", c.bad);
	shared_memory_object::remove(name.c_str());
	shared_memory_object::remove(name2.c_str());
	shared_memory_object::remove(name3.c_str());
	return c.bad == 0 ? 0 : 1;
}

// ------------------------------------------------- children
const char *CHILD_ENV = "BPFTIME_DEVHASH_GPU_CHILD";

struct child_result {
	int status; // exit status; -1 killed at the deadline
	std::string output;
};

using child_env = std::vector<std::pair<std::string, std::string>>;

child_result run_child(const std::string &what, std::chrono::seconds deadline,
		       const child_env &env = {})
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
		for (auto &[k, v] : env)
			setenv(k.c_str(), v.c_str(), 1);
		execl("/proc/self/exe", "bpftime_runtime_tests",
		      "[.devhash-gpu-child]", "-o", "/dev/null", nullptr);
		_exit(127);
	}
	close(out[1]);
	child_result r{ -1, "" };
	const auto end = std::chrono::steady_clock::now() + deadline;
	char buf[4096];
	for (;;) {
		const auto left = std::chrono::duration_cast<
			std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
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
		// still running at the deadline (or about to end): wait a moment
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
	return use_primary_context();
}

void check_child(const char *what, std::chrono::seconds deadline,
		 const child_env &env = {})
{
	const child_result r = run_child(what, deadline, env);
	INFO("child " << what << " status " << r.status << "\n" << r.output);
	CHECK(r.status == 0);
}
} // namespace

// The child: runs the configuration named in its environment.
TEST_CASE("Device hash GPU child", "[.devhash-gpu-child]")
{
	const char *what = getenv(CHILD_ENV);
	if (what == nullptr)
		return;
	const std::string w = what;
	int rc;
	if (w == "full-directory")
		rc = run_full_directory();
	else if (w == "abi")
		rc = run_abi();
	else if (w == "hash-snapshot")
		rc = run_hash_snapshot();
	else if (w == "routed")
		rc = run_routed();
	else if (w.rfind("kw-", 0) == 0)
		rc = run_keyword(w);
	else if (w.rfind("s7-", 0) == 0)
		rc = run_s7(w);
	else if (w == "s5-first")
		rc = run_s5_first();
	else if (w == "s5-e2e")
		rc = run_s5_e2e();
	else if (w == "s5-owner-exit")
		rc = run_s5_owner_exit();
	else if (w == "s5-takeover-fail")
		rc = run_s5_takeover_fail();
	else if (w == "s5-takeover")
		rc = run_s5_takeover();
	else if (w == "s5-fail")
		rc = run_s5_fail();
	else if (w == "s5-companion")
		rc = run_s5_companion();
	else if (w == "s5-isolation")
		rc = run_s5_isolation();
	else if (w == "s5-gate")
		rc = run_s5_gate();
	else if (w == "s5-slot255")
		rc = run_s5_slot255();
	else if (w == "s5-exit")
		rc = run_s5_exit();
	else if (w == "s5-after-exit")
		rc = run_s5_after_exit();
	else if (w == "s5-hold")
		rc = run_s5_hold();
	else if (w == "s5-not-owner")
		rc = run_s5_not_owner();
	else if (w == "s5-die")
		rc = run_s5_die();
	else if (w == "s5-next-owner")
		rc = run_s5_next_owner();
	else if (w == "s5-prefill-gpu")
		rc = run_s5_prefill_gpu();
	else if (w == "s5-refused")
		rc = run_s5_refused();
	else if (w == "s5-close")
		rc = run_s5_close();
	else if (w == "s5-reuse-companion")
		rc = run_s5_reuse_companion();
	else if (w == "s5-close-candidate")
		rc = run_s5_close_candidate();
	else if (const stress_config *c = find_config(w))
		rc = run_stress(*c);
	else {
		printf("unknown configuration %s\n", what);
		rc = 99;
	}
	fflush(stdout);
	_exit(rc);
}

TEST_CASE("Device hash map on the GPU: round two's runs", "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what : { "a", "b", "c", "e", "g", "h" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(600));
		}
	}
}

TEST_CASE("Device hash map on the GPU: run d on S2's images",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("d-image", std::chrono::seconds(600));
	check_child("d-takeover", std::chrono::seconds(600));
}

TEST_CASE("Device hash map on the GPU: the controls fail their checks",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what : { "ctl1", "ctl2", "ctl5", "ctl6" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(900));
		}
	}
}

TEST_CASE("Device hash map on the GPU: the shipped build",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("shipped-a", std::chrono::seconds(600));
	check_child("shipped-b", std::chrono::seconds(600));
	check_child("shipped-checks-ctl6", std::chrono::seconds(600));
}

TEST_CASE("Device hash map on the GPU: walks end on a full directory",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("f", std::chrono::seconds(300));
	check_child("full-directory", std::chrono::seconds(60));
}

TEST_CASE("Device hash map on the GPU: opaque slots are walked past",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("opaque-0", std::chrono::seconds(60));
	check_child("opaque-1000", std::chrono::seconds(60));
}

TEST_CASE("Device hash map on the GPU: results as the routing pass calls them",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("abi", std::chrono::seconds(60));
}

// S3.10: the shared trampoline's 1533 branches answer without a host call.
namespace
{
const char TRAMPOLINE_KERNELS[] = R"PTX(
.visible .entry devhash_tramp(
	.param .u64 p_map, .param .u64 p_out)
{
	.local .align 8 .b8 depot[16];
	.reg .b64 %SP;
	.reg .b64 %SPL;
	.reg .b64 %rd<16>;
	mov.u64 %SPL, depot;
	cvta.local.u64 %SP, %SPL;
	ld.param.u64 %rd1, [p_map];
	ld.param.u64 %rd4, [p_out];
	mov.u64 %rd2, 7;
	mov.u64 %rd5, 1;
	st.local.u64 [%SPL], %rd2;
	st.local.u64 [%SPL+8], %rd5;
	add.s64 %rd6, %SP, 8;
	mov.u64 %rd7, 0;
	mov.u64 %rd3, 1;
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %SP;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd7;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd7;
	.param .b64 param4;
	st.param.b64 [param4+0], %rd7;
	.param .b64 retval0;
	call.uni (retval0), _bpf_helper_ext_0001, (param0, param1, param2, param3, param4);
	ld.param.b64 %rd8, [retval0+0];
	}
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %SP;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd6;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd3;
	.param .b64 param4;
	st.param.b64 [param4+0], %rd7;
	.param .b64 retval0;
	call.uni (retval0), _bpf_helper_ext_0002, (param0, param1, param2, param3, param4);
	ld.param.b64 %rd9, [retval0+0];
	}
	{
	.param .b64 param0;
	st.param.b64 [param0+0], %rd1;
	.param .b64 param1;
	st.param.b64 [param1+0], %SP;
	.param .b64 param2;
	st.param.b64 [param2+0], %rd7;
	.param .b64 param3;
	st.param.b64 [param3+0], %rd7;
	.param .b64 param4;
	st.param.b64 [param4+0], %rd7;
	.param .b64 retval0;
	call.uni (retval0), _bpf_helper_ext_0003, (param0, param1, param2, param3, param4);
	ld.param.b64 %rd10, [retval0+0];
	}
	st.u64 [%rd4], %rd8;
	st.u64 [%rd4+8], %rd9;
	st.u64 [%rd4+16], %rd10;
	ret;
}
)PTX";
} // namespace

TEST_CASE("The trampoline answers 1533 calls without a host call",
	  "[gpu-devhash-device]")
{
	if (!use_primary_context())
		SKIP("no GPU");
	counting_host host;
	cuda_test::test_module module(TRAMPOLINE_KERNELS);
	module.set_comm(host.comm_on_device);
	const int fd = 3;
	device_buffer out(3 * sizeof(uint64_t));
	device_buffer fake_block(4096);
	for (void *extra : { (void *)nullptr, (void *)(uintptr_t)fake_block.ptr }) {
		INFO("extra_buffer " << extra);
		attach::MapBasicInfo info{};
		info.enabled = true;
		info.key_size = 4;
		info.value_size = 8;
		info.max_entries = 16;
		info.map_type = 1533;
		info.extra_buffer = extra;
		info.max_thread_count = SHARDS;
		module.set_map_info(fd, info);
		module.launch("devhash_tramp", 1, 1, { (uint64_t)fd, out.ptr });
		const auto r = out.read();
		CHECK(r[0] == 0); // lookup: NULL
		CHECK((int64_t)r[1] == -1); // update: no device path here
		CHECK((int64_t)r[2] == -22); // delete: EINVAL
	}
	CHECK(host.served.load() == 0);
}

TEST_CASE("The hash snapshot stages headers and live rows and counters",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("hash-snapshot", std::chrono::seconds(60));
}

TEST_CASE("The hash snapshot acquires the headers", "[gpu-devhash-device]")
{
	const std::string all = gpu_model::hash_snapshot_ptx_for_test();
	// one entry's text
	auto entry = [&](const std::string &name) {
		const size_t a = all.find(".visible .entry " + name + "(");
		REQUIRE(a != std::string::npos);
		const size_t b = all.find(".visible .entry ", a + 1);
		return all.substr(a, b == std::string::npos ? std::string::npos :
								     b - a);
	};
	auto count = [](const std::string &ptx, const std::string &x) {
		size_t n = 0;
		for (size_t p = ptx.find(x); p != std::string::npos;
		     p = ptx.find(x, p + 1))
			n++;
		return n;
	};
	const std::string ptx = entry("bpftime_model_hash_snapshot");
	// the header load: acquire, the pair of the inserts' release
	CHECK(count(ptx, "ld.acquire.gpu.global.b64") == 1);
	// rows, single words, counters and the count: strong, relaxed
	CHECK(count(ptx, "ld.relaxed.gpu.global.u64") == 4);
	// nothing else loads from the block
	CHECK(count(ptx, "ld.global") == 0);
	CHECK(count(ptx, "ld.u64") == 0);
	// plan step S7: the count read first is an acquire, alone
	const std::string cnt = entry("bpftime_model_hash_count");
	CHECK(count(cnt, "ld.acquire.gpu.global.b64") == 1);
	CHECK(count(cnt, "ld.relaxed") == 0);
	CHECK(count(cnt, "ld.global") == 0);
	// a skipped delivery's rows read: the snapshot's relaxed loads of
	// rows, single words, counters and the count; no header load
	const std::string rows = entry("bpftime_model_hash_rows");
	CHECK(count(rows, "ld.relaxed.gpu.global.u64") == 4);
	CHECK(count(rows, "ld.acquire") == 0);
	CHECK(count(rows, "ld.global") == 0);
	CHECK(count(rows, "ld.u64") == 0);
}

TEST_CASE("Routed 1533 calls agree with the walk on the GPU",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("routed", std::chrono::seconds(120));
}

TEST_CASE("A delivery skips the directory when no key arrived",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *what : { "s7-skip", "s7-newkey", "s7-held", "s7-order" }) {
		SECTION(what)
		{
			check_child(what, std::chrono::seconds(120));
		}
	}
}

TEST_CASE("A count read after the directory misses a key as predicted",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s7-ctl-order", std::chrono::seconds(120));
}

TEST_CASE("Constant keys' words give the walk's pointer for every preset",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("kw-below", std::chrono::seconds(120));
	check_child("kw-above", std::chrono::seconds(120));
}

TEST_CASE("Constant keys' words: the controls fail as predicted",
	  "[gpu-devhash-device]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("kw-ctl-zero", std::chrono::seconds(120));
	check_child("kw-ctl-row", std::chrono::seconds(120));
	check_child("kw-ctl-nokey", std::chrono::seconds(120));
}

// ---- S5: the copy and the delivery in the agent (plan S5 tests)

TEST_CASE("S5: the first copy and later links keep its base",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-first", std::chrono::seconds(120));
}

TEST_CASE("S5: GPU inserts reach the mirror and the companion exactly",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-e2e", std::chrono::seconds(120));
}

TEST_CASE("S5: failed first copies roll back",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-fail", std::chrono::seconds(120));
}

TEST_CASE("S5: companion status arrays bind by name",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-companion", std::chrono::seconds(120));
}

TEST_CASE("S5: a failing hash module leaves 1531 deliveries going",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-isolation", std::chrono::seconds(120));
}

TEST_CASE("S5: no copy without a CUDA link or in the direct run",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-gate", std::chrono::seconds(120));
}

TEST_CASE("S5: takeover after the owner's clean exit",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	const std::string name =
		"bpftime-s5-takeover-" + std::to_string(getpid());
	const child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name } };
	for (const char *what :
	     { "s5-owner-exit", "s5-takeover-fail", "s5-takeover" }) {
		const child_result r =
			run_child(what, std::chrono::seconds(120), env);
		INFO("child " << what << " status " << r.status << "\n"
			      << r.output);
		CHECK(r.status == 0);
		if (r.status != 0)
			break;
	}
	shared_memory_object::remove(name.c_str());
}

namespace
{
// A child that keeps running while the parent acts on it.
struct live_child {
	pid_t pid = -1;
	int fd = -1;
	std::string out;
};

live_child spawn_child(const std::string &what, const child_env &env)
{
	int out[2];
	REQUIRE(pipe(out) == 0);
	live_child c;
	c.pid = fork();
	REQUIRE(c.pid >= 0);
	if (c.pid == 0) {
		dup2(out[1], STDOUT_FILENO);
		close(out[0]);
		close(out[1]);
		setenv(CHILD_ENV, what.c_str(), 1);
		setenv("SPDLOG_LEVEL", "off", 1);
		for (auto &[k, v] : env)
			setenv(k.c_str(), v.c_str(), 1);
		execl("/proc/self/exe", "bpftime_runtime_tests",
		      "[.devhash-gpu-child]", "-o", "/dev/null", nullptr);
		_exit(127);
	}
	close(out[1]);
	c.fd = out[0];
	return c;
}

// reads the child's output until it holds marker (false: EOF or timeout)
bool wait_for_output(live_child &c, const std::string &marker,
		     std::chrono::seconds t)
{
	const auto end = std::chrono::steady_clock::now() + t;
	char buf[4096];
	while (c.out.find(marker) == std::string::npos) {
		const auto left = std::chrono::duration_cast<
			std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
		if (left.count() <= 0)
			return false;
		struct pollfd pfd = { c.fd, POLLIN, 0 };
		if (poll(&pfd, 1, (int)std::min<long>(left.count(), 500)) > 0) {
			const ssize_t n = read(c.fd, buf, sizeof(buf));
			if (n <= 0)
				return false;
			c.out.append(buf, (size_t)n);
		}
	}
	return true;
}

void kill_child(live_child &c)
{
	if (c.pid > 0) {
		kill(c.pid, SIGKILL);
		int st = 0;
		waitpid(c.pid, &st, 0);
		c.pid = -1;
	}
	if (c.fd >= 0) {
		close(c.fd);
		c.fd = -1;
	}
}

bool runs_sleep(pid_t pid)
{
	char path[64], target[256];
	snprintf(path, sizeof(path), "/proc/%d/exe", (int)pid);
	const ssize_t n = readlink(path, target, sizeof(target) - 1);
	if (n <= 0)
		return false;
	target[n] = 0;
	return strstr(target, "sleep") != nullptr;
}

void check_run(const char *what, const child_env &env)
{
	const child_result r = run_child(what, std::chrono::seconds(120), env);
	INFO("child " << what << " status " << r.status << "\n" << r.output);
	CHECK(r.status == 0);
}
} // namespace

TEST_CASE("S5: no copy for another agent while the owner runs or is stopped "
	  "and a takeover once it execs",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	const std::string name = "bpftime-s5-hold-" + std::to_string(getpid());
	child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name } };
	live_child holder = spawn_child("s5-hold", env);
	const bool ready =
		wait_for_output(holder, "READY", std::chrono::seconds(120));
	INFO("holder: " << holder.out);
	REQUIRE(ready);
	env.push_back({ "BPFTIME_DEVHASH_S5_OWNER", std::to_string(holder.pid) });
	check_run("s5-not-owner", env); // running
	kill(holder.pid, SIGSTOP);
	check_run("s5-not-owner", env); // stopped
	kill(holder.pid, SIGCONT);
	kill(holder.pid, SIGUSR1); // exec
	bool execd = false;
	for (int i = 0; i < 200 && !execd; i++) {
		execd = runs_sleep(holder.pid);
		usleep(50000);
	}
	CHECK(execd);
	check_run("s5-takeover", env);
	kill_child(holder);
	shared_memory_object::remove(name.c_str());
}

TEST_CASE("S5: another agent leaves an unbound companion unbound",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	const std::string name = "bpftime-s5-unbound-" + std::to_string(getpid());
	child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name },
			  { "BPFTIME_DEVHASH_S5_TWO_COMPANIONS", "1" } };
	live_child holder = spawn_child("s5-hold", env);
	const bool ready =
		wait_for_output(holder, "READY", std::chrono::seconds(120));
	INFO("holder: " << holder.out);
	REQUIRE(ready);
	env.push_back({ "BPFTIME_DEVHASH_S5_OWNER", std::to_string(holder.pid) });
	env.push_back({ "BPFTIME_DEVHASH_S5_EXPECT_COMPANION", "-1" });
	// one candidate left: a non-owner must still not bind it
	check_run("s5-close-candidate", env);
	check_run("s5-not-owner", env);
	kill_child(holder);
	shared_memory_object::remove(name.c_str());
}

TEST_CASE("S5: takeover after the owner is killed",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	const std::string name = "bpftime-s5-killed-" + std::to_string(getpid());
	const child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name } };
	live_child holder = spawn_child("s5-hold", env);
	const bool ready =
		wait_for_output(holder, "READY", std::chrono::seconds(120));
	INFO("holder: " << holder.out);
	REQUIRE(ready);
	kill_child(holder);
	check_run("s5-takeover", env);
	shared_memory_object::remove(name.c_str());
}

TEST_CASE("S5: owner deaths after the claim or in the seal wait or after the "
	  "seal or between passes B and C",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	for (const char *stop :
	     { "claim", "seal-wait", "after-seal", "between-b-c" }) {
		SECTION(stop)
		{
			const std::string name = std::string("bpftime-s5-die-") +
						 stop + "-" +
						 std::to_string(getpid());
			child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name },
					  { "BPFTIME_DEVHASH_S5_STOP", stop } };
			live_child owner = spawn_child("s5-die", env);
			const bool stopped = wait_for_output(
				owner, "STOPPED", std::chrono::seconds(120));
			INFO("owner: " << owner.out);
			CHECK(stopped);
			kill_child(owner);
			if (std::string(stop) == "between-b-c")
				env.push_back({ "BPFTIME_DEVHASH_S5_GPU_KEYS", "1" });
			if (std::string(stop) == "seal-wait")
				env.push_back(
					{ "BPFTIME_DEVHASH_S5_MAP_CREATE", "1" });
			if (stopped)
				check_run("s5-next-owner", env);
			shared_memory_object::remove(name.c_str());
		}
	}
}

TEST_CASE("S5: a companion closed and its slot reused before a takeover is "
	  "not bound",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	const std::string name = "bpftime-s5-reuse-" + std::to_string(getpid());
	const child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name },
				{ "BPFTIME_DEVHASH_S5_EXPECT_COMPANION", "-1" } };
	for (const char *what :
	     { "s5-owner-exit", "s5-reuse-companion", "s5-takeover" }) {
		const child_result r =
			run_child(what, std::chrono::seconds(120), env);
		INFO("child " << what << " status " << r.status << "\n"
			      << r.output);
		CHECK(r.status == 0);
		if (r.status != 0)
			break;
	}
	shared_memory_object::remove(name.c_str());
}

TEST_CASE("S5: delivered inside the application's sync call",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-e2e", std::chrono::seconds(120),
		    { { "BPFTIME_GPU_DELIVERY_AT_SYNC", "1" } });
}

TEST_CASE("S5: GPU inserts on prefilled keys", "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-prefill-gpu", std::chrono::seconds(120));
}

TEST_CASE("S5: keys past max_entries are refused and counted",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-refused", std::chrono::seconds(120));
}

TEST_CASE("S5: the tool's close leaves the delivered objects",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-close", std::chrono::seconds(120));
}

TEST_CASE("S5: an owner on writer slot 255 keeps delivering",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	check_child("s5-slot255", std::chrono::seconds(120));
}

TEST_CASE("S5: a real exit with a device hash map registered",
	  "[gpu-devhash-device][gpu-devhash-s5]")
{
	if (!have_gpu())
		SKIP("no GPU");
	const std::string name = "bpftime-s5-exit-" + std::to_string(getpid());
	const child_env env = { { "BPFTIME_DEVHASH_S5_SHM", name } };
	// exit status 0, not a signal (run_child reports a signal as -2)
	const child_result r = run_child("s5-exit", std::chrono::seconds(120), env);
	INFO("child s5-exit status " << r.status << "\n" << r.output);
	CHECK(r.status == 0);
	CHECK(r.output.find("EXITING") != std::string::npos);
	if (r.status == 0)
		check_run("s5-after-exit", env);
	shared_memory_object::remove(name.c_str());
}
