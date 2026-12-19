#include "catch2/catch_test_macros.hpp"
#include "gpu_recstream_layout.h"
#include "recstream_ptx.h"
#include <cstdint>
#include <cstdlib>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

// The record stream's one layout definition (1534, stage one; plan
// results gpu/rec-design-20261129, STAGE1.md, build step B1). The formulas
// below are written from STAGE1.md section 2 and SPEC 2.2-2.4 independently
// of the header's; the device functions are checked against the header by
// its fingerprint ([recstream-layout] cases of the device text, step B2).
using namespace bpftime_recstream;

namespace
{
const uint64_t ENTRIES[] = { 1, 2, 1000, 13005, 32768, (1u << 24) - 1 };
const uint64_t SIZES[] = { 8, 16, 56, 1024 };
constexpr uint64_t MiB = 1024 * 1024;

struct fnv {
	uint64_t h = 0xcbf29ce484222325ull;
	void add(uint64_t v)
	{
		for (int i = 0; i < 8; i++) {
			h ^= (v >> (8 * i)) & 0xff;
			h *= 0x100000001b3ull;
		}
	}
};
} // namespace

TEST_CASE("Record stream layout: regions and STAGE1's figures",
	  "[recstream-layout]")
{
	// STAGE1 section 2, at the default with 16-B records
	REQUIRE(device_bytes(32768, 16) == 1589760);
	REQUIRE(staging_bytes(32768, 16) == 787136);
	REQUIRE(shared_bytes(32768, 16) == 1581056);
	REQUIRE(device_bytes(32768, 16) + staging_bytes(32768, 16) +
			shared_bytes(32768, 16) ==
		3957952);
	// a counters-only block: header, one closed word, reader state,
	// counters (SPEC 2.2: 128 + 384 + 16,384)
	REQUIRE(COUNTERS_ONLY_BYTES == 128 + 384 + 16384);
	REQUIRE(word_offset() == 128);
	REQUIRE(rs_offset(0) == 256);
	REQUIRE(counter_offset(0, 0) == 512);
	REQUIRE(counter_offset(NUM_CTR_ROWS - 1, CTR_SHARDS - 1) + 8 ==
		COUNTERS_ONLY_BYTES);
	for (uint32_t r = 0; r < NUM_CTR_ROWS; r++)
		for (uint32_t c = 0; c < CTR_SHARDS; c++)
			REQUIRE(counter_offset(r, c) ==
				512 + (uint64_t(r) * 256 + c) * 8);
	for (uint64_t e : ENTRIES) {
		for (uint64_t s : SIZES) {
			INFO("E " << e << " S " << s);
			const uint64_t slot = 8 + s;
			REQUIRE(slot_bytes(s) == slot);
			REQUIRE(device_bytes(e, s) ==
				128 + 384 + 16384 + 2 * e * slot);
			REQUIRE(staging_bytes(e, s) == 704 + e * slot);
			REQUIRE(shared_bytes(e, s) == 4096 + 4096 + 2 * e * slot);
			REQUIRE(queue_entries(e) == 2 * e);
			for (uint32_t b = 0; b < 2; b++) {
				for (uint64_t i : { uint64_t(0), uint64_t(1),
						    e - 1 }) {
					const uint64_t off =
						slot_offset(e, s, b, i);
					REQUIRE(off == 16896 + (b * e + i) * slot);
					REQUIRE(off % 8 == 0);
				}
			}
			// the two buffers are adjacent, the last slot ends the
			// block
			REQUIRE(slot_offset(e, s, 1, 0) ==
				slot_offset(e, s, 0, e - 1) + slot);
			REQUIRE(slot_offset(e, s, 1, e - 1) + slot ==
				device_bytes(e, s));
			// staging: tag word, then the payload, slot by slot
			REQUIRE(staging_tag_offset(s, 0) == 704);
			REQUIRE(staging_payload_offset(s, 0) == 712);
			REQUIRE(staging_tag_offset(s, e - 1) + slot ==
				staging_bytes(e, s));
			REQUIRE(staging_tag_offset(s, e - 1) % 8 == 0);
		}
	}
	// staging: header 16 words, counter sums by (row, SM group), the
	// three fault counts
	REQUIRE(staging_header_offset(SH_WORDS - 1) + 8 == 128);
	REQUIRE(staging_counter_offset(0, 0) == 128);
	REQUIRE(staging_counter_offset(NUM_CTR_ROWS - 1, CTR_SM_GROUPS - 1) +
			8 ==
		640);
	REQUIRE(staging_fault_offset(0) == 640);
	REQUIRE(staging_fault_offset(2) + 8 <= 704);
	// device header words inside the 128 B header
	for (uint32_t w : { (uint32_t)HDR_MAGIC, (uint32_t)HDR_GEOMETRY,
			    (uint32_t)HDR_COUNTERS_ONLY,
			    (uint32_t)HDR_TAKE_FAULT,
			    (uint32_t)HDR_CHAIN_FAULT,
			    (uint32_t)HDR_TAG_MISMATCH,
			    (uint32_t)HDR_LAYOUT_FP,
			    (uint32_t)HDR_TEST_STALL,
			    (uint32_t)HDR_TEST_SLOT,
			    (uint32_t)HDR_TEST_COMMIT,
			    (uint32_t)(HDR_TEST_COMMIT +
				       TEST_STALL_STRIDE * (TEST_STALLS - 1)) })
		REQUIRE(header_offset(w) + 8 <= 128);
	// the test stalls' words follow each other without overlapping
	REQUIRE(HDR_TEST_SLOT == HDR_TEST_STALL + 1);
	REQUIRE(HDR_TEST_COMMIT == HDR_TEST_STALL + 2);
	REQUIRE(TEST_STALL_STRIDE >= 3);
	REQUIRE(HDR_TEST_STALL > HDR_LAYOUT_FP);
	REQUIRE(test_stall_key(0, 7) == 8);
	REQUIRE(test_stall_key(1, 7) == (uint64_t(1) << 32) + 8);
}

TEST_CASE("Record stream reader state words are distinct and placed",
	  "[recstream-layout]")
{
	const uint32_t switch_words[] = {
		RS_OPEN,     RS_CLOSED,	  RS_STATE0, RS_STATE1,	  RS_LAP0,
		RS_LAP1,     RS_N0,	  RS_N1,     RS_EPOCH,	  RS_EP0,
		RS_EP1,	     RS_JOB_PASS, RS_JOB_KIND, RS_JOB_BUF, RS_RESERVED,
		RS_OVER,     RS_CLOSED_CUR, RS_SEALS
	};
	const uint32_t scan_words[] = { RS_DONE0, RS_DONE1, RS_TAKEN };
	std::set<uint32_t> seen;
	for (uint32_t w : switch_words) {
		REQUIRE(seen.insert(w).second);
		REQUIRE(rs_offset(w) + 8 <= RS_OFF + RS_BYTES);
	}
	for (uint32_t w : scan_words) {
		REQUIRE(seen.insert(w).second);
		// the words the scan kernel's `red`s hit sit on the second
		// 128-B line, away from the switch thread's own
		REQUIRE(rs_offset(w) >= RS_OFF + 128);
		REQUIRE(rs_offset(w) + 8 <= RS_OFF + RS_BYTES);
	}
	for (uint32_t b = 0; b < 2; b++) {
		REQUIRE(rs_state(b) == (b ? RS_STATE1 : RS_STATE0));
		REQUIRE(rs_lap(b) == (b ? RS_LAP1 : RS_LAP0));
		REQUIRE(rs_n(b) == (b ? RS_N1 : RS_N0));
		REQUIRE(rs_ep(b) == (b ? RS_EP1 : RS_EP0));
		REQUIRE(rs_done(b) == (b ? RS_DONE1 : RS_DONE0));
	}
	// staging header words distinct
	std::set<uint32_t> sh;
	for (uint32_t w : { SH_PASS, SH_INFO, SH_JOB_LAP, SH_JOB_EP, SH_N0,
			    SH_N1, SH_DONE0, SH_DONE1, SH_LEFT, SH_RESERVED,
			    SH_OVER, SH_CLOSED_CUR, SH_SEALS, SH_TAKEN,
			    SH_EPOCH, SH_PEEK })
		REQUIRE((sh.insert(w).second && w < SH_WORDS));
}

TEST_CASE("Record stream counter shards are 1531's (SM, lane) form",
	  "[recstream-layout]")
{
	std::set<uint32_t> hit;
	for (uint32_t sm = 0; sm < 8; sm++)
		for (uint32_t lane = 0; lane < 32; lane++) {
			const uint32_t c = counter_shard(sm, lane);
			REQUIRE(c == ((sm & 7u) << 5 | lane));
			REQUIRE(c < CTR_SHARDS);
			hit.insert(c);
		}
	REQUIRE(hit.size() == CTR_SHARDS);
	// SMs above 7 fold onto the same shards
	REQUIRE(counter_shard(9, 31) == counter_shard(1, 31));
	REQUIRE(counter_shard(15, 0) == 7u << 5);
	// rows of STAGE1 section 3 / SPEC 2.2
	REQUIRE(CTR_FULL == 0);
	REQUIRE(CTR_CLOSED == 1);
	REQUIRE(CTR_SIZE == 2);
	REQUIRE(CTR_UNROUTED == 3);
	REQUIRE(CTR_NORING == 4);
	REQUIRE(CTR_ALIGN == 5);
}

TEST_CASE("Record stream words decode what they encode",
	  "[recstream-layout]")
{
	// reservation word: COUNT 63-6 | LAP 5-2 | CLOSED 1 | BUF 0
	const uint64_t counts[] = { 0, 1, 32767, 32768, (uint64_t(1) << 58) - 1 };
	for (uint64_t lap = 0; lap < 16; lap++)
		for (int closed = 0; closed < 2; closed++)
			for (uint64_t buf = 0; buf < 2; buf++)
				for (uint64_t c : counts) {
					const uint64_t w =
						make_word(c, lap, closed, buf);
					REQUIRE(w == ((c << 6) | (lap << 2) |
						      (uint64_t(closed) << 1) |
						      buf));
					REQUIRE(count_of(w) == c);
					REQUIRE(lap_of(w) == lap);
					REQUIRE(is_closed(w) == (closed != 0));
					REQUIRE(buf_of(w) == buf);
					// a writer's add never changes the
					// reader's bits, carry included
					REQUIRE(((w + W_ADD) & 63) == (w & 63));
					// the CLAMP keeps the reader's bits
					const uint64_t cl = with_count(w, 32768);
					REQUIRE(count_of(cl) == 32768);
					REQUIRE((cl & 63) == (w & 63));
				}
	REQUIRE(W_ADD == 0x40);
	REQUIRE(W_CLOSED_WORD == 2);
	// COUNT's carry leaves at bit 63
	const uint64_t top = make_word((uint64_t(1) << 58) - 1, 9, false, 1);
	REQUIRE(top + W_ADD == make_word(0, 9, false, 1));

	// commit word: 1 << 63 | LAP << 44 | words << 32 | i; bits 62-48 zero
	for (uint64_t lap = 0; lap < 16; lap++)
		for (uint64_t words : { uint64_t(1), uint64_t(2), uint64_t(127),
					uint64_t(128) })
			for (uint64_t i : { uint64_t(0), uint64_t(1),
					    uint64_t(32767),
					    (uint64_t(1) << 24) - 1 }) {
				const uint64_t c = make_commit(lap, words, i);
				REQUIRE(c == ((uint64_t(1) << 63) | (lap << 44) |
					      (words << 32) | i));
				REQUIRE(c != 0);
				REQUIRE(is_committed(c));
				REQUIRE((c & (((uint64_t(1) << 15) - 1) << 48)) ==
					0);
				REQUIRE(commit_lap(c) == lap);
				REQUIRE(commit_words(c) == words);
				REQUIRE(commit_index(c) == i);
				// another lap differs in the LAP field only
				const uint64_t o =
					make_commit((lap + 1) & 15, words, i);
				REQUIRE((o ^ c) == (((lap ^ ((lap + 1) & 15))
						     << 44)));
			}

	// the routed call's geom: CAP | log2 NSH << 24 | S/8 << 32 | words << 40
	for (uint64_t cap : { uint64_t(1), uint64_t(32768),
			      (uint64_t(1) << 24) - 1 })
		for (uint64_t sw : { uint64_t(1), uint64_t(2), uint64_t(128) })
			for (uint64_t rw : { uint64_t(1), sw }) {
				const uint64_t g = make_geom(cap, sw, rw);
				REQUIRE(g == (cap | (sw << 32) | (rw << 40)));
				REQUIRE(geom_cap(g) == cap);
				REQUIRE(geom_log2_nsh(g) == 0);
				REQUIRE(geom_s_words(g) == sw);
				REQUIRE(geom_rec_words(g) == rw);
			}

	// queue entry header: epoch (31 bits) << 33 | LATE << 32 |
	// (words - 1) << 24 | index (24 bits)
	for (uint64_t ep : { uint64_t(0), uint64_t(1), uint64_t(0x7fffffff),
			     uint64_t(0x80000005), ~uint64_t(0) })
		for (int late = 0; late < 2; late++)
			for (uint64_t words : { uint64_t(1), uint64_t(2),
						uint64_t(128) })
				for (uint64_t i : { uint64_t(0), uint64_t(5),
						    (uint64_t(1) << 24) - 1 }) {
					const uint64_t h = make_entry_header(
						ep, late, words, i);
					REQUIRE(h == (((ep & 0x7fffffff) << 33) |
						      (uint64_t(late) << 32) |
						      ((words - 1) << 24) | i));
					REQUIRE(entry_epoch(h) ==
						(ep & 0x7fffffff));
					REQUIRE(entry_late(h) == (late != 0));
					REQUIRE(entry_words(h) == words);
					REQUIRE(entry_index(h) == i);
				}

	// the staging header's info word
	for (uint32_t row = ROW_NONE; row <= ROW_C; row++)
		for (uint32_t kind = JOB_NONE; kind <= JOB_RESCAN; kind++)
			for (uint32_t b = 0; b < 2; b++)
				for (uint32_t s0 = BS_FREE; s0 <= BS_RETIRED; s0++)
					for (int ct = 0; ct < 2; ct++) {
						const uint64_t v = info_word(
							row, kind, b, 1 - b, b,
							s0, BS_RETIRED - s0, ct,
							!ct);
						REQUIRE(info_row(v) == row);
						REQUIRE(info_job_kind(v) == kind);
						REQUIRE(info_job_buf(v) == b);
						REQUIRE(info_open(v) == 1 - b);
						REQUIRE(info_closed(v) == b);
						REQUIRE(info_state(v, 0) == s0);
						REQUIRE(info_state(v, 1) ==
							BS_RETIRED - s0);
						REQUIRE(((v & INFO_CLAMP_TRIED) !=
							 0) == (ct != 0));
						REQUIRE(((v & INFO_CLAMP_OK) !=
							 0) == (ct == 0));
					}
}

TEST_CASE("Record stream map info packing and status words",
	  "[recstream-layout]")
{
	for (uint64_t e : ENTRIES)
		for (uint64_t s = 8; s <= 1024; s += 8)
			for (int hb = 0; hb < 2; hb++) {
				const uint64_t v = pack_map_info(e, s, hb);
				REQUIRE(v == (e | ((s / 8) << 24) |
					      (uint64_t(hb) << 32)));
				REQUIRE(info_entries(v) == e);
				REQUIRE(info_value_size(v) == s);
				REQUIRE(info_has_buffers(v) == (hb != 0));
				REQUIRE((v & ~INFO_HAS_BUFFERS) ==
					geometry_word(e, s));
			}
	// STAGE1 section 8's table
	const uint32_t table[][2] = {
		{ SW_DELIVERIES, 0 },	      { SW_STATE, 1 },
		{ SW_OWNER_PID, 2 },	      { SW_SYNCS_COVERED, 3 },
		{ SW_ATTEMPTS, 4 },	      { SW_RESERVED, 5 },
		{ SW_ENQUEUED, 6 },	      { SW_CONSUMED, 7 },
		{ SW_OPEN, 8 },		      { SW_PENDING, 9 },
		{ SW_DROP_FULL, 10 },	      { SW_DROP_CLOSED, 11 },
		{ SW_DROP_SIZE, 12 },	      { SW_DROP_ALIGN, 13 },
		{ SW_DROP_UNROUTED, 14 },     { SW_DROP_NO_ROOM, 15 },
		{ SW_LOST_PENDING_AT_EXIT, 16 }, { SW_FAULTS, 17 },
		{ SW_HELD_PASSES, 18 },	      { SW_GEOMETRY, 19 },
		{ SW_DROP_EXIT_QUEUE_FULL, 20 }, { SW_UNACCOUNTED_MAX, 21 },
		{ SW_DROP_NORING, 22 },	      { SW_NORING_SIZE, 23 },
		{ SW_EXIT_DELIVERY, 24 },     { SW_READER_STATE, 25 },
		{ SW_NORING_ALIGN, 26 },      { SW_NORING_UNROUTED, 27 },
		{ SW_PRODUCERS_REFUSED, 28 }
	};
	std::set<uint32_t> seen;
	for (const auto &t : table) {
		REQUIRE(t[0] == t[1]);
		REQUIRE(seen.insert(t[0]).second);
	}
	REQUIRE(NUM_STATUS_WORDS == 29);
	for (uint32_t w = 0; w < NUM_STATUS_WORDS; w++)
		REQUIRE(is_map_level_word(w) ==
			(w == 22 || w == 23 || w == 26 || w == 27 || w == 28));
	REQUIRE(STATUS_KEY_BASE == 0x40000000u);
	REQUIRE(ST_NONE == 0);
	REQUIRE(ST_LIVE == 1);
	REQUIRE(ST_EXITED == 2);
	REQUIRE(ST_DIED == 3);
	REQUIRE(RD_RUNNING == 0);
	REQUIRE(RD_FAILED_LAUNCH == 1);
	REQUIRE(RD_FAILED_QUERY == 2);
}

TEST_CASE("Record stream geometry follows the declaration",
	  "[recstream-layout]")
{
	const uint64_t cap = DEFAULT_MAX_MB * MiB;
	const uint64_t floor = DEFAULT_MIN_ENTRIES;
	REQUIRE(floor == 32768);
	// the default
	geometry g = geometry_for(4, 16, 32768, floor, cap);
	REQUIRE(g.err == 0);
	REQUIRE(g.s == 16);
	REQUIRE(g.slot == 24);
	REQUIRE(g.e == 32768);
	REQUIRE(g.qe == 65536);
	REQUIRE_FALSE(g.lowered);
	// a smaller declaration gets the floor; the floor can be lowered
	REQUIRE(geometry_for(4, 16, 16384, floor, cap).e == 32768);
	REQUIRE(geometry_for(4, 16, 16384, 16384, cap).e == 16384);
	REQUIRE(geometry_for(4, 16, 44, 0, cap).e == 44);
	REQUIRE(geometry_for(4, 16, 65536, floor, cap).e == 65536);
	// 1,024-B records: the floor does not fit and is lowered to the
	// largest E with 5 x E x 1,032 <= 64 MiB
	g = geometry_for(4, 1024, 4, floor, cap);
	REQUIRE(g.err == 0);
	REQUIRE(g.e == 13005);
	REQUIRE(g.lowered);
	REQUIRE(5 * 13005 * 1032 <= cap);
	REQUIRE(5 * 13006 * 1032 > cap);
	// a declaration that does not fit by itself fails: nothing is
	// halved silently
	REQUIRE(geometry_for(4, 1024, 32768, floor, cap).err == 7);
	REQUIRE(geometry_for(4, 1024, 13006, floor, cap).err == 7);
	REQUIRE(geometry_for(4, 1024, 13005, floor, cap).err == 0);
	// E below 2^24 (the entries' index field)
	const uint64_t huge = uint64_t(1) << 40;
	REQUIRE(geometry_for(4, 8, uint64_t(1) << 24, floor, huge).err == 7);
	g = geometry_for(4, 8, (uint64_t(1) << 24) - 1, floor, huge);
	REQUIRE(g.err == 0);
	REQUIRE(g.e == (uint64_t(1) << 24) - 1);
	g = geometry_for(4, 8, 1, uint64_t(1) << 30, huge);
	REQUIRE(g.err == 0);
	REQUIRE(g.e == (uint64_t(1) << 24) - 1);
	// invalid declarations
	REQUIRE(geometry_for(8, 16, 32768, floor, cap).err == 22);
	REQUIRE(geometry_for(4, 0, 32768, floor, cap).err == 22);
	REQUIRE(geometry_for(4, 4, 32768, floor, cap).err == 22);
	REQUIRE(geometry_for(4, 12, 32768, floor, cap).err == 22);
	REQUIRE(geometry_for(4, 1032, 4, floor, cap).err == 22);
	REQUIRE(geometry_for(4, 16, 0, floor, cap).err == 22);
	REQUIRE(geometry_for(4, 8, 1, floor, cap).err == 0);
	REQUIRE(geometry_for(4, 1024, 1, floor, cap).err == 0);
	// whatever fits: E >= max_entries, within the cap, lowered only
	// below the floor
	for (uint64_t s : SIZES)
		for (uint64_t m = 1; m < (uint64_t(1) << 22); m = m * 3 + 1) {
			INFO("S " << s << " max_entries " << m);
			g = geometry_for(4, s, m, floor, cap);
			if (5 * m * (8 + s) > cap) {
				REQUIRE(g.err == 7);
				continue;
			}
			REQUIRE(g.err == 0);
			REQUIRE(g.e >= m);
			REQUIRE(5 * g.e * (8 + s) <= cap);
			REQUIRE(g.lowered == (g.e < floor));
			if (g.lowered)
				REQUIRE(5 * (g.e + 1) * (8 + s) > cap);
			else
				REQUIRE(g.e == (m > floor ? m : floor));
		}
}

TEST_CASE("Record stream layout fingerprint covers constants and offsets",
	  "[recstream-layout]")
{
	fnv f;
	const uint64_t constants[] = {
		TYPE_ID,	 NSH,		  LOG2_NSH,	 W_BUF,
		W_CLOSED,	 W_LAP_SHIFT,	  W_LAP_MASK,	 W_COUNT_SHIFT,
		W_ADD,		 C_COMMITTED,	  C_LAP_SHIFT,	 C_WORDS_SHIFT,
		C_WORDS_MASK,	 C_INDEX_MASK,	  CTR_FULL,	 CTR_CLOSED,
		CTR_SIZE,	 CTR_UNROUTED,	  CTR_NORING,	 CTR_ALIGN,
		NUM_CTR_ROWS,	 CTR_SHARDS,	  HEADER_BYTES,	 WORD_OFF,
		RS_OFF,		 RS_BYTES,	  CTR_OFF,	 BUF_OFF,
		HDR_MAGIC,	 HDR_GEOMETRY,	  HDR_COUNTERS_ONLY,
		HDR_TAKE_FAULT,	 HDR_CHAIN_FAULT, HDR_TAG_MISMATCH,
		HDR_LAYOUT_FP,	 MAGIC,		  RS_OPEN,	 RS_CLOSED,
		HDR_TEST_STALL,	 HDR_TEST_SLOT,	  HDR_TEST_COMMIT,
		TEST_STALLS,	 TEST_STALL_STRIDE, STG_HDR_OFF,
		SH_N1,		 SH_DONE1,
		RS_STATE0,	 RS_LAP0,	  RS_N0,	 RS_EPOCH,
		RS_EP0,		 RS_JOB_PASS,	  RS_JOB_KIND,	 RS_JOB_BUF,
		RS_RESERVED,	 RS_OVER,	  RS_CLOSED_CUR, RS_SEALS,
		RS_DONE0,	 RS_TAKEN,	  BS_FREE,	 BS_ACTIVE,
		BS_RETIRED,	 JOB_NONE,	  JOB_FIRST,	 JOB_RESCAN,
		ROW_X,		 ROW_S,		  ROW_E,	 ROW_H,
		ROW_B,		 ROW_C,		  SW_GRANT,	 SW_LATE_OK,
		SW_FINAL,	 STG_CTR_OFF,	  STG_FAULT_OFF, STG_SLOTS_OFF,
		SH_PASS,	 SH_INFO,	  SH_JOB_LAP,	 SH_JOB_EP,
		SH_N0,		 SH_DONE0,	  SH_LEFT,	 SH_RESERVED,
		SH_OVER,	 SH_CLOSED_CUR,	  SH_SEALS,	 SH_TAKEN,
		SH_EPOCH,	 SH_PEEK,	  INFO_CLAMP_TRIED,
		INFO_CLAMP_OK,	 QH_EPOCH_SHIFT,  QH_LATE,	 QH_WORDS_SHIFT,
		STATUS_KEY_BASE, NUM_STATUS_WORDS, INFO_HAS_BUFFERS
	};
	for (uint64_t c : constants)
		f.add(c);
	for (uint64_t e : { uint64_t(1), uint64_t(2), uint64_t(32768),
			    (uint64_t(1) << 24) - 1 })
		for (uint64_t s : { uint64_t(8), uint64_t(16), uint64_t(56),
				    uint64_t(1024) }) {
			f.add(slot_offset(e, s, 0, 0));
			f.add(slot_offset(e, s, 1, 0));
			f.add(slot_offset(e, s, 1, e - 1));
			f.add(device_bytes(e, s));
			f.add(staging_tag_offset(s, e - 1));
			f.add(staging_bytes(e, s));
			f.add(shared_bytes(e, s));
			f.add(pack_map_info(e, s, true));
			f.add(make_geom(e, s / 8, s / 8));
			f.add(make_entry_header(e, true, s / 8, e - 1));
		}
	f.add(make_word(5, 9, true, 1));
	f.add(make_commit(9, 3, 77));
	f.add(counter_offset(CTR_ALIGN, counter_shard(9, 31)));
	f.add(staging_counter_offset(CTR_ALIGN, 7));
	f.add(info_word(ROW_B, JOB_RESCAN, 1, 1, 0, BS_ACTIVE, BS_RETIRED,
			true, false));
	f.add((uint64_t(1) << 32 | 7) + 1); // test_stall_key(1, 7)
	REQUIRE(RECSTREAM_LAYOUT_FP == f.h);
	REQUIRE(layout_fingerprint() == f.h);
}

// ---------------------------------------------------- the generated PTX
// (build step B2): the shipped device functions, read as text. No GPU.
namespace
{
std::vector<std::string> ptx_lines(const char *text)
{
	std::vector<std::string> out;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l);)
		out.push_back(l);
	return out;
}
size_t occurrences(const std::string &text, const std::string &what)
{
	size_t n = 0;
	for (size_t i = text.find(what); i != std::string::npos;
	     i = text.find(what, i + 1))
		n++;
	return n;
}
// The text of one function or kernel: from its header to its closing brace.
std::string body_of(const std::string &ptx, const std::string &header)
{
	const size_t a = ptx.find(header);
	if (a == std::string::npos)
		return "";
	const size_t b = ptx.find("\n}\n", a);
	return ptx.substr(a, b == std::string::npos ? std::string::npos :
						     b + 3 - a);
}
// The line numbers of the lines matching re.
std::vector<size_t> lines_matching(const std::string &text,
				   const std::string &re)
{
	std::vector<size_t> out;
	const std::regex r(re);
	const auto ls = ptx_lines(text.c_str());
	for (size_t i = 0; i < ls.size(); i++)
		if (std::regex_search(ls[i], r))
			out.push_back(i);
	return out;
}
} // namespace

TEST_CASE("The shipped record stream functions keep their memory orders",
	  "[recstream-layout]")
{
	const std::string ptx = RECSTREAM_PTX;
	// SPEC 3.2: W1, W2, W4; F1, F2 and the patch-time counts
	CHECK(occurrences(ptx, "ld.relaxed.gpu.global.b64") == 1); // W1
	CHECK(occurrences(ptx, "atom.acquire.gpu.global.add.u64") == 1); // W2 (acquire only: gpu/w2-20261219)
	CHECK(occurrences(ptx, "st.release.gpu.global.b64") == 1); // W4
	CHECK(occurrences(ptx, "red.relaxed.gpu.global.add.u64") == 3); // F1 F2 count
	// the only weak accesses are W3's: the caller's record (a generic
	// 8-byte load) and the slot's payload (a global 8-byte store)
	const std::regex weak(
		R"(^\s*(ld|st)\.(volatile\.)?(global\.)?[usb]\d+\s|^\s*(atom|red)\.(global\.)?(add|cas|exch|min|max))");
	size_t weak_loads = 0, weak_stores = 0;
	for (const auto &l : ptx_lines(RECSTREAM_PTX)) {
		if (!std::regex_search(l, weak))
			continue;
		INFO(l);
		if (std::regex_search(l, std::regex(R"(^\s*ld\.u64\s)")))
			weak_loads++;
		else if (std::regex_search(l,
					   std::regex(R"(^\s*st\.global\.u64\s)")))
			weak_stores++;
		else
			FAIL("another weak access");
	}
	CHECK(weak_loads == 1);
	CHECK(weak_stores == 1);
	// W3 before W4: the payload store comes before the commit's release
	// in the text (a count alone would pass W4 moved before W3)
	{
		const std::string emit =
			body_of(ptx, "__bpftime_recstream_emit(");
		const auto w3 = lines_matching(emit, R"(^\s*st\.global\.u64\s)");
		const auto w4 = lines_matching(
			emit, R"(^\s*st\.release\.gpu\.global\.b64\s)");
		REQUIRE(w3.size() == 1);
		REQUIRE(w4.size() == 1);
		CHECK(w3[0] < w4[0]);
	}
	// three functions, not visible, no module header
	CHECK(occurrences(ptx, ".func ") + occurrences(ptx, ".func\t") == 3);
	CHECK(occurrences(ptx, "__bpftime_recstream_emit(") == 1);
	CHECK(occurrences(ptx, "__bpftime_recstream_count(") == 1);
	CHECK(occurrences(ptx, "__bpftime_recstream_layout_fp(") == 1);
	CHECK(occurrences(ptx, ".visible") == 0);
	CHECK(occurrences(ptx, ".version") == 0);
	CHECK(occurrences(ptx, ".target") == 0);
	// the layout it was built with
	std::smatch m;
	const std::regex fp(
		R"(__bpftime_recstream_layout_fp\(\)\s*\{[^}]*mov\.u64\s+%rd\d+,\s*(-?\d+);)");
	REQUIRE(std::regex_search(ptx, m, fp));
	CHECK((uint64_t)std::stoll(m[1].str()) == RECSTREAM_LAYOUT_FP);
	// ptxas takes the text for the Orin (sm_87) behind a module header
	const char *ptxas = "/usr/local/cuda/bin/ptxas";
	if (access(ptxas, X_OK) != 0)
		SKIP("no ptxas");
	char path[] = "/tmp/bpftime-recstream-XXXXXX";
	const int fd = mkstemp(path);
	REQUIRE(fd >= 0);
	const std::string module =
		".version 7.8\n.target sm_87\n.address_size 64\n" + ptx;
	REQUIRE(write(fd, module.data(), module.size()) ==
		(ssize_t)module.size());
	close(fd);
	const std::string cmd = std::string(ptxas) +
				" -arch=sm_87 -o /dev/null " + path +
				" > /dev/null 2>&1";
	const int rc = std::system(cmd.c_str());
	unlink(path);
	CHECK(rc == 0);
}

// (build step B3): the reader kernels, read as text. No GPU.
TEST_CASE("The record stream reader kernels keep their memory orders",
	  "[recstream-layout]")
{
	const std::string ptx = RECSTREAM_READER_PTX;
	// every access of the block is a strong .gpu access in the order STAGE1
	// section 4 gives it; the weak ones are the payload copy and staging
	CHECK(occurrences(ptx, "ld.acquire.gpu.global.b64") == 1); // commit
	CHECK(occurrences(ptx, "atom.relaxed.gpu.global.cas.b64") == 2); // CLAMP, take
	CHECK(occurrences(ptx, "atom.acq_rel.gpu.global.exch.b64") == 3); // X S C
	CHECK(occurrences(ptx, "red.relaxed.gpu.global.add.u64") == 4); // faults done taken
	// the scan: one ballot of the valid slots before the warp's copy, one of
	// the takes; the copy between two bar.warp.syncs (each lane's acquire
	// before the other lanes' loads, every copy before any take)
	CHECK(occurrences(ptx, "vote.sync.ballot.b32") == 2);
	CHECK(occurrences(ptx, "bar.warp.sync") == 2);
	CHECK(occurrences(ptx, "shfl.sync.idx.b32") == 1);
	size_t weak_loads = 0, weak_stores = 0, exch = 0;
	const std::regex any_access(R"(^\s*(ld|st|atom|red)\.)");
	for (const auto &l : ptx_lines(RECSTREAM_READER_PTX)) {
		if (!std::regex_search(l, any_access))
			continue;
		INFO(l);
		if (std::regex_search(
			    l, std::regex(R"(^\s*(ld|st)\.(param|local)\.)")) ||
		    std::regex_search(
			    l,
			    std::regex(
				    R"(^\s*(ld|st)\.relaxed\.gpu\.global\.b64\s)")) ||
		    std::regex_search(
			    l, std::regex(R"(^\s*ld\.acquire\.gpu\.global\.b64\s)")) ||
		    std::regex_search(
			    l,
			    std::regex(
				    R"(^\s*atom\.relaxed\.gpu\.global\.cas\.b64\s)")) ||
		    std::regex_search(
			    l, std::regex(
				       R"(^\s*red\.relaxed\.gpu\.global\.add\.u64\s)")))
			continue;
		if (std::regex_search(
			    l, std::regex(R"(^\s*atom\.acq_rel\.gpu\.global\.exch\.b64\s)")))
			exch++;
		else if (std::regex_search(l, std::regex(R"(^\s*ld\.global\.u64\s)")))
			weak_loads++;
		else if (std::regex_search(l, std::regex(R"(^\s*st\.global\.u64\s)")))
			weak_stores++;
		else
			FAIL("another access");
	}
	CHECK(exch == 3);
	CHECK(weak_loads == 1); // the payload word the scan copies
	// staging only: a reader-state store made weak (done's store of 0 must
	// be strong, SPEC 5.2) adds one. The switch kernel: 16 header words, the
	// counter sums, 3 fault words; the scan: the payload and three tags.
	const std::string sw = body_of(ptx, ".entry bpftime_rec_switch(");
	const std::string sc = body_of(ptx, ".entry bpftime_rec_scan(");
	REQUIRE(!sw.empty());
	REQUIRE(!sc.empty());
	CHECK(weak_stores == 24);
	CHECK(lines_matching(sw, R"(^\s*st\.global\.u64\s)").size() ==
	      SH_WORDS + 1 + 3);
	CHECK(lines_matching(sc, R"(^\s*st\.global\.u64\s)").size() == 4);
	// the scan copies the payload only after the commit word's acquire
	{
		const auto acq =
			lines_matching(sc, R"(^\s*ld\.acquire\.gpu\.global\.b64\s)");
		const auto copy = lines_matching(sc, R"(^\s*ld\.global\.u64\s)");
		REQUIRE(acq.size() == 1);
		REQUIRE(copy.size() == 1);
		CHECK(acq[0] < copy[0]);
	}
	// the ballot's member mask is computed (the lanes the warp has), not
	// the full mask: the block's last warp may be partial (a full mask
	// there passes the GPU tests on this Orin, so the text is checked)
	{
		std::smatch m;
		const std::regex ballot(
			R"(vote\.sync\.ballot\.b32\s+%r\d+,\s*%p\d+,\s*([^;\s]+);)");
		REQUIRE(std::regex_search(sc, m, ballot));
		CHECK(m[1].str().rfind("%r", 0) == 0);
	}
	// the layout the module was built with (the agent checks it too)
	{
		std::smatch m;
		const std::regex fp(
			R"(\.visible \.global \.align 8 \.u64 bpftime_rec_reader_layout_fp = (-?\d+);)");
		REQUIRE(std::regex_search(ptx, m, fp));
		CHECK((uint64_t)std::stoll(m[1].str()) == RECSTREAM_LAYOUT_FP);
	}
	CHECK(occurrences(ptx, ".visible .entry bpftime_rec_switch(") == 1);
	CHECK(occurrences(ptx, ".visible .entry bpftime_rec_scan(") == 1);
	CHECK(occurrences(ptx, ".maxntid 96, 1, 1") == 1);
	CHECK(occurrences(ptx, ".maxntid 256, 1, 1") == 1);
	// ptxas takes the whole module for the Orin (sm_87)
	const char *ptxas = "/usr/local/cuda/bin/ptxas";
	if (access(ptxas, X_OK) != 0)
		SKIP("no ptxas");
	char path[] = "/tmp/bpftime-recstream-reader-XXXXXX";
	const int fd = mkstemp(path);
	REQUIRE(fd >= 0);
	REQUIRE(write(fd, ptx.data(), ptx.size()) == (ssize_t)ptx.size());
	close(fd);
	const std::string cmd = std::string(ptxas) +
				" -arch=sm_87 -o /dev/null " + path +
				" > /dev/null 2>&1";
	const int rc = std::system(cmd.c_str());
	unlink(path);
	CHECK(rc == 0);
}
