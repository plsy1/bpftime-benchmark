// GPU tests of 1532's two lookup paths (plan gpu/opt-plan-20261207, step
// S1): a lookup with a constant map fd, which the routing pass makes inline,
// and one through the trampoline's helper 1 must give every thread the same
// slot, numbered warp-adjacent (the block's linear number x the block size +
// the thread's linear number in its block, x fastest), for one-, two- and
// three-dimensional launches; a thread past the map's thread count gets NULL
// from both. The control breaks the inline number and must be caught.
#include "cuda_test_support.hpp"
#include "nv_thread_local_routing.hpp"
#include "nv_attach_impl.hpp"
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace bpftime;
using cuda_test::counting_host;
using cuda_test::device_buffer;
using cuda_test::use_primary_context;

namespace
{
typedef uint64_t u64;
constexpr int FD = 14;
constexpr u64 THREADS = 4096; // the map's thread count
constexpr u64 ENTRIES = 2;
constexpr u64 KEY = 1; // the probe's key: the second row

// The probe as llvmbpf emits a lookup of key 1, twice: map 14 as a constant
// (routed inline) and map test_fd from memory (the trampoline). Each thread
// writes both pointers and its coordinates at its place in the old
// (x, y, z) numbering, a bijection over the launch independent of the one
// tested: out[4 g] inline, out[4 g + 1] called, out[4 g + 2] ctaid
// (x | y << 20 | z << 40), out[4 g + 3] tid (x | y << 16 | z << 32).
const char PROBE[] = R"PTX(
.visible .global .align 8 .u64 test_out;
.visible .global .align 8 .u64 test_fd;
.visible .func __retprobe_func__da_k()
{
	.local .align 8 .b8 	__local_depot0[16];
	.reg .b64 	%SP;
	.reg .b64 	%SPL;
	.reg .b32 	%r<24>;
	.reg .b64 	%rd<64>;
	mov.u64 	%SPL, __local_depot0;
	cvta.local.u64 	%SP, %SPL;
	add.u64 	%rd2, %SP, 16;
	mov.u32 	%r5, 1;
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
	ld.global.u64 	%rd53, [test_fd];
	{ // callseq 2, 0
	.reg .b32 temp_param_reg;
	.param .b64 param0;
	st.param.b64 	[param0+0], %rd53;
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
	ld.param.b64 	%rd56, [retval0+0];
	} // callseq 2
	mov.u32 	%r1, %ctaid.x;
	mov.u32 	%r2, %ntid.x;
	mov.u32 	%r3, %tid.x;
	mov.u32 	%r6, %ctaid.y;
	mov.u32 	%r7, %ntid.y;
	mov.u32 	%r8, %tid.y;
	mov.u32 	%r9, %ctaid.z;
	mov.u32 	%r10, %ntid.z;
	mov.u32 	%r11, %tid.z;
	mov.u32 	%r12, %nctaid.x;
	mov.u32 	%r13, %nctaid.y;
	mad.lo.u32 	%r14, %r1, %r2, %r3;
	mad.lo.u32 	%r15, %r6, %r7, %r8;
	mad.lo.u32 	%r16, %r9, %r10, %r11;
	mul.lo.u32 	%r17, %r12, %r2;
	mul.lo.u32 	%r18, %r13, %r7;
	mul.wide.u32 	%rd20, %r17, %r18;
	cvt.u64.u32 	%rd21, %r16;
	mul.lo.u64 	%rd20, %rd20, %rd21;
	mul.wide.u32 	%rd22, %r15, %r17;
	add.u64 	%rd20, %rd20, %rd22;
	cvt.u64.u32 	%rd23, %r14;
	add.u64 	%rd20, %rd20, %rd23;
	ld.global.u64 	%rd24, [test_out];
	shl.b64 	%rd25, %rd20, 5;
	add.u64 	%rd24, %rd24, %rd25;
	st.u64 	[%rd24], %rd55;
	st.u64 	[%rd24+8], %rd56;
	cvt.u64.u32 	%rd26, %r1;
	cvt.u64.u32 	%rd27, %r6;
	shl.b64 	%rd27, %rd27, 20;
	or.b64 	%rd26, %rd26, %rd27;
	cvt.u64.u32 	%rd27, %r9;
	shl.b64 	%rd27, %rd27, 40;
	or.b64 	%rd26, %rd26, %rd27;
	st.u64 	[%rd24+16], %rd26;
	cvt.u64.u32 	%rd26, %r3;
	cvt.u64.u32 	%rd27, %r8;
	shl.b64 	%rd27, %rd27, 16;
	or.b64 	%rd26, %rd26, %rd27;
	cvt.u64.u32 	%rd27, %r11;
	shl.b64 	%rd27, %rd27, 32;
	or.b64 	%rd26, %rd26, %rd27;
	st.u64 	[%rd24+24], %rd26;
	ret;
}
.visible .entry da_k()
{
	call __retprobe_func__da_k;
	ret;
}
)PTX";

struct launch_shape {
	const char *name;
	unsigned g[3], b[3];
};

const launch_shape SHAPES[] = {
	{ "1-D", { 4, 1, 1 }, { 256, 1, 1 } },
	{ "2-D, 1 x 256 x 1 blocks", { 3, 2, 1 }, { 1, 256, 1 } },
	{ "3-D", { 3, 2, 2 }, { 8, 4, 2 } },
	{ "1-D past the map's threads", { 20, 1, 1 }, { 256, 1, 1 } },
};

struct shape_result {
	u64 threads = 0, differ = 0, wrong_slot = 0, wrong_null = 0,
	    not_old = 0, repeated = 0;
};

// the routed probe (mutate: the control's change to the inline text)
std::string routed_probe(CUdeviceptr base, int *lookups,
			 void (*mutate)(std::string &) = nullptr)
{
	attach::device_array_desc d;
	d.fd = FD;
	d.base = base;
	d.value_size = 8;
	d.max_entries = ENTRIES;
	d.threads = THREADS;
	attach::thread_local_routing_stats st;
	std::string routed = attach::route_thread_local_maps(
		".version 7.8\n.target " + cuda_test::device_sm_arch() +
			"\n.address_size 64\n" + PROBE,
		{ "da_k" }, {}, 0, &st, {}, {}, {}, { d });
	*lookups = st.device_array_lookups;
	// the trampoline brings its own header
	routed.erase(0, routed.find(".address_size 64\n") +
				strlen(".address_size 64\n"));
	if (mutate)
		mutate(routed);
	return routed;
}

std::vector<shape_result> run_shapes(const std::string &routed,
				     CUdeviceptr base)
{
	counting_host host;
	cuda_test::test_module mod(routed.c_str());
	mod.set_comm(host.comm_on_device);
	attach::MapBasicInfo info{};
	info.enabled = true;
	info.key_size = 4;
	info.value_size = 8;
	info.max_entries = ENTRIES;
	info.map_type = 1532;
	info.extra_buffer = (void *)(uintptr_t)base;
	info.max_thread_count = THREADS;
	mod.set_map_info(FD, info);
	auto set_global = [&](const char *name, u64 v) {
		CUdeviceptr g;
		size_t size;
		REQUIRE(cuModuleGetGlobal(&g, &size, mod.module, name) ==
			CUDA_SUCCESS);
		REQUIRE(cuMemcpyHtoD(g, &v, 8) == CUDA_SUCCESS);
	};
	set_global("test_fd", FD);
	CUfunction f;
	REQUIRE(cuModuleGetFunction(&f, mod.module, "da_k") == CUDA_SUCCESS);
	std::vector<shape_result> results;
	for (const auto &s : SHAPES) {
		shape_result r;
		r.threads = (u64)s.g[0] * s.g[1] * s.g[2] * s.b[0] * s.b[1] *
			    s.b[2];
		device_buffer out(32 * r.threads);
		set_global("test_out", out.ptr);
		REQUIRE(cuLaunchKernel(f, s.g[0], s.g[1], s.g[2], s.b[0],
				       s.b[1], s.b[2], 0, nullptr, nullptr,
				       nullptr) == CUDA_SUCCESS);
		REQUIRE(cuCtxSynchronize() == CUDA_SUCCESS);
		const auto o = out.read();
		std::set<u64> seen;
		for (u64 g = 0; g < r.threads; g++) {
			const u64 in_p = o[4 * g], call_p = o[4 * g + 1];
			const u64 c = o[4 * g + 2], t = o[4 * g + 3];
			const u64 bx = c & 0xfffff, by = (c >> 20) & 0xfffff,
				  bz = c >> 40;
			const u64 tx = t & 0xffff, ty = (t >> 16) & 0xffff,
				  tz = t >> 32;
			const u64 block = (by + (u64)s.g[1] * bz) * s.g[0] + bx;
			const u64 size = (u64)s.b[0] * s.b[1] * s.b[2];
			const u64 want = block * size +
					 (tx + s.b[0] * (ty + s.b[1] * tz));
			if (in_p != call_p)
				r.differ++;
			if (want >= THREADS) {
				if (in_p != 0 || call_p != 0)
					r.wrong_null++;
				continue;
			}
			const u64 slot =
				base + (KEY * THREADS + want) * info.value_size;
			if (in_p != slot)
				r.wrong_slot++;
			if (!seen.insert(in_p).second)
				r.repeated++;
			// one dimension: the old number, the place written
			if (s.g[1] == 1 && s.g[2] == 1 && s.b[1] == 1 &&
			    s.b[2] == 1 && want != g)
				r.not_old++;
		}
		printf("RESULT device-array %s: %" PRIu64
		       " threads, pointers differ %" PRIu64 ", wrong slot %" PRIu64
		       ", wrong NULL %" PRIu64 ", not the old number %" PRIu64
		       ", repeated %" PRIu64 "\n",
		       s.name, r.threads, r.differ, r.wrong_slot, r.wrong_null,
		       r.not_old, r.repeated);
		results.push_back(r);
	}
	CHECK(host.served.load() == 0);
	return results;
}
} // namespace

TEST_CASE("The inline and the called 1532 lookup give a thread the same warp-adjacent slot",
	  "[gpu-device-array]")
{
	if (!use_primary_context())
		SKIP("no GPU");
	device_buffer array(ENTRIES * THREADS * 8);
	int lookups = 0;
	const auto routed = routed_probe(array.ptr, &lookups);
	REQUIRE(lookups == 1);
	// one helper call left: the non-constant fd's
	size_t calls = 0;
	for (size_t at = routed.find("_bpf_helper_ext_0001,");
	     at != std::string::npos;
	     at = routed.find("_bpf_helper_ext_0001,", at + 1))
		calls++;
	REQUIRE(calls == 1);
	const auto results = run_shapes(routed, array.ptr);
	for (size_t i = 0; i < results.size(); i++) {
		INFO(SHAPES[i].name);
		const auto &r = results[i];
		CHECK(r.differ == 0);
		CHECK(r.wrong_slot == 0);
		CHECK(r.wrong_null == 0);
		CHECK(r.not_old == 0);
		CHECK(r.repeated == 0);
	}
}

TEST_CASE("A wrong inline thread number is caught",
	  "[gpu-device-array]")
{
	if (!use_primary_context())
		SKIP("no GPU");
	device_buffer array(ENTRIES * THREADS * 8);
	int lookups = 0;
	// the control: tid.x and tid.y swapped in the inline lookup only
	const auto routed = routed_probe(
		array.ptr, &lookups, [](std::string &t) {
			const size_t a =
				t.find("{ // bpftime device-array lookup");
			const size_t b = t.find("} // bpftime device-array lookup");
			REQUIRE(a != std::string::npos);
			REQUIRE(b != std::string::npos);
			std::string block = t.substr(a, b - a);
			const size_t x = block.find(", %tid.x;");
			const size_t y = block.find(", %tid.y;");
			REQUIRE(x != std::string::npos);
			REQUIRE(y != std::string::npos);
			block.replace(x, 9, ", %tid.y;");
			block.replace(y, 9, ", %tid.x;");
			t.replace(a, b - a, block);
		});
	REQUIRE(lookups == 1);
	const auto results = run_shapes(routed, array.ptr);
	// the swap changes the number wherever ntid.x > 1 and tid.x != tid.y:
	// the one-dimensional and the 3-D launches (1 x 256 x 1 blocks have
	// ntid.x = 1, so there the swapped number is the same)
	CHECK(results[0].differ > 0);
	CHECK(results[0].wrong_slot > 0);
	CHECK(results[2].differ > 0);
	CHECK(results[2].wrong_slot > 0);
	CHECK(results[1].differ == 0);
}
