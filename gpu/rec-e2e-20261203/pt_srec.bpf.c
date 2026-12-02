/* Records from GPU probes into the record stream (1534; RULES-srec.md,
 * 2026-12-03): ../rec/pt_rec.bpf.c with the map's type a parameter.
 *   -DREC_MAPTYPE=1534 (default 1527, as ../rec)
 *   -DREC_CHK_TYPE=1531 the check counters in a sum array (default 1503)
 *   -DREC_NOSEQ        with REC_CHK: no per-thread sequence (word 2 = 0)
 * Original header:
 * one 1527 (GPU_RINGBUF_MAP) map, written with bpf_perf_event_output
 * (helper 25) from one probe per kernel.
 *
 *   placement: exit (kretprobe) by default; -DREC_ENTRY: entry (kprobe)
 *   rate:  -DREC_RATE=REC_THREAD every thread, REC_WARP lane 0 (%laneid),
 *          REC_LEADER global thread 0 of each launch
 *   mode:  -DREC_MODE=REC_DECL  the probe returns at once (the map is declared)
 *                     REC_NONE  the record is built; helper 25 sits behind a
 *                               branch never taken (globaltimer is never 0)
 *                     REC_REC   helper 25 is called
 *   map:   -DREC_VS value size (bytes), -DREC_MAX entries per ring
 *   record: -DREC_SZ bytes (16 by default):
 *          word 0 = tid | SM << 32 | warp slot << 40 | lane << 48 | kernel << 56
 *                   (tid = the trampoline's getGlobalThreadId, 3-D)
 *          word 1 = globaltimer
 *          word 2 = -DREC_CHK: the tid's sequence number (a 1502 counter,
 *                   created as 1512 on the Orin; atomic add with fetch)
 *          word 3 = -DREC_CHK: word 0 ^ word 1 ^ word 2 ^ REC_CHECK_K
 *          the rest zeros
 *   -DREC_CHK (untimed k1 runs only): per kernel k, words of chk (1503,
 *          created as 1513): k*8 + 0 probe runs (threads passing the rate),
 *          + 1 .. + 4 helper 25 returned 0 .. 3, + 5 any other value.
 * Kernel sets as pt_common.h (PT_SET_*). */
#include "../tools/pt_common.h"

#define REC_THREAD 1
#define REC_WARP 2
#define REC_LEADER 3
#define REC_DECL 1
#define REC_NONE 2
#define REC_REC 3
#ifndef REC_RATE
#define REC_RATE REC_THREAD
#endif
#ifndef REC_MODE
#error "REC_MODE"
#endif
#ifndef REC_VS
#define REC_VS 16
#endif
#ifndef REC_MAX
#define REC_MAX 16
#endif
#ifndef REC_SZ
#define REC_SZ 16
#endif
#if REC_SZ % 8 != 0 || REC_SZ < 16 || REC_SZ > 128
#error "REC_SZ: a multiple of 8, 16..128"
#endif
#define REC_CHECK_K 0x5a5a5a5a5a5a5a5aULL

static const u64 (*bpf_get_grid_dim)(u64 *x, u64 *y, u64 *z) = (void *)508;
static const u64 (*bpf_get_sm_id)(void) = (void *)509;
static const u64 (*bpf_get_warp_id)(void) = (void *)510;
static const u64 (*bpf_get_lane_id)(void) = (void *)511;

#ifndef REC_MAPTYPE
#define REC_MAPTYPE 1527
#endif
#ifndef REC_CHK_TYPE
#define REC_CHK_TYPE MT_GPU_ARRAY
#endif
struct rec_value {
	char b[REC_VS];
};
struct {
	__uint(type, REC_MAPTYPE);
	__uint(max_entries, REC_MAX);
	__type(key, u32);
	__type(value, struct rec_value);
} rb SEC(".maps");

#ifdef REC_CHK
struct { __uint(type, REC_CHK_TYPE); __uint(max_entries, 8 * NK); __type(key, u32); __type(value, u64); } chk SEC(".maps");
#ifndef REC_NOSEQ
struct { __uint(type, MT_PERTHREAD); __uint(max_entries, 1); __type(key, u32); __type(value, u64); } seqm SEC(".maps");
#endif
static __always_inline void count(u32 key)
{
	u64 *c = bpf_map_lookup_elem(&chk, &key);
	if (c)
		__sync_fetch_and_add(c, 1);
}
#endif

/* the trampoline's getGlobalThreadId: z*W*H + y*W + x */
static __always_inline u64 gtid(void)
{
	u64 bx, by, bz, dx, dy, dz, tx, ty, tz, gx, gy, gz;
	bpf_get_block_idx(&bx, &by, &bz);
	bpf_get_block_dim(&dx, &dy, &dz);
	bpf_get_thread_idx(&tx, &ty, &tz);
	bpf_get_grid_dim(&gx, &gy, &gz);
	u64 x = bx * dx + tx, y = by * dy + ty, z = bz * dz + tz;
	u64 w = gx * dx, h = gy * dy;
	return z * w * h + y * w + x;
}

static __always_inline int probe(u32 k)
{
#if REC_MODE == REC_DECL
	(void)k;
	return 0;
#else
	u64 lane = bpf_get_lane_id();
	u64 tid = gtid();
#if REC_RATE == REC_WARP
	if (lane != 0)
		return 0;
#elif REC_RATE == REC_LEADER
	if (tid != 0)
		return 0;
#endif
#ifdef REC_CHK
	count(k * 8 + 0);
#endif
	u64 rec[REC_SZ / 8] = {};
	rec[0] = (tid & 0xffffffffULL) | ((bpf_get_sm_id() & 0xff) << 32) |
		 ((bpf_get_warp_id() & 0xff) << 40) | ((lane & 0xff) << 48) |
		 ((u64)k << 56);
	rec[1] = bpf_get_globaltimer();
#ifdef REC_CHK
#if REC_SZ < 32
#error "REC_CHK needs REC_SZ >= 32"
#endif
	{
#ifdef REC_NOSEQ
		rec[2] = 0;
#else
		u32 zero = 0;
		u64 *s = bpf_map_lookup_elem(&seqm, &zero);
		rec[2] = s ? __sync_fetch_and_add(s, 1) : ~0ULL;
#endif
		rec[3] = rec[0] ^ rec[1] ^ rec[2] ^ REC_CHECK_K;
	}
#endif
	u64 ret = 0;
#if REC_MODE == REC_NONE
	if (rec[1] == 0)
#endif
		ret = bpf_perf_event_output(NULL, &rb, 0, rec, sizeof(rec));
#ifdef REC_CHK
	count(k * 8 + 1 + (ret <= 3 ? (u32)ret : 4));
#endif
	return (int)ret;
#endif
}

#ifdef REC_ENTRY
#define DEF(fn, kidx, kname) \
	SEC("kprobe/" kname) int cuda__in_##fn() { return probe(kidx); }
#else
#define DEF(fn, kidx, kname) \
	SEC("kretprobe/" kname) int cuda__out_##fn() { return probe(kidx); }
#endif
PT_PAIRS(DEF)
char LICENSE[] SEC("license") = "GPL";
