#include "catch2/catch_test_macros.hpp"
#include "nv_reg_cap.hpp"
#include <string>

using namespace bpftime::attach;

// The verbose report's layout (ptxas -v on a patched FAISS module, shortened):
// an entry's own properties come before its "Used" line; device functions'
// properties follow it and must not be read as the entry's.
static const char *INFO_LOG =
	"ptxas info    : 322 bytes gmem, 40972 bytes cmem[3]\n"
	"ptxas info    : Compiling entry function '_Z5emptyv' for 'sm_87'\n"
	"ptxas info    : Function properties for _Z5emptyv\n"
	"    0 bytes stack frame, 0 bytes spill stores, 0 bytes spill loads\n"
	"ptxas info    : Used 4 registers, used 0 barriers, 352 bytes cmem[0]\n"
	"ptxas info    : Compile time = 2.575 ms\n"
	"ptxas info    : Compiling entry function '_Z4scanPf' for 'sm_87'\n"
	"ptxas info    : Function properties for _Z4scanPf\n"
	"    592 bytes stack frame, 16 bytes spill stores, 16 bytes spill loads\n"
	"ptxas info    : Used 64 registers, used 1 barriers, 768 bytes smem\n"
	"ptxas info    : Compile time = 842.213 ms\n"
	"ptxas info    : Function properties for __retprobe_func___Z4scanPf\n"
	"    0 bytes stack frame, 99 bytes spill stores, 0 bytes spill loads\n";

TEST_CASE("Register cap reads the compiler's verbose report", "[reg-cap]")
{
	auto u = reg_cap::parse_info_log(INFO_LOG);
	REQUIRE(u.size() == 2);
	REQUIRE(u.at("_Z5emptyv").registers == 4);
	REQUIRE(u.at("_Z5emptyv").spill_stores == 0);
	REQUIRE(u.at("_Z4scanPf").registers == 64);
	// the device function's 99 bytes after the entry are not the entry's
	REQUIRE(u.at("_Z4scanPf").spill_stores == 16);
	REQUIRE(reg_cap::parse_info_log("").empty());
}

TEST_CASE("Register cap counts groups of eight", "[reg-cap]")
{
	REQUIRE(reg_cap::register_groups(56) == 7);
	REQUIRE(reg_cap::register_groups(57) == 8);
	REQUIRE(reg_cap::register_groups(64) == 8);
	REQUIRE(reg_cap::needs_cap(64, 56));  // llama.cpp tg: 8 groups against 7
	REQUIRE_FALSE(reg_cap::needs_cap(56, 56));
	REQUIRE(reg_cap::register_groups(33) == 5);
	REQUIRE(reg_cap::register_groups(32) == 4);
	REQUIRE(reg_cap::needs_cap(33, 32)); // 5 groups against 4
	REQUIRE_FALSE(reg_cap::needs_cap(62, 57)); // both 8 groups
	REQUIRE_FALSE(reg_cap::needs_cap(64, 0));  // no original recorded
}

TEST_CASE("Register cap puts .maxnreg on the one kernel", "[reg-cap]")
{
	const std::string ptx =
		".visible .entry _Z1ai(\n.param .u32 p\n)\n.maxntid 128, 1, 1\n"
		".minnctapersm 1\n{\nret;\n}\n"
		".visible .entry _Z1aiExtra(\n.param .u32 p\n)\n{\nret;\n}\n";
	bool found = false;
	auto out = reg_cap::with_maxnreg(ptx, "_Z1ai", 60, &found);
	REQUIRE(found);
	REQUIRE(out.find(")\n.maxnreg 60\n.maxntid 128, 1, 1\n.minnctapersm 1\n{") !=
		std::string::npos);
	// the longer name is not touched
	REQUIRE(out.find("_Z1aiExtra(\n.param .u32 p\n)\n{") != std::string::npos);
	// an existing .maxnreg is lowered, never raised
	auto lower = reg_cap::with_maxnreg(out, "_Z1ai", 56);
	REQUIRE(lower.find(".maxnreg 56\n") != std::string::npos);
	REQUIRE(lower.find(".maxnreg 60") == std::string::npos);
	auto same = reg_cap::with_maxnreg(lower, "_Z1ai", 60);
	REQUIRE(same == lower);
	// a kernel that is not there: unchanged
	auto none = reg_cap::with_maxnreg(ptx, "_Z9missingv", 56, &found);
	REQUIRE_FALSE(found);
	REQUIRE(none == ptx);
}
