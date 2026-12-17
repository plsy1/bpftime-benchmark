/*
 * SPDX-FileCopyrightText: Copyright (c) 2019 NVIDIA CORPORATION & AFFILIATES.
 * All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * (full notice: LICENSE-NVBIT-TOOL.txt in this directory)
 *
 * mtx: NVBit's mem_trace with three storage modes (see inject_funcs.cu).
 * Changes from mem_trace: the modes; GM_KERNEL (exact mangled name) limits
 * instrumentation to that kernel; graph launches are not handled; the
 * receiving side of both orig and gm does the same work per record instead
 * of mem_trace's printf: a count and an order-independent checksum of the
 * record without warp_id (a hardware slot, not the same from run to run).
 * Environment: MTX_MODE empty|orig|gm (default orig); MTX_OUT (JSON, default
 * mtx.json); MTX_LOG; gm: MTX_MIN_ENTRIES, MTX_MAX_MB (the stream's size),
 * MTX_DRAIN_US (the reader's poll interval, default 10000).
 */
#include <atomic>
#include <map>
#include <mutex>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_set>

#include "nvbit_tool.h"
#include "nvbit.h"
#include "utils/channel.hpp"
#include "common.h"
#include "gm_host.hpp"

#define CHANNEL_SIZE (1l << 20)

enum class Mode { EMPTY, ORIG, GM };
static Mode mode = Mode::ORIG;
static std::string kernel_filter, out_path = "mtx.json";
static FILE *log_f = nullptr;
static uint64_t gm_min_entries = 0, gm_max_mb = 0, drain_us = 10000;
static bool gm_wait = false; // MTX_MODE gmw: wait-when-full mode
static uint64_t g_ctl = 0, wait_round_mb = 4, wait_ms = 1000;

static std::recursive_mutex mutex;
static std::map<std::string, int> opcode_to_id_map;
static uint64_t grid_launch_id = 0;
static std::unordered_set<CUfunction> instrumented, skipped;

// orig: mem_trace's channel
static ChannelDev *channel_dev = nullptr;
static ChannelHost channel_host;
static volatile int recv_state = 0; // 0 none, 1 working, 2 stop, 3 finished
static bool need_sync = false;
static CUmodule tool_module;
static CUfunction flush_channel_func;
#include "tool_func/flush_channel.c"

// gm: the record stream
static gpu_maps_c_stream *stream = nullptr;
static uint64_t g_base = 0, g_geom = 0, g_slot = 0, g_e = 0;
static std::atomic<bool> stop_reader{false};
static std::thread reader;
static bool reader_on = false;

// the receiving side's work, the same in orig and gm
static uint64_t records = 0, checksum = 0;
static uint64_t meta_sum = 0; // the same without the addresses (launch, CTA, opcode)
static uint64_t addr_xor_hi = 0; // a sum of each record's first address >> 32
static inline uint64_t mix(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
static inline void take_record(const mem_access_t *ma) {
    uint64_t h = mix(ma->grid_launch_id);
    h = mix(h ^ ((uint64_t)(uint32_t)ma->cta_id_x | (uint64_t)(uint32_t)ma->cta_id_y << 32));
    h = mix(h ^ ((uint64_t)(uint32_t)ma->cta_id_z | (uint64_t)(uint32_t)ma->opcode_id << 32));
    meta_sum += h;
    addr_xor_hi += ma->addrs[0] >> 32;
    for (int i = 0; i < 32; i++) h = mix(h ^ ma->addrs[i]);
    checksum += h;
    records++;
}

static void *recv_thread_fun(void *) {
    char *recv_buffer = (char *)malloc(CHANNEL_SIZE);
    while (recv_state == 1) {
        uint32_t n = channel_host.recv(recv_buffer, CHANNEL_SIZE);
        for (uint32_t off = 0; off < n; off += sizeof(mem_access_t))
            take_record((const mem_access_t *)&recv_buffer[off]);
    }
    free(recv_buffer);
    recv_state = 3;
    return NULL;
}

static int take_batch(void *, const gpu_maps_c_batch *b) {
    for (uint32_t i = 0; i < b->count; i++)
        take_record((const mem_access_t *)((const char *)b->data + i * g_slot + 8));
    return 0;
}
static void reader_fun() {
    gmh::own_enter();
    while (!stop_reader.load()) {
        gpu_maps_c_stream_poll(stream, take_batch, nullptr, 0);
        usleep(drain_us);
    }
    gmh::own_leave();
}

void nvbit_at_init() {
    setenv("CUDA_MANAGED_FORCE_DEVICE_ALLOC", "1", 1);
    if (const char *v = getenv("MTX_MODE"))
        mode = std::string(v) == "empty" ? Mode::EMPTY : (std::string(v) == "gm" || std::string(v) == "gmw") ? Mode::GM : Mode::ORIG;
    if (const char *v = getenv("MTX_MODE")) gm_wait = std::string(v) == "gmw";
    if (const char *v = getenv("MTX_ROUND_MB")) wait_round_mb = strtoull(v, nullptr, 0);
    if (const char *v = getenv("MTX_WAIT_MS")) wait_ms = strtoull(v, nullptr, 0);
    if (const char *v = getenv("GM_KERNEL")) kernel_filter = v;
    if (const char *v = getenv("MTX_OUT")) out_path = v;
    if (const char *v = getenv("MTX_LOG")) log_f = fopen(v, "w");
    if (const char *v = getenv("MTX_MIN_ENTRIES")) gm_min_entries = strtoull(v, nullptr, 0);
    if (const char *v = getenv("MTX_MAX_MB")) gm_max_mb = strtoull(v, nullptr, 0);
    if (const char *v = getenv("MTX_DRAIN_US")) drain_us = strtoull(v, nullptr, 0);
}

void nvbit_at_ctx_init(CUcontext ctx) {
    if (mode != Mode::ORIG) return;
    nvbit_load_tool_module(ctx, (const void *)flush_channel_bin, &tool_module);
    nvbit_find_function_by_name(ctx, tool_module, "flush_channel", &flush_channel_func);
}

void nvbit_tool_init(CUcontext ctx) {
    std::lock_guard<std::recursive_mutex> g(mutex);
    if (mode == Mode::ORIG && !channel_dev) {
        recv_state = 1;
        CUDA_SAFECALL(cudaMallocManaged(&channel_dev, sizeof(ChannelDev)));
        channel_host.init(0, CHANNEL_SIZE, channel_dev, recv_thread_fun, nullptr);
        nvbit_set_tool_thread(channel_host.get_thread_id());
    } else if (mode == Mode::GM && !stream) {
        gmh::own_enter();
        gmh::install(log_f);
        stream = gm_wait ? gpu_maps_c_stream_open_wait(sizeof(mem_access_t), gm_min_entries, gm_max_mb,
                                                       wait_round_mb << 20, wait_ms, &g_base, &g_geom, &g_ctl)
                         : gpu_maps_c_stream_open(sizeof(mem_access_t), gm_min_entries, gm_max_mb, &g_base, &g_geom);
        gmh::own_leave();
        if (!stream) {
            if (log_f) fprintf(log_f, "[mtx] stream did not open\n");
            return;
        }
        g_geom = gpu_maps_c_record_geom(g_geom, sizeof(mem_access_t));
        g_slot = gpu_maps_c_stream_slot_bytes(stream);
        g_e = gpu_maps_c_stream_entries(stream);
        if (log_f) { fprintf(log_f, "[mtx] stream E %lu slot %lu geom 0x%lx\n", g_e, g_slot, g_geom); fflush(log_f); }
        reader = std::thread(reader_fun);
        reader_on = true;
    }
}

static bool wanted(CUcontext ctx, CUfunction f) {
    if (instrumented.count(f)) return true;
    if (skipped.count(f)) return false;
    const char *name = nvbit_get_func_name(ctx, f, true);
    if ((!kernel_filter.empty() && (!name || kernel_filter != name)) || (mode == Mode::GM && !stream) ||
        (mode == Mode::ORIG && !channel_dev)) {
        skipped.insert(f);
        return false;
    }
    std::vector<CUfunction> related = nvbit_get_related_functions(ctx, f);
    related.push_back(f);
    uint64_t sites = 0;
    for (auto fn : related) {
        for (auto instr : nvbit_get_instrs(ctx, fn)) {
            if (instr->getMemorySpace() == InstrType::MemorySpace::NONE ||
                instr->getMemorySpace() == InstrType::MemorySpace::CONSTANT)
                continue;
            if (!opcode_to_id_map.count(instr->getOpcode())) {
                int id = opcode_to_id_map.size();
                opcode_to_id_map[instr->getOpcode()] = id;
            }
            int opcode_id = opcode_to_id_map[instr->getOpcode()];
            int mref_idx = 0;
            for (int i = 0; i < instr->getNumOperands(); i++) {
                if (instr->getOperand(i)->type != InstrType::OperandType::MREF) continue;
                nvbit_insert_call(instr, mode == Mode::EMPTY ? "mtx_empty" : mode == Mode::GM ? (gm_wait ? "mtx_gmw" : "mtx_gm") : "instrument_mem",
                                  IPOINT_BEFORE);
                nvbit_add_call_arg_guard_pred_val(instr);
                nvbit_add_call_arg_const_val32(instr, opcode_id);
                nvbit_add_call_arg_mref_addr64(instr, mref_idx);
                nvbit_add_call_arg_launch_val64(instr, 0);
                if (mode == Mode::GM) {
                    nvbit_add_call_arg_const_val64(instr, g_base);
                    nvbit_add_call_arg_const_val64(instr, g_geom);
                    if (gm_wait) nvbit_add_call_arg_const_val64(instr, g_ctl);
                } else {
                    nvbit_add_call_arg_const_val64(instr, (uint64_t)channel_dev);
                }
                mref_idx++;
                sites++;
            }
        }
    }
    instrumented.insert(f);
    if (log_f) { fprintf(log_f, "[mtx] instrumented %s: %lu sites\n", name, sites); fflush(log_f); }
    return true;
}

void nvbit_at_cuda_event(CUcontext ctx, int is_exit, nvbit_api_cuda_t cbid, const char *name,
                         void *params, CUresult *pStatus) {
    if (mode == Mode::GM && gmh::on_cuda_event(is_exit, cbid, pStatus)) return;
    if (is_exit || !(cbid == API_CUDA_cuLaunchKernel || cbid == API_CUDA_cuLaunchKernel_ptsz ||
                     cbid == API_CUDA_cuLaunchKernelEx || cbid == API_CUDA_cuLaunchKernelEx_ptsz))
        return;
    CUfunction func = (cbid == API_CUDA_cuLaunchKernelEx || cbid == API_CUDA_cuLaunchKernelEx_ptsz)
                          ? ((cuLaunchKernelEx_params *)params)->f
                          : ((cuLaunchKernel_params *)params)->f;
    std::lock_guard<std::recursive_mutex> g(mutex);
    const bool on = wanted(ctx, func);
    if (on) {
        nvbit_set_at_launch(ctx, func, grid_launch_id);
        grid_launch_id++;
        need_sync = true;
        if (mode == Mode::GM) gmh::note_launch();
    }
    nvbit_enable_instrumented(ctx, func, on);
}

static void finish(CUcontext ctx, bool ctx_alive) {
    static bool done = false;
    {
        std::lock_guard<std::recursive_mutex> g(mutex);
        if (done) return;
        done = true;
    }
    uint64_t drops = 0, attempts = 0, ex = 0, of_written = 0, of_waits = 0, of_gone = 0;
    if (mode == Mode::ORIG && channel_dev) {
        if (need_sync && ctx_alive) { // mem_trace's last flush
            void *args[] = {&channel_dev};
            nvbit_launch_kernel(ctx, flush_channel_func, 1, 1, 1, 1, 1, 1, 0, nullptr, args, nullptr);
            CUDA_SAFECALL(cudaDeviceSynchronize());
        }
        if (recv_state == 1) {
            recv_state = 2;
            while (recv_state != 3) {
            }
        }
        channel_host.destroy(false); // joins the receive thread, as mem_trace
    } else if (mode == Mode::GM && stream) {
        gmh::finish();
        if (reader_on) {
            stop_reader.store(true);
            reader.join();
        }
        gpu_maps_c_stream_poll(stream, take_batch, nullptr, 0);
        drops = gpu_maps_c_stream_status(stream, GPU_MAPS_C_DROPS);
        attempts = gpu_maps_c_stream_status(stream, 4);
        if (gm_wait) {
            attempts += gpu_maps_c_stream_status(stream, GPU_MAPS_C_WAIT_STATUS + 0);
            of_written = gpu_maps_c_stream_status(stream, GPU_MAPS_C_WAIT_STATUS + 2);
            of_waits = gpu_maps_c_stream_status(stream, GPU_MAPS_C_WAIT_STATUS + 4);
            of_gone = gpu_maps_c_stream_status(stream, GPU_MAPS_C_WAIT_STATUS + 12);
        }
        ex = gpu_maps_c_stream_status(stream, 24);
    }
    FILE *o = fopen(out_path.c_str(), "w");
    if (!o) return;
    fprintf(o, "{\"mode\": \"%s\", \"launches\": %lu, \"records\": %lu, \"checksum\": \"%016lx\", \"attempts\": %lu, \"drops\": %lu, \"E\": %lu, \"exit_delivery\": %lu, \"app_syncs\": %lu, \"meta\": \"%016lx\", \"addr_hi\": %lu, \"overflow_written\": %lu, \"overflow_waits\": %lu, \"gone\": %lu}\n",
            mode == Mode::EMPTY ? "empty" : mode == Mode::GM ? (gm_wait ? "gmw" : "gm") : "orig", grid_launch_id, records, checksum,
            attempts, drops, g_e, ex, gmh::app_syncs.load(), meta_sum, addr_xor_hi, of_written, of_waits, of_gone);
    if (gm_wait && stream) {
        fprintf(o, "{\"overflow_status\": [");
        for (uint32_t w = 0; w < 16; w++)
            fprintf(o, "%s%lu", w ? ", " : "", gpu_maps_c_stream_status(stream, GPU_MAPS_C_WAIT_STATUS + w));
        fprintf(o, "], \"status\": [");
        for (uint32_t w = 0; w < 29; w++)
            fprintf(o, "%s%lu", w ? ", " : "", gpu_maps_c_stream_status(stream, w));
        fprintf(o, "]}\n");
    }
    fclose(o);
}

void nvbit_at_ctx_term(CUcontext ctx) { finish(ctx, true); }
void nvbit_at_term() { finish(nullptr, false); }
