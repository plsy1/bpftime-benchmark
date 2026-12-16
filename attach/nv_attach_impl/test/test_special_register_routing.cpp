#include "catch2/catch_test_macros.hpp"
#include "nv_thread_local_routing.hpp"
#include <string>

using namespace bpftime::attach;

// The special-register helpers (0502 global timer, 0509 SM id, 0510 warp
// id, 0511 lane id) in the routing pass: each is one register read in the
// trampoline but a real call in the machine code (and an opaque call keeps
// the probe's frame), so a plain call block becomes the register read into
// the call's result register.
namespace
{
std::string call(int id, const std::string &res, const std::string &guard = "")
{
	char name[32];
	snprintf(name, sizeof(name), "_bpf_helper_ext_%04d", id);
	return "\t{ // callseq 7, 0\n"
	       "\t.reg .b32 temp_param_reg;\n"
	       "\t.param .b64 param0;\n"
	       "\tst.param.b64 \t[param0+0], %rd8;\n"
	       "\t.param .b64 param1;\n"
	       "\tst.param.b64 \t[param1+0], %rd9;\n"
	       "\t.param .b64 param2;\n"
	       "\tst.param.b64 \t[param2+0], %rd6;\n"
	       "\t.param .b64 param3;\n"
	       "\tst.param.b64 \t[param3+0], %rd10;\n"
	       "\t.param .b64 param4;\n"
	       "\tst.param.b64 \t[param4+0], %rd7;\n"
	       "\t.param .b64 retval0;\n\t" +
	       guard + "call.uni (retval0), \n\t" + name +
	       ", \n\t(\n\tparam0, \n\tparam1, \n\tparam2, \n\tparam3, \n\tparam4\n\t);\n"
	       "\tld.param.b64 \t" +
	       res + ", [retval0+0];\n\t} // callseq 7\n";
}
std::string probe(const std::string &body)
{
	return ".version 8.1\n.target sm_87\n.address_size 64\n"
	       ".visible .func __retprobe_func__kern()\n{\n"
	       "\t.reg .pred \t%p<20>;\n\t.reg .b64 \t%rd<80>;\n" +
	       body + "\tret;\n\n}\n";
}
bool has(const std::string &s, const std::string &x)
{
	return s.find(x) != std::string::npos;
}
std::string route(const std::string &ptx, thread_local_routing_stats &st)
{
	return route_thread_local_maps(ptx, { "kern" }, {}, 0, &st, {}, {}, {}, {});
}
} // namespace

TEST_CASE("The special-register helpers become register reads",
	  "[special-register-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe(call(511, "%rd11") + call(502, "%rd26") +
			       call(509, "%rd34") + call(510, "%rd40")),
			 st);
	REQUIRE(st.special_reads == 4);
	for (const char *h : { "_bpf_helper_ext_0511", "_bpf_helper_ext_0502",
			       "_bpf_helper_ext_0509", "_bpf_helper_ext_0510" }) {
		INFO(h);
		REQUIRE_FALSE(has(out, h));
	}
	REQUIRE(has(out, "mov.u32 %bpsr, %laneid; cvt.u64.u32 %rd11, %bpsr; }"));
	REQUIRE(has(out, "mov.u64 \t%rd26, %globaltimer;"));
	REQUIRE(has(out, "mov.u32 %bpsr, %smid; cvt.u64.u32 %rd34, %bpsr; }"));
	REQUIRE(has(out, "mov.u32 %bpsr, %warpid; cvt.u64.u32 %rd40, %bpsr; }"));
	REQUIRE_FALSE(has(out, "callseq 7"));
}

TEST_CASE("A guarded special-register call keeps the trampoline's helper",
	  "[special-register-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe(call(511, "%rd11", "@%p3 ")), st);
	REQUIRE(st.special_reads == 0);
	REQUIRE(has(out, "_bpf_helper_ext_0511"));
}

TEST_CASE("Other helpers' calls are left as they are",
	  "[special-register-routing]")
{
	thread_local_routing_stats st;
	auto out = route(probe(call(503, "%rd11") + call(508, "%rd12")), st);
	REQUIRE(st.special_reads == 0);
	REQUIRE(has(out, "_bpf_helper_ext_0503"));
	REQUIRE(has(out, "_bpf_helper_ext_0508"));
}
