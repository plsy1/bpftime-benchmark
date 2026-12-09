#include "catch2/catch_test_macros.hpp"
#include "nv_thread_local_routing.hpp"
#include <string>

using namespace bpftime::attach;

// Device per-thread arrays (1532) in the routing pass (plan
// gpu/opt-plan-20261207, step S1): a constant-fd lookup on a map with a
// device copy becomes the calling thread's slot inline, by the warp-adjacent
// thread number the trampoline's device_array_offset uses; an atomic on it
// takes the global state space. Without a copy, or with a non-constant fd,
// the trampoline's helper stays. That both paths give a thread the same slot
// is tested on the GPU ("[gpu-device-array]", runtime unit tests).
namespace
{
const char *K = "kern";

// a probe function as llvmbpf emits it: the lookup of map `fd_arg` (an
// immediate or a register) and an add of 1 at the result, null-checked
std::string probe(const std::string &fd_def, const std::string &fd_arg,
		  const std::string &extra = "",
		  const std::string &atom = "atom.add.u64 \t%rd56, [%rd55], 1;")
{
	return std::string(".version 8.1\n.target sm_87\n.address_size 64\n"
			   ".visible .func __retprobe_func__kern()\n{\n"
			   "\t.reg .pred \t%p<20>;\n\t.reg .b32 \t%r<20>;\n"
			   "\t.reg .b64 \t%rd<80>;\n") +
	       fd_def + "\tadd.s64 \t%rd51, %rd2, -8;\n" +
	       "\t{ // callseq 20, 0\n"
	       "\t.reg .b32 temp_param_reg;\n"
	       "\t.param .b64 param0;\n"
	       "\tst.param.b64 \t[param0+0], " +
	       fd_arg +
	       ";\n"
	       "\t.param .b64 param1;\n"
	       "\tst.param.b64 \t[param1+0], %rd51;\n"
	       "\t.param .b64 param2;\n"
	       "\tst.param.b64 \t[param2+0], %rd57;\n"
	       "\t.param .b64 param3;\n"
	       "\tst.param.b64 \t[param3+0], %rd11;\n"
	       "\t.param .b64 param4;\n"
	       "\tst.param.b64 \t[param4+0], %rd12;\n"
	       "\t.param .b64 retval0;\n"
	       "\tcall.uni (retval0), \n\t_bpf_helper_ext_0001, \n\t(\n"
	       "\tparam0, \n\tparam1, \n\tparam2, \n\tparam3, \n\tparam4\n\t);\n"
	       "\tld.param.b64 \t%rd55, [retval0+0];\n"
	       "\t} // callseq 20\n" +
	       extra +
	       "\tsetp.eq.s64 \t%p10, %rd55, 0;\n"
	       "\t@%p10 bra \t$L__BB0_5;\n\t" +
	       atom + "\n$L__BB0_5:\n\tret;\n\n}\n";
}

device_array_desc arr14(uint64_t base = 0x203400000ull, uint64_t entries = 2,
			uint64_t threads = 65536)
{
	device_array_desc d;
	d.fd = 14;
	d.base = base;
	d.value_size = 8;
	d.max_entries = entries;
	d.threads = threads;
	return d;
}

bool has(const std::string &s, const std::string &x)
{
	return s.find(x) != std::string::npos;
}

std::string route(const std::string &ptx,
		  const std::vector<device_array_desc> &a,
		  thread_local_routing_stats &st)
{
	return route_thread_local_maps(ptx, { K }, {}, 0, &st, {}, {}, {}, a);
}

// llvmbpf's frame and the key stored into slot SP+504 just before the call
const std::string FRAME = "\t.reg .b64 \t%SP;\n\t.reg .b64 \t%SPL;\n"
			  "\tmov.u64 \t%SPL, __local_depot0;\n"
			  "\tcvta.local.u64 \t%SP, %SPL;\n"
			  "\tadd.u64 \t%rd9, %SP, 0;\n"
			  "\tadd.u64 \t%rd1, %SPL, 0;\n"
			  "\tadd.s64 \t%rd2, %rd9, 512;\n";
} // namespace

TEST_CASE("A constant-fd device-array lookup becomes the thread's slot, its add a global atomic",
	  "[device-array-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe("\tmov.u64 \t%rd52, 14;\n", "%rd52"), { arr14() },
			 st);
	REQUIRE(st.device_array_lookups == 1);
	REQUIRE(st.sum_lookups == 0);
	REQUIRE(st.global_atomics == 1);
	REQUIRE(st.guarded_atomics == 0);
	REQUIRE_FALSE(has(out, "_bpf_helper_ext_0001"));
	// key, key bound, the index's special registers, thread bound with the
	// key's, address, result
	REQUIRE(has(out, "{ // bpftime device-array lookup, map 14\n"
			 "\t.reg .pred \t%bpda0_p<2>;\n"
			 "\t.reg .b32 \t%bpda0_r<6>;\n"
			 "\t.reg .b64 \t%bpda0_a<3>;\n"
			 "\tld.u32 \t%bpda0_r0, [%rd51];\n"
			 "\tsetp.lt.u32 \t%bpda0_p0, %bpda0_r0, 2;\n"));
	for (const char *sreg : { "%tid.x", "%tid.y", "%tid.z", "%ntid.x",
				  "%ntid.y", "%ntid.z", "%ctaid.x", "%ctaid.y",
				  "%ctaid.z", "%nctaid.x", "%nctaid.y" }) {
		INFO(sreg);
		REQUIRE(has(out, std::string(", ") + sreg + ";\n"));
	}
	// the grid's depth is not part of the number
	REQUIRE_FALSE(has(out, "%nctaid.z"));
	REQUIRE(has(out, "\tsetp.lt.and.u64 \t%bpda0_p1, %bpda0_a0, 65536, "
			 "%bpda0_p0;\n"));
	REQUIRE(has(out, "\tmul.lo.u64 \t%bpda0_a1, %bpda0_a1, 65536;\n"
			 "\tadd.u64 \t%bpda0_a1, %bpda0_a1, %bpda0_a0;\n"
			 "\tmul.lo.u64 \t%bpda0_a1, %bpda0_a1, 8;\n"
			 "\tadd.u64 \t%bpda0_a1, %bpda0_a1, " +
			 std::to_string(0x203400000ull) +
			 ";\n"
			 "\tselp.b64 \t%rd55, %bpda0_a1, 0, %bpda0_p1;\n"
			 "} // bpftime device-array lookup\n"));
	REQUIRE(has(out, "\tcvta.to.global.u64 %bpag_a0, %bpag_a0;\n"
			 "\tatom.global.add.u64 %rd56, [%bpag_a0], 1;\n"));
	REQUIRE_FALSE(has(out, "isspacep"));
	// the program's null check stays
	REQUIRE(has(out, "setp.eq.s64 \t%p10, %rd55, 0;"));
}

TEST_CASE("A device array without a device copy keeps the trampoline's lookup",
	  "[device-array-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe("\tmov.u64 \t%rd52, 14;\n", "%rd52"),
			 { arr14(0) }, st);
	REQUIRE(st.device_array_lookups == 0);
	REQUIRE(st.global_atomics == 0);
	REQUIRE(has(out, "_bpf_helper_ext_0001"));
	REQUIRE_FALSE(has(out, "%ctaid"));
	// the add keeps its generic form behind the global branch
	REQUIRE(st.guarded_atomics == 1);
	REQUIRE(has(out, "isspacep.global"));
	// and a map whose thread count is 0 (no copy made) the same
	thread_local_routing_stats st2;
	route(probe("", "14"), { arr14(0x203400000ull, 2, 0) }, st2);
	REQUIRE(st2.device_array_lookups == 0);
}

TEST_CASE("A device-array map fd that is not a constant keeps the trampoline's lookup",
	  "[device-array-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe("\tmov.u64 \t%rd52, 14;\n"
			       "\tadd.s64 \t%rd52, %rd52, %rd9;\n",
			       "%rd52"),
			 { arr14() }, st);
	REQUIRE(st.device_array_lookups == 0);
	REQUIRE(has(out, "_bpf_helper_ext_0001"));
	// another map's fd: not this map
	thread_local_routing_stats st2;
	auto out2 = route(probe("", "15"), { arr14() }, st2);
	REQUIRE(st2.device_array_lookups == 0);
	REQUIRE(has(out2, "_bpf_helper_ext_0001"));
}

TEST_CASE("A device-array lookup takes its key from the store into its stack slot",
	  "[device-array-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe(FRAME + "\tst.local.u32 \t[%rd1+504], %r7;\n",
			       "14"),
			 { arr14() }, st);
	REQUIRE(st.device_array_lookups == 1);
	REQUIRE(st.keys_forwarded == 1);
	REQUIRE(has(out, "\tmov.u32 \t%bpda0_r0, %r7;\n"));
	REQUIRE_FALSE(has(out, "ld.u32 \t%bpda0_r0"));
	thread_local_routing_stats st2;
	auto out2 = route(probe(FRAME + "\tst.local.u32 \t[%rd1+504], 0;\n",
				"14"),
			  { arr14() }, st2);
	REQUIRE(st2.keys_forwarded == 1);
	REQUIRE(has(out2, "\tmov.u32 \t%bpda0_r0, 0;\n"));
}

TEST_CASE("A device-array address register written elsewhere keeps the guarded atomic",
	  "[device-array-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe("", "14", "\tmov.b64 \t%rd55, %rd9;\n"),
			 { arr14() }, st);
	REQUIRE(st.device_array_lookups == 1);
	REQUIRE(st.global_atomics == 0);
	REQUIRE(st.guarded_atomics == 1);
	REQUIRE(has(out, "isspacep.local"));
}

TEST_CASE("Two device-array lookups in one function take their own registers",
	  "[device-array-routing]")
{
	std::string ptx = probe("", "14");
	const size_t a = ptx.find("\tadd.s64 \t%rd51");
	const size_t b = ptx.find("\t} // callseq 20\n") +
			 std::string("\t} // callseq 20\n").size();
	std::string second = ptx.substr(a, b - a);
	second.replace(second.find("callseq 20, 0"), 13, "callseq 21, 0");
	second.replace(second.find("} // callseq 20"), 15, "} // callseq 21");
	second.replace(second.find("%rd55, [retval0"), 5, "%rd60");
	ptx.insert(b, second);
	thread_local_routing_stats st;
	auto out = route(ptx, { arr14() }, st);
	REQUIRE(st.device_array_lookups == 2);
	REQUIRE(has(out, "\tselp.b64 \t%rd55, %bpda0_a1, 0, %bpda0_p1;\n"));
	REQUIRE(has(out, "\tselp.b64 \t%rd60, %bpda1_a1, 0, %bpda1_p1;\n"));
}

TEST_CASE("Updates and deletes of a device array keep the trampoline's helpers",
	  "[device-array-routing]")
{
	for (const char *h : { "0002", "0003" }) {
		std::string ptx = probe("", "14");
		ptx.replace(ptx.find("_bpf_helper_ext_0001"), 20,
			    std::string("_bpf_helper_ext_") + h);
		thread_local_routing_stats st;
		auto out = route(ptx, { arr14() }, st);
		INFO(h);
		REQUIRE(st.device_array_lookups == 0);
		REQUIRE(has(out, std::string("_bpf_helper_ext_") + h));
	}
}
