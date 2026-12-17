#include "catch2/catch_test_macros.hpp"
#include "nv_attach_impl.hpp"
#include "nv_thread_local_routing.hpp"
#include "gpu_recstream_layout.h"
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

using namespace bpftime::attach;
using namespace bpftime_recstream;

// Record streams (1534) in the routing pass (STAGE1 section 3, build step
// B6): a bpf_perf_event_output call whose map and size are constants
// becomes a call of __bpftime_recstream_emit, or of
// __bpftime_recstream_count with the row of its patch-time refusal (size,
// record not an 8-aligned frame slot, no buffers in this process); every
// other helper-25 block stays as it is, for the trampoline; a map refused in
// this process makes the pass throw. Read as text, and assembled for sm_87.
namespace
{
const char *K = "kern";
const std::string HEAD = ".version 8.1\n.target sm_87\n.address_size 64\n";
const uint64_t BASE = 0x203400000ull;
constexpr uint64_t E = 1024, S = 16;

bool has(const std::string &s, const std::string &x)
{
	return s.find(x) != std::string::npos;
}

size_t count(const std::string &s, const std::string &x)
{
	size_t n = 0;
	for (size_t p = s.find(x); p != std::string::npos; p = s.find(x, p + 1))
		n++;
	return n;
}

rec_stream_desc r21(uint64_t base = BASE, bool buffers = true)
{
	rec_stream_desc d;
	d.fd = 21;
	d.base = base;
	d.packed = pack_map_info(E, S, buffers);
	return d;
}

// one bpf_perf_event_output call as llvmbpf emits it: ctx in param0, the
// map in param1, flags in param2, the record in param3, its size in param4
std::string out_call(int seq, const std::string &map, const std::string &data,
		     const std::string &size, const std::string &ret,
		     const std::string &extra = "")
{
	return "\t{ // callseq " + std::to_string(seq) +
	       ", 0\n"
	       "\t.reg .b32 temp_param_reg;\n"
	       "\t.param .b64 param0;\n"
	       "\tst.param.b64 \t[param0+0], %rd3;\n"
	       "\t.param .b64 param1;\n"
	       "\tst.param.b64 \t[param1+0], " +
	       map +
	       ";\n"
	       "\t.param .b64 param2;\n"
	       "\tst.param.b64 \t[param2+0], %rd4;\n"
	       "\t.param .b64 param3;\n"
	       "\tst.param.b64 \t[param3+0], " +
	       data +
	       ";\n"
	       "\t.param .b64 param4;\n"
	       "\tst.param.b64 \t[param4+0], " +
	       size + ";\n" + extra +
	       "\t.param .b64 retval0;\n"
	       "\tcall.uni (retval0), \n\t_bpf_helper_ext_0025, \n\t(\n"
	       "\tparam0, \n\tparam1, \n\tparam2, \n\tparam3, \n\tparam4\n\t);\n"
	       "\tld.param.b64 \t" +
	       ret +
	       ", [retval0+0];\n"
	       "\t} // callseq " +
	       std::to_string(seq) + "\n";
}

// a frame as llvmbpf's: %rd51 = %SP + 504, %rd50 = %SP + 500, %rd1 the
// depot's local address, %rd52 the map 21, %rd60 the size 16
std::string frame(int align = 8)
{
	return "\t.local .align " + std::to_string(align) +
	       " .b8 \t__local_depot0[592];\n"
	       "\t.reg .b64 \t%SP;\n\t.reg .b64 \t%SPL;\n"
	       "\t.reg .pred \t%p<20>;\n\t.reg .b32 \t%r<20>;\n"
	       "\t.reg .b64 \t%rd<80>;\n"
	       "\tmov.u64 \t%SPL, __local_depot0;\n"
	       "\tcvta.local.u64 \t%SP, %SPL;\n"
	       "\tadd.u64 \t%rd9, %SP, 0;\n"
	       "\tadd.u64 \t%rd1, %SPL, 8;\n"
	       "\tadd.s64 \t%rd2, %rd9, 512;\n"
	       "\tadd.s64 \t%rd51, %rd2, -8;\n"
	       "\tadd.s64 \t%rd50, %rd2, -12;\n"
	       "\tld.u64 \t%rd3, [%rd9];\n"
	       "\tmov.u64 \t%rd4, 4294967295;\n"
	       "\tmov.u64 \t%rd52, 21;\n"
	       "\tmov.u64 \t%rd60, 16;\n";
}

std::string func(const std::string &body, int align = 8)
{
	return ".visible .func __probe_func__kern()\n{\n" + frame(align) +
	       body + "\tret;\n\n}\n";
}

std::string route(const std::string &ptx, const std::vector<rec_stream_desc> &r,
		  thread_local_routing_stats &st)
{
	return route_thread_local_maps(ptx, { K }, {}, 0, &st, {}, {}, r);
}

// the call the pass made: its function, and its arguments' stores
struct made {
	std::string fn;
	std::vector<std::string> args;
};
made made_call(const std::string &out, int n = 0)
{
	made m;
	const std::string tag = "bprs" + std::to_string(n);
	const size_t at = out.find("call (" + tag + "_r), ");
	if (at == std::string::npos)
		return m;
	const size_t f = at + std::string("call (").size() + tag.size() +
			 std::string("_r), ").size();
	m.fn = out.substr(f, out.find(',', f) - f);
	for (int i = 0;; i++) {
		const std::string st = "st.param.b64 \t[" + tag + "_a" +
				       std::to_string(i) + "], ";
		const size_t s = out.find(st);
		if (s == std::string::npos)
			break;
		const size_t v = s + st.size();
		m.args.push_back(out.substr(v, out.find(';', v) - v));
	}
	return m;
}

// ptxas takes the routed module for the Orin (sm_87); "" when it does
std::string ptxas(const std::string &module)
{
	const char *bin = "/usr/local/cuda/bin/ptxas";
	if (access(bin, X_OK) != 0)
		return "no ptxas";
	char path[] = "/tmp/bpftime-recstream-routing-XXXXXX";
	const int fd = mkstemp(path);
	if (fd < 0)
		return "no temp file";
	if (write(fd, module.data(), module.size()) != (ssize_t)module.size())
		return "write";
	close(fd);
	// the trampoline defines the helpers; here a stub of each
	const std::string cmd = std::string(bin) +
				" -arch=sm_87 -o /dev/null " + path +
				" > /dev/null 2>&1";
	const int rc = std::system(cmd.c_str());
	unlink(path);
	return rc == 0 ? "" : "ptxas refused it";
}

// helper 25 declared, as the trampoline's text declares it before the
// probe functions in a patched module
const std::string DECL =
	".extern .func (.param .b64 func_retval0) _bpf_helper_ext_0025(\n"
	"\t.param .b64 a0, .param .b64 a1, .param .b64 a2, .param .b64 a3,\n"
	"\t.param .b64 a4\n);\n";
} // namespace

TEST_CASE("Record stream output calls become emit calls", "[recstream-routing]")
{
	thread_local_routing_stats st;
	const std::string in =
		HEAD + DECL + func(out_call(20, "%rd52", "%rd51", "%rd60", "%rd55") +
				   out_call(21, "21", "%rd51", "16", "%rd56") +
				   out_call(22, "21", "%rd51", "8", "%rd57"));
	const std::string out = route(in, { r21() }, st);
	CHECK(st.rec_emits == 3);
	CHECK(st.rec_counts == 0);
	CHECK(st.rec_unrouted == 0);
	CHECK(st.recstream_text_inserted == 1);
	CHECK_FALSE(has(out, "_bpf_helper_ext_0025, \n\t(\n"));
	for (int n = 0; n < 2; n++) {
		INFO("call " << n);
		const made m = made_call(out, n);
		CHECK(m.fn == "__bpftime_recstream_emit");
		REQUIRE(m.args.size() == 3);
		CHECK(m.args[0] == std::to_string((long long)BASE));
		CHECK(m.args[1] ==
		      std::to_string((long long)make_geom(E, S / 8, 2)));
		CHECK(m.args[2] == "%rd51");
	}
	// a record shorter than S: its own words in the geometry
	const made m8 = made_call(out, 2);
	REQUIRE(m8.args.size() == 3);
	CHECK(m8.fn == "__bpftime_recstream_emit");
	CHECK(m8.args[1] == std::to_string((long long)make_geom(E, S / 8, 1)));
	CHECK(has(out, "ld.param.b64 \t%rd55, [bprs0_r];"));
	CHECK(has(out, "ld.param.b64 \t%rd56, [bprs1_r];"));
	// the functions once, before the first function
	CHECK(count(out, "__bpftime_recstream_emit(") == 1);
	CHECK(out.find("__bpftime_recstream_emit(") <
	      out.find("__probe_func__kern"));
	CHECK(ptxas(out) == "");
}

TEST_CASE("A record stream in wait-when-full mode writes through the overflow",
	  "[recstream-routing]")
{
	const std::string in =
		HEAD + DECL + func(out_call(20, "%rd52", "%rd51", "%rd60", "%rd55") +
				   out_call(21, "21", "%rd51", "16", "%rd56") +
				   out_call(22, "21", "%rd51", "8", "%rd57"));
	rec_stream_desc w = r21();
	w.wait_ctl = 0x7000001000ull;
	thread_local_routing_stats st;
	const std::string out = route(in, { w }, st);
	CHECK(st.rec_emits == 3);
	CHECK(st.rec_wait_emits == 3);
	CHECK(st.recstream_text_inserted == 1);
	// each output: emit, then the overflow for -ENOSPC, and for a full hint
	CHECK(count(out, "call (bprs0_r), __bpftime_recstream_emit") == 1);
	CHECK(count(out, "__gpu_maps_recwait_put, (bprs0e_a0") == 1);
	CHECK(count(out, "__gpu_maps_recwait_put, (bprs0h_a0") == 1);
	CHECK(has(out, "st.param.b64 \t[bprs0e_a0], " +
			       std::to_string((long long)w.wait_ctl) + ";"));
	// the record's words: 16 bytes, then 8
	CHECK(has(out, "st.param.b64 \t[bprs0e_a1], 2;"));
	CHECK(has(out, "st.param.b64 \t[bprs2e_a1], 1;"));
	// the overflow's function once, before the first function, after the
	// stream's
	CHECK(count(out, "__gpu_maps_recwait_put(") == 1);
	CHECK(out.find("__bpftime_recstream_emit(") <
	      out.find("__gpu_maps_recwait_put("));
	CHECK(out.find("__gpu_maps_recwait_put(") <
	      out.find("__probe_func__kern"));
	CHECK(ptxas(out) == "");
	// without the mode: no overflow text
	thread_local_routing_stats st2;
	const std::string plain = route(in, { r21() }, st2);
	CHECK(st2.rec_wait_emits == 0);
	CHECK(count(plain, "__gpu_maps_recwait_put") == 0);
}

TEST_CASE("Record stream output calls refused at patch time count their row",
	  "[recstream-routing]")
{
	struct {
		const char *what;
		std::string body;
		int align;
		bool buffers;
		uint32_t row;
	} cases[] = {
		{ "size 0", out_call(20, "%rd52", "%rd51", "0", "%rd55"), 8, true,
		  CTR_SIZE },
		{ "size above S", out_call(20, "%rd52", "%rd51", "24", "%rd55"), 8,
		  true, CTR_SIZE },
		{ "size not a multiple of 8",
		  out_call(20, "%rd52", "%rd51", "12", "%rd55"), 8, true,
		  CTR_SIZE },
		{ "a record at %SP + 500", out_call(20, "%rd52", "%rd50", "16",
						  "%rd55"),
		  8, true, CTR_ALIGN },
		{ "a record by the depot's local address",
		  out_call(20, "%rd52", "%rd1", "16", "%rd55"), 8, true,
		  CTR_ALIGN },
		{ "a record not on the frame",
		  out_call(20, "%rd52", "%rd3", "16", "%rd55"), 8, true,
		  CTR_ALIGN },
		{ "a depot aligned to 4", out_call(20, "%rd52", "%rd51", "16",
						   "%rd55"),
		  4, true, CTR_ALIGN },
		{ "a process without buffers",
		  out_call(20, "%rd52", "%rd51", "16", "%rd55"), 8, false,
		  CTR_NORING },
		// the size first, then the record, then the buffers
		{ "a bad size and a bad record",
		  out_call(20, "%rd52", "%rd50", "24", "%rd55"), 8, false,
		  CTR_SIZE },
		{ "a bad record without buffers",
		  out_call(20, "%rd52", "%rd50", "16", "%rd55"), 8, false,
		  CTR_ALIGN },
	};
	for (auto &c : cases) {
		INFO(c.what);
		thread_local_routing_stats st;
		const std::string out = route(HEAD + DECL + func(c.body, c.align),
					      { r21(BASE, c.buffers) }, st);
		CHECK(st.rec_emits == 0);
		CHECK(st.rec_counts == 1);
		const made m = made_call(out);
		CHECK(m.fn == "__bpftime_recstream_count");
		REQUIRE(m.args.size() == 2);
		CHECK(m.args[0] == std::to_string((long long)BASE));
		CHECK(m.args[1] == std::to_string(c.row));
		CHECK(st.recstream_text_inserted == 1);
		// a patch-time refusal is a count call, never the inline hint
		CHECK_FALSE(has(out, "the refusal inline"));
		CHECK_FALSE(has(out, "ld.relaxed.gpu.global.b64 \t%bprs"));
		CHECK(ptxas(out) == "");
	}
}

// Plan step S6: before each emit call, emit's hint inline (the word's
// strong relaxed load; closed, then COUNT >= CAP), the refusal counted on
// the row's word of the SM group and answered as emit answers it; the call
// behind a branch. Immediates from the layout header.
TEST_CASE("An emit call sits behind its refusal inline", "[recstream-routing]")
{
	thread_local_routing_stats st;
	const std::string in =
		HEAD + DECL + func(out_call(20, "%rd52", "%rd51", "%rd60", "%rd55") +
				   out_call(21, "21", "%rd51", "16", "%rd56") +
				   out_call(22, "21", "%rd51", "8", "%rd57"));
	const std::string out = route(in, { r21() }, st);
	REQUIRE(st.rec_emits == 3);
	CHECK(count(out, "emit, the refusal inline\n") == 3);
	for (int n = 0; n < 3; n++) {
		INFO("site " << n);
		const std::string N = std::to_string(n), q = "%bprs" + N + "_q",
				  p = "%bprs" + N + "_p", w = "%bprs" + N + "_s";
		const std::string ret = "%rd5" + std::to_string(5 + n);
		const std::string block =
			"\t{\n"
			"\t.reg .pred \t" + p + "<2>;\n"
			"\t.reg .b32 \t" + w + "<1>;\n"
			"\t.reg .b64 \t" + q + "<5>;\n"
			"\tmov.u64 \t" + q + "0, " + std::to_string((long long)BASE) + ";\n"
			"\tcvta.to.global.u64 \t" + q + "0, " + q + "0;\n"
			"\tld.relaxed.gpu.global.b64 \t" + q + "1, [" + q + "0+" +
			std::to_string(WORD_OFF) + "];\n"
			"\tand.b64 \t" + q + "2, " + q + "1, " + std::to_string(W_CLOSED) + ";\n"
			"\tsetp.ne.s64 \t" + p + "0, " + q + "2, 0;\n"
			"\tshr.u64 \t" + q + "2, " + q + "1, " + std::to_string(W_COUNT_SHIFT) + ";\n"
			"\tsetp.ge.or.u64 \t" + p + "1, " + q + "2, " + std::to_string(E) + ", " + p + "0;\n"
			"\t@!" + p + "1 bra \t$Lbprs_call_" + N + ";\n"
			"\tmov.u32 \t" + w + "0, %smid;\n"
			"\tand.b32 \t" + w + "0, " + w + "0, " + std::to_string(CTR_SM_GROUPS - 1) + ";\n"
			"\tmul.wide.u32 \t" + q + "3, " + w + "0, " + std::to_string(CTR_LANES * 8) + ";\n"
			"\tselp.u64 \t" + q + "4, " + std::to_string(counter_offset(CTR_CLOSED, 0)) + ", " +
			std::to_string(counter_offset(CTR_FULL, 0)) + ", " + p + "0;\n"
			"\tadd.u64 \t" + q + "3, " + q + "3, " + q + "4;\n"
			"\tadd.u64 \t" + q + "3, " + q + "0, " + q + "3;\n"
			"\tred.relaxed.gpu.global.add.u64 \t[" + q + "3], 1;\n"
			"\tselp.u64 \t" + ret + ", " + std::to_string(RET_EAGAIN) + ", " +
			std::to_string(RET_ENOSPC) + ", " + p + "0;\n"
			"\tbra.uni \t$Lbprs_done_" + N + ";\n"
			"$Lbprs_call_" + N + ":\n"
			"\t{\n";
		CHECK(has(out, block));
		// the emit call between the two labels, the result as before
		const size_t a = out.find("$Lbprs_call_" + N + ":\n"),
			     b = out.find("$Lbprs_done_" + N + ":\n");
		REQUIRE(a != std::string::npos);
		REQUIRE(b != std::string::npos);
		const std::string between = out.substr(a, b - a);
		CHECK(count(between, "call (bprs" + N + "_r), __bpftime_recstream_emit, (") == 1);
		CHECK(has(between, "ld.param.b64 \t" + ret + ", [bprs" + N + "_r];"));
		CHECK(count(out, "$Lbprs_call_" + N + ":") == 1);
		CHECK(count(out, "$Lbprs_done_" + N + ":") == 1);
	}
	// the SM group's word as count_row's: the row's start + group x 32 slots
	CHECK(counter_offset(CTR_FULL, counter_shard_sm(5)) ==
	      counter_offset(CTR_FULL, 0) + 5 * CTR_LANES * 8);
	CHECK(counter_offset(CTR_CLOSED, counter_shard_sm(9)) ==
	      counter_offset(CTR_CLOSED, 0) + 1 * CTR_LANES * 8);
	CHECK(ptxas(out) == "");
}

TEST_CASE("Other output calls stay for the trampoline", "[recstream-routing]")
{
	struct {
		const char *what;
		std::string body;
		int unrouted;
	} cases[] = {
		{ "a map that is not a record stream (1527)",
		  out_call(20, "7", "%rd51", "16", "%rd55"), 0 },
		{ "a map fd not a constant", out_call(20, "%rd3", "%rd51", "16",
						    "%rd55"),
		  0 },
		{ "a size not a constant", out_call(20, "%rd52", "%rd51", "%rd3",
						    "%rd55"),
		  1 },
		{ "a block with another instruction",
		  out_call(20, "%rd52", "%rd51", "16", "%rd55",
			   "\tadd.u64 \t%rd70, %rd70, 1;\n"),
		  1 },
	};
	for (auto &c : cases) {
		INFO(c.what);
		thread_local_routing_stats st;
		const std::string in = HEAD + DECL + func(c.body);
		std::string out;
		REQUIRE_NOTHROW(out = route(in, { r21() }, st));
		CHECK(st.rec_emits + st.rec_counts == 0);
		CHECK(st.rec_unrouted == c.unrouted);
		CHECK(st.recstream_text_inserted == 0);
		// the block as it was: its size argument too (param4 is never
		// given the thread-local area)
		CHECK(has(out, c.body));
	}
	// with a thread-local map and a kernel calling the probe function
	// (which then takes the area by address, by value, or not at all):
	// the helper-25 block keeps its size
	thread_local_routing_stats st;
	thread_local_map_desc tl;
	tl.fd = 3;
	tl.offset = 0;
	tl.value_size = 8;
	tl.max_entries = 1;
	const std::string body = out_call(20, "7", "%rd51", "16", "%rd55");
	const std::string kern = ".visible .entry kern()\n{\n\tcall "
				 "__probe_func__kern;\n\tret;\n}\n";
	const std::string out = route_thread_local_maps(
		HEAD + DECL + func(body) + kern, { K }, { tl }, 8, &st, {}, {},
		{ r21() });
	CHECK(st.routed_functions + st.byvalue_functions +
		      st.area_unused_functions ==
	      1);
	CHECK(has(out, body));
}

TEST_CASE("A record stream refused in this process refuses the module",
	  "[recstream-routing]")
{
	thread_local_routing_stats st;
	// its own calls
	CHECK_THROWS_AS(route(HEAD + DECL +
				      func(out_call(20, "%rd52", "%rd51", "16",
						    "%rd55")),
			      { r21(0) }, st),
			std::runtime_error);
	// a call whose map could be it
	CHECK_THROWS_AS(route(HEAD + DECL +
				      func(out_call(20, "%rd3", "%rd51", "16",
						    "%rd55")),
			      { r21(0) }, st),
			std::runtime_error);
	// a module without helper 25 is not refused
	CHECK_NOTHROW(route(HEAD + DECL + func("\tmov.u64 \t%rd70, 1;\n"),
			    { r21(0) }, st));
	// a constant map that is not the refused one
	CHECK_NOTHROW(route(HEAD + DECL +
				    func(out_call(20, "7", "%rd51", "16",
						  "%rd55")),
			    { r21(0) }, st));
}

TEST_CASE("A module whose only device-model map is a record stream is routed",
	  "[recstream-routing]")
{
	nv_attach_impl impl;
	std::vector<MapBasicInfo> info(22);
	for (auto &m : info)
		m = MapBasicInfo{ false, 0, 0, 0, 0, nullptr, 0 };
	info[21] = MapBasicInfo{ true,
				 4,
				 (int)S,
				 16,
				 (int)TYPE_ID,
				 (void *)(uintptr_t)BASE,
				 pack_map_info(E, S, true) };
	impl.map_basic_info = info;
	const std::string ptx =
		HEAD + DECL +
		func(out_call(20, "%rd52", "%rd51", "%rd60", "%rd55"));
	const std::string out =
		impl.route_thread_local_maps_of_module(ptx, "gate.ptx");
	CHECK(made_call(out).fn == "__bpftime_recstream_emit");
	CHECK(made_call(out).args.at(0) == std::to_string((long long)BASE));
	// a counters-only block: the NORING count
	info[21].max_thread_count = pack_map_info(E, S, false);
	impl.map_basic_info = info;
	const std::string out1 =
		impl.route_thread_local_maps_of_module(ptx, "gate.ptx");
	CHECK(made_call(out1).fn == "__bpftime_recstream_count");
	CHECK(made_call(out1).args.at(1) == std::to_string(CTR_NORING));
	// refused in this process (no block): the module is refused
	info[21].extra_buffer = nullptr;
	impl.map_basic_info = info;
	CHECK_THROWS_AS(impl.route_thread_local_maps_of_module(ptx, "gate.ptx"),
			std::runtime_error);
}
