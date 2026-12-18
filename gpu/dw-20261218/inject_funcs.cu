/* bsx inject functions: Neutrino's block_sched on NVBit. A warp's start clock at the
 * kernel's first instruction, then at each EXIT one record per warp (start, elapsed,
 * SM). The start is kept in a per-hardware-warp-slot word (SM x 64 + warp slot), the
 * same in every mode; only the record's storage differs:
 *   bsx_*_empty  return at once (NVBit's own cost)
 *   bsx_exit_ch  NVBit's channel (mem_trace's, mapped pinned host memory, lossless)
 *   bsx_exit_gm  a gpu-maps record stream
 *   bsx_exit_gmw the same in wait-when-full mode
 *   bsx_exit_ns  no storage (the start/elapsed work only)
 * Uses NVBit's channel and utils (BSD-3-Clause, NVIDIA; LICENSE-NVBIT-TOOL.txt). */
#include <stdint.h>
#include "utils/utils.h"
#include "utils/channel.hpp"
#include "common.h"
#include "gpu_maps.cuh"

static __device__ __forceinline__ uint32_t bsx_smid() {
    uint32_t r;
    asm volatile("mov.u32 %0, %%smid;" : "=r"(r));
    return r;
}
// two words per hardware warp slot: the start clock, then (lanes at entry << 32 | lanes exited)
static __device__ __forceinline__ uint64_t *slot(uint64_t starts) {
    return (uint64_t *)starts + 2 * (bsx_smid() * 64 + (get_warpid() & 63));
}
static __device__ __forceinline__ bool leader() {
    const int mask = __ballot_sync(__activemask(), 1);
    return get_laneid() == __ffs(mask) - 1;
}

extern "C" __device__ __noinline__ void bsx_entry(uint64_t starts) {
    const int mask = __ballot_sync(__activemask(), 1);
    if (get_laneid() != __ffs(mask) - 1) return;
    uint64_t *w = slot(starts);
    w[0] = clock64();
    w[1] = (uint64_t)__popc(mask) << 32;
}
extern "C" __device__ __noinline__ void bsx_entry_empty(uint64_t starts) {}

// one record per warp: lanes may leave through different EXITs; the leader of the
// group whose lanes complete the warp's count writes it (the warp's last exit)
static __device__ __forceinline__ bool make(uint64_t starts, bsx_rec_t *r) {
    const int mask = __ballot_sync(__activemask(), 1);
    if (get_laneid() != __ffs(mask) - 1) return false;
    const uint64_t now = clock64();
    uint64_t *w = slot(starts);
    const uint64_t old = atomicAdd((unsigned long long *)&w[1], (unsigned long long)__popc(mask));
    if ((old & 0xffffffffull) + __popc(mask) != (old >> 32)) return false;
    r->start = w[0];
    r->elapsed = (uint32_t)(now - r->start);
    r->smid = bsx_smid();
    return true;
}

extern "C" __device__ __noinline__ void bsx_exit_empty(int pred, uint64_t starts, uint64_t a, uint64_t b) {}

extern "C" __device__ __noinline__ void bsx_exit_ns(int pred, uint64_t starts, uint64_t a, uint64_t b) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) asm volatile("" ::"l"(r.start), "r"(r.elapsed), "r"(r.smid));
}

extern "C" __device__ __noinline__ void bsx_exit_ch(int pred, uint64_t starts, uint64_t pchannel_dev, uint64_t b) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) ((ChannelDev *)pchannel_dev)->push(&r, sizeof(r));
}

extern "C" __device__ __noinline__ void bsx_exit_gm(int pred, uint64_t starts, uint64_t base, uint64_t geom) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) {
        const uint64_t w[2] = { r.start, (uint64_t)r.elapsed | ((uint64_t)r.smid << 32) };
        gpu_maps_dev::record_output_words(base, geom, w);
    }
}
/* the pointer form, for comparison (struct read as words: kept in local memory) */
extern "C" __device__ __noinline__ void bsx_exit_gmp(int pred, uint64_t starts, uint64_t base, uint64_t geom) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) gpu_maps_dev::record_output(base, geom, &r);
}

extern "C" __device__ __noinline__ void bsx_exit_gmw(int pred, uint64_t starts, uint64_t base, uint64_t geom, uint64_t ctl) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) gpu_maps_dev::record_output_wait(base, geom, ctl, &r);
}

/* diagnostic: record_output's inline closed/full check only, no write */
extern "C" __device__ __noinline__ void bsx_exit_gmc(int pred, uint64_t starts, uint64_t base, uint64_t geom) {
    if (!pred) return;
    bsx_rec_t r;
    if (!make(starts, &r)) return;
    using namespace bpftime_recstream;
    const uint64_t g = recstream_impl::to_global(base);
    const uint64_t w = recstream_impl::ld_relaxed(g + WORD_OFF);
    asm volatile("" ::"l"(w), "l"(r.start), "r"(r.elapsed), "r"(r.smid));
}

/* diagnostic only (not a correct protocol): the emit's steps with weaker orders.
 * ORD bit 0: W2 relaxed instead of acq_rel; bit 1: W4 relaxed instead of release */
template <int ORD>
static __device__ __forceinline__ void emit_ord(uint64_t base, uint64_t geom, const bsx_rec_t *rec) {
    using namespace bpftime_recstream;
    const uint64_t g = recstream_impl::to_global(base);
    const uint64_t cap = geom_cap(geom);
    const uint64_t wa = g + WORD_OFF;
    uint64_t o;
    if (ORD & 1) asm volatile("atom.relaxed.gpu.global.add.u64 %0, [%1], %2;" : "=l"(o) : "l"(wa), "l"((uint64_t)W_ADD) : "memory");
    else asm volatile("atom.acq_rel.gpu.global.add.u64 %0, [%1], %2;" : "=l"(o) : "l"(wa), "l"((uint64_t)W_ADD) : "memory");
    if (is_closed(o)) return;
    const uint64_t i = count_of(o);
    if (i >= cap) return;
    const uint64_t words = geom_rec_words(geom);
    const uint64_t slot = g + slot_offset(cap, geom_s_words(geom) * 8, (uint32_t)buf_of(o), i);
    const uint64_t *src = (const uint64_t *)rec;
    for (uint64_t k = 0; k < words; k++) ((uint64_t *)(slot + 8))[k] = src[k];
    const uint64_t c = make_commit(lap_of(o), words, i);
    if (ORD & 2) asm volatile("st.relaxed.gpu.global.b64 [%0], %1;" ::"l"(slot), "l"(c) : "memory");
    else asm volatile("st.release.gpu.global.b64 [%0], %1;" ::"l"(slot), "l"(c) : "memory");
}
#define BSX_ORD(N) \
extern "C" __device__ __noinline__ void bsx_exit_o##N(int pred, uint64_t starts, uint64_t base, uint64_t geom) { \
    if (!pred) return; bsx_rec_t r; if (make(starts, &r)) emit_ord<N>(base, geom, &r); }
BSX_ORD(0)
BSX_ORD(1)
BSX_ORD(2)
BSX_ORD(3)

/* RULES-nw.md: the whole write inline, the record's two words in registers; the same protocol
 * as recstream.cu's emit (W1 hint, W2 acq_rel reservation, W3 weak stores, W4 release commit),
 * every attempt counted once (F1/F2 at the hint, otherwise by the word). HINT 0: no W1. */
template <int HINT>
static __device__ __forceinline__ void emit_regs(uint64_t base, uint64_t geom, uint64_t w0, uint64_t w1) {
    using namespace bpftime_recstream;
    using namespace recstream_impl;
    const uint64_t g = to_global(base);
    const uint64_t cap = geom_cap(geom);
    const uint64_t wa = g + WORD_OFF;
    if (HINT) {
        const uint64_t v = ld_relaxed(wa);
        if (is_closed(v)) { count_row(g, CTR_CLOSED); return; }
        if (count_of(v) >= cap) { count_row(g, CTR_FULL); return; }
    }
    const uint64_t o = atom_add_acq_rel(wa, W_ADD);
    if (is_closed(o)) return;
    const uint64_t i = count_of(o);
    if (i >= cap) return;
    const uint64_t slot = g + slot_offset(cap, geom_s_words(geom) * 8, (uint32_t)buf_of(o), i);
    st_weak(slot + 8, w0);
    st_weak(slot + 16, w1);
    st_release(slot, make_commit(lap_of(o), 2, i));
}
extern "C" __device__ __noinline__ void bsx_exit_gmr(int pred, uint64_t starts, uint64_t base, uint64_t geom) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) emit_regs<1>(base, geom, r.start, (uint64_t)r.elapsed | ((uint64_t)r.smid << 32));
}
extern "C" __device__ __noinline__ void bsx_exit_gmr0(int pred, uint64_t starts, uint64_t base, uint64_t geom) {
    if (!pred) return;
    bsx_rec_t r;
    if (make(starts, &r)) emit_regs<0>(base, geom, r.start, (uint64_t)r.elapsed | ((uint64_t)r.smid << 32));
}
