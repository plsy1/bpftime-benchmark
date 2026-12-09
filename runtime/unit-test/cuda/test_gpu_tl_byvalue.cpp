// GPU tests of the thread-local area by value (1530; plan
// gpu/opt-plan-20261207, step S3: the kernel keeps the area's word in a
// register). An entry probe writes a nonzero per-thread value into a
// thread-local map with a constant fd, the exit probe reads it back and
// stores it; the entry call is guarded so that threads with tid.x % 4 == 3
// skip it and must read 0. The control deletes the write-back after the
// entry call and must be caught on every thread that called the entry.
#include "cuda_test_support.hpp"
#include "nv_thread_local_routing.hpp"
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace bpftime;
using cuda_test::device_buffer;
using cuda_test::use_primary_context;

namespace
{
typedef uint64_t u64;
constexpr unsigned BLOCKS = 4, THREADS_PER_BLOCK = 256;
constexpr u64 THREADS = (u64)BLOCKS * THREADS_PER_BLOCK;

// llvmbpf's frame and a lookup of key 0 in map 4 (as test_thread_local_byvalue)
std::string frame_and_lookup(const std::string &name, const std::string &ret)
{
	return ".visible .func " + name +
	       "()\n{\n"
	       "\t.local .align 8 .b8 \t__local_depot0[592];\n"
	       "\t.reg .b64 \t%SP;\n"
	       "\t.reg .b64 \t%SPL;\n"
	       "\t.reg .pred \t%p<11>;\n"
	       "\t.reg .b32 \t%r<8>;\n"
	       "\t.reg .b64 \t%rd<58>;\n\n"
	       "\tmov.u64 \t%SPL, __local_depot0;\n"
	       "\tcvta.local.u64 \t%SP, %SPL;\n"
	       "\tadd.u64 \t%rd3, %SP, 0;\n"
	       "\tadd.u64 \t%rd4, %SPL, 0;\n"
	       "\tmov.u32 \t%r1, 0;\n"
	       "\tst.local.u32 \t[%rd4+508], %r1;\n"
	       "\tadd.s64 \t%rd1, %rd3, 508;\n"
	       "\tmov.u64 \t%rd5, 4;\n"
	       "\t{ // callseq 9, 0\n"
	       "\t.reg .b32 temp_param_reg;\n"
	       "\t.param .b64 param0;\n"
	       "\tst.param.b64 \t[param0+0], %rd5;\n"
	       "\t.param .b64 param1;\n"
	       "\tst.param.b64 \t[param1+0], %rd1;\n"
	       "\t.param .b64 param2;\n"
	       "\tst.param.b64 \t[param2+0], %rd11;\n"
	       "\t.param .b64 param3;\n"
	       "\tst.param.b64 \t[param3+0], %rd12;\n"
	       "\t.param .b64 param4;\n"
	       "\tst.param.b64 \t[param4+0], %rd13;\n"
	       "\t.param .b64 retval0;\n"
	       "\tcall.uni (retval0), \n\t_bpf_helper_ext_0001, \n\t(\n"
	       "\tparam0, \n\tparam1, \n\tparam2, \n\tparam3, \n\tparam4\n\t);\n"
	       "\tld.param.b64 \t" +
	       ret +
	       ", [retval0+0];\n"
	       "\t} // callseq 9\n";
}

// the thread's linear number (1-D launches) into %rd20
const char LINEAR[] = "\tmov.u32 \t%r2, %ctaid.x;\n"
		      "\tmov.u32 \t%r3, %ntid.x;\n"
		      "\tmov.u32 \t%r4, %tid.x;\n"
		      "\tmad.lo.u32 \t%r5, %r2, %r3, %r4;\n"
		      "\tcvt.u64.u32 \t%rd20, %r5;\n";

// the entry: v = (3 g + 7) << 32 | (g + 1), as two 32-bit stores
std::string entry()
{
	return frame_and_lookup("__probe_func__tlbv_k", "%rd9") +
	       "\tsetp.eq.s64 \t%p1, %rd9, 0;\n"
	       "\t@%p1 bra \t$L__BB0_2;\n" +
	       LINEAR +
	       "\tadd.u64 \t%rd21, %rd20, 1;\n"
	       "\tmul.lo.u64 \t%rd22, %rd20, 3;\n"
	       "\tadd.u64 \t%rd22, %rd22, 7;\n"
	       "\tshl.b64 \t%rd22, %rd22, 32;\n"
	       "\tor.b64 \t%rd14, %rd22, %rd21;\n"
	       "\tst.u32 \t[%rd9], %rd14;\n"
	       "\tshr.u64 \t%rd16, %rd14, 32;\n"
	       "\tst.u32 \t[%rd9+4], %rd16;\n"
	       "$L__BB0_2:\n"
	       "\tret;\n\n}\n";
}

// the exit: the value read back, stored at out[2 g], and 1 at out[2 g + 1]
std::string exit_fn()
{
	return frame_and_lookup("__retprobe_func__tlbv_k", "%rd15") +
	       "\tsetp.eq.s64 \t%p1, %rd15, 0;\n"
	       "\t@%p1 bra \t$L__BB0_3;\n"
	       "\tld.u32 \t%rd17, [%rd15];\n"
	       "\tld.u32 \t%rd18, [%rd15+4];\n"
	       "\tshl.b64 \t%rd19, %rd18, 32;\n"
	       "\tor.b64 \t%rd40, %rd19, %rd17;\n" +
	       LINEAR +
	       "\tld.global.u64 \t%rd30, [test_out];\n"
	       "\tshl.b64 \t%rd31, %rd20, 4;\n"
	       "\tadd.s64 \t%rd32, %rd30, %rd31;\n"
	       "\tst.global.u64 \t[%rd32], %rd40;\n"
	       "\tmov.u64 \t%rd33, 1;\n"
	       "\tst.global.u64 \t[%rd32+8], %rd33;\n"
	       "$L__BB0_3:\n"
	       "\tret;\n\n}\n";
}

// the kernel: the entry guarded (tid.x % 4 == 3 skips it), the exit always
const char KERNEL[] = ".visible .entry tlbv_k()\n{\n"
		      "\t.reg .pred \t%p<3>;\n"
		      "\t.reg .b32 \t%r<3>;\n"
		      "\tmov.u32 \t%r1, %tid.x;\n"
		      "\tand.b32 \t%r2, %r1, 3;\n"
		      "\tsetp.eq.u32 \t%p1, %r2, 3;\n"
		      "\t@!%p1 call __probe_func__tlbv_k;\n"
		      "\tcall __retprobe_func__tlbv_k;\n"
		      "\tret;\n}\n";

const char WRITE_BACK[] = "\t@!%p1 mov.u64 \t%bpftime_tv0, %bpftime_tv_r0;\n";

std::string routed_kernel(attach::thread_local_routing_stats *st)
{
	attach::thread_local_map_desc d;
	d.fd = 4;
	d.offset = 0;
	d.value_size = 8;
	d.max_entries = 1;
	std::string routed = attach::route_thread_local_maps(
		".version 7.8\n.target " + cuda_test::device_sm_arch() +
			"\n.address_size 64\n"
			".visible .global .align 8 .u64 test_out;\n" +
			entry() + exit_fn() + KERNEL,
		{ "tlbv_k" }, { d }, 8, st, {});
	// the trampoline brings its own header
	routed.erase(0, routed.find(".address_size 64\n") +
				strlen(".address_size 64\n"));
	return routed;
}

struct run_result {
	u64 called_right = 0, called_wrong = 0, skipped_right = 0,
	    skipped_wrong = 0, exit_missing = 0;
};

run_result run(const std::string &routed)
{
	cuda_test::test_module mod(routed.c_str());
	device_buffer out(16 * THREADS);
	CUdeviceptr g;
	size_t size;
	REQUIRE(cuModuleGetGlobal(&g, &size, mod.module, "test_out") ==
		CUDA_SUCCESS);
	REQUIRE(cuMemcpyHtoD(g, &out.ptr, 8) == CUDA_SUCCESS);
	CUfunction f;
	REQUIRE(cuModuleGetFunction(&f, mod.module, "tlbv_k") == CUDA_SUCCESS);
	REQUIRE(cuLaunchKernel(f, BLOCKS, 1, 1, THREADS_PER_BLOCK, 1, 1, 0,
			       nullptr, nullptr, nullptr) == CUDA_SUCCESS);
	REQUIRE(cuCtxSynchronize() == CUDA_SUCCESS);
	const auto o = out.read();
	run_result r;
	for (u64 t = 0; t < THREADS; t++) {
		if (o[2 * t + 1] != 1) {
			r.exit_missing++;
			continue;
		}
		const bool called = (t % THREADS_PER_BLOCK) % 4 != 3;
		const u64 want = called ? ((3 * t + 7) << 32 | (t + 1)) : 0;
		if (called)
			(o[2 * t] == want ? r.called_right : r.called_wrong)++;
		else
			(o[2 * t] == want ? r.skipped_right : r.skipped_wrong)++;
	}
	printf("RESULT tl-byvalue: %" PRIu64 " threads, called right %" PRIu64
	       " wrong %" PRIu64 ", skipped right %" PRIu64 " wrong %" PRIu64
	       ", exit missing %" PRIu64 "\n",
	       THREADS, r.called_right, r.called_wrong, r.skipped_right,
	       r.skipped_wrong, r.exit_missing);
	return r;
}

void require_register_form(const attach::thread_local_routing_stats &st,
			   const std::string &routed)
{
	INFO((st.byvalue_fallbacks.empty() ? "" : st.byvalue_fallbacks[0]));
	REQUIRE(st.byvalue_kernels == 1);
	REQUIRE(st.byvalue_fallbacks.empty());
	REQUIRE(st.routed_functions == 0);
	REQUIRE(routed.find("\t.reg .b64 \t%bpftime_tv<1>;\n") !=
		std::string::npos);
	REQUIRE(routed.find("__bpftime_tv") == std::string::npos);
	REQUIRE(routed.find("__bpftime_tl") == std::string::npos);
	REQUIRE(routed.find(WRITE_BACK) != std::string::npos);
}
} // namespace

TEST_CASE("The thread-local area by value carries each thread's value in a register",
	  "[gpu-tl-byvalue]")
{
	if (!use_primary_context())
		SKIP("no GPU");
	attach::thread_local_routing_stats st;
	const auto routed = routed_kernel(&st);
	require_register_form(st, routed);
	const auto r = run(routed);
	CHECK(r.exit_missing == 0);
	CHECK(r.called_right == THREADS / 4 * 3);
	CHECK(r.called_wrong == 0);
	CHECK(r.skipped_right == THREADS / 4);
	CHECK(r.skipped_wrong == 0);
}

TEST_CASE("A lost write-back of the thread-local area is caught",
	  "[gpu-tl-byvalue]")
{
	if (!use_primary_context())
		SKIP("no GPU");
	attach::thread_local_routing_stats st;
	auto routed = routed_kernel(&st);
	require_register_form(st, routed);
	// the control: the move back after the entry call deleted
	routed.erase(routed.find(WRITE_BACK), strlen(WRITE_BACK));
	const auto r = run(routed);
	// every thread that called the entry reads 0 instead of its value;
	// the threads that skipped it read 0 either way
	CHECK(r.exit_missing == 0);
	CHECK(r.called_right == 0);
	CHECK(r.called_wrong == THREADS / 4 * 3);
	CHECK(r.skipped_right == THREADS / 4);
	CHECK(r.skipped_wrong == 0);
}
