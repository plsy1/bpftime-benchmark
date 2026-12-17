/*
 * SPDX-FileCopyrightText: Copyright (c) 2019 NVIDIA CORPORATION & AFFILIATES.
 * All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * (full notice: LICENSE-NVBIT-TOOL.txt in this directory)
 *
 * bsx: Neutrino's block_sched on NVBit (entry and exit instrumentation only), on
 * mem_trace's host code (channel, receive thread, flush kernel). BSX_MODE:
 *   empty  both calls return at once (NVBit's own cost)
 *   ns     start/elapsed work, no storage
 *   orig   NVBit's channel (mem_trace's, mapped pinned host memory, lossless)
 *   gm     a gpu-maps record stream
 * GM_KERNEL: the exact mangled kernel name; BSX_OUT (json), BSX_LOG; gm: BSX_MIN_ENTRIES,
 * BSX_MAX_MB, BSX_DRAIN_US.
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
#define START_WORDS (256 * 64 * 2)

enum class Mode { EMPTY, NS, ORIG, GM };
static bool gm_wait = false; // BSX_MODE gmw: wait-when-full mode
static uint64_t g_ctl = 0, wait_round_mb = 4, wait_ms = 1000;
static Mode mode = Mode::ORIG;
static std::string kernel_filter, out_path = "bsx.json";
static FILE *log_f = nullptr;
static uint64_t gm_min_entries = 0, gm_max_mb = 0, drain_us = 10000;

static std::recursive_mutex mutex;
static uint64_t launches = 0;
static std::unordered_set<CUfunction> instrumented, skipped;
static CUdeviceptr starts = 0;

static ChannelDev *channel_dev = nullptr;
static ChannelHost channel_host;
static volatile int recv_state = 0;
static bool need_sync = false;
static CUmodule tool_module;
static CUfunction flush_channel_func;
#include "tool_func/flush_channel.c"

static gpu_maps_c_stream *stream = nullptr;
static uint64_t g_base = 0, g_geom = 0, g_slot = 0, g_e = 0;
static std::atomic<bool> stop_reader{false};
static std::thread reader;
static bool reader_on = false;

// the receiving side's work, the same in orig and gm
static uint64_t records = 0, elapsed_sum = 0, sm_hist[256];
static inline void take_record(const bsx_rec_t *r) {
    elapsed_sum += r->elapsed;
    sm_hist[r->smid & 255]++;
    records++;
}
static void *recv_thread_fun(void *) {
    char *buf = (char *)malloc(CHANNEL_SIZE);
    while (recv_state == 1) {
        uint32_t n = channel_host.recv(buf, CHANNEL_SIZE);
        for (uint32_t off = 0; off < n; off += sizeof(bsx_rec_t)) take_record((const bsx_rec_t *)&buf[off]);
    }
    free(buf);
    recv_state = 3;
    return NULL;
}
static int take_batch(void *, const gpu_maps_c_batch *b) {
    for (uint32_t i = 0; i < b->count; i++) take_record((const bsx_rec_t *)((const char *)b->data + i * g_slot + 8));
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
    if (const char *v = getenv("BSX_MODE")) {
        std::string m = v;
        mode = m == "empty" ? Mode::EMPTY : m == "ns" ? Mode::NS : (m == "gm" || m == "gmw") ? Mode::GM : Mode::ORIG;
        gm_wait = m == "gmw";
    }
    if (const char *v = getenv("GM_KERNEL")) kernel_filter = v;
    if (const char *v = getenv("BSX_OUT")) out_path = v;
    if (const char *v = getenv("BSX_LOG")) log_f = fopen(v, "w");
    if (const char *v = getenv("BSX_MIN_ENTRIES")) gm_min_entries = strtoull(v, nullptr, 0);
    if (const char *v = getenv("BSX_MAX_MB")) gm_max_mb = strtoull(v, nullptr, 0);
    if (const char *v = getenv("BSX_DRAIN_US")) drain_us = strtoull(v, nullptr, 0);
    if (const char *v = getenv("BSX_ROUND_MB")) wait_round_mb = strtoull(v, nullptr, 0);
    if (const char *v = getenv("BSX_WAIT_MS")) wait_ms = strtoull(v, nullptr, 0);
}

void nvbit_at_ctx_init(CUcontext ctx) {
    if (mode != Mode::ORIG) return;
    nvbit_load_tool_module(ctx, (const void *)flush_channel_bin, &tool_module);
    nvbit_find_function_by_name(ctx, tool_module, "flush_channel", &flush_channel_func);
}

void nvbit_tool_init(CUcontext ctx) {
    std::lock_guard<std::recursive_mutex> g(mutex);
    if (!starts) {
        gmh::own_enter();
        if (cuMemAlloc_v2(&starts, START_WORDS * 8) != CUDA_SUCCESS) starts = 0;
        else cuMemsetD8_v2(starts, 0, START_WORDS * 8);
        gmh::own_leave();
    }
    if (mode == Mode::ORIG && !channel_dev) {
        recv_state = 1;
        CUDA_SAFECALL(cudaMallocManaged(&channel_dev, sizeof(ChannelDev)));
        channel_host.init(0, CHANNEL_SIZE, channel_dev, recv_thread_fun, nullptr);
        nvbit_set_tool_thread(channel_host.get_thread_id());
    } else if (mode == Mode::GM && !stream) {
        gmh::own_enter();
        gmh::install(log_f);
        stream = gm_wait ? gpu_maps_c_stream_open_wait(sizeof(bsx_rec_t), gm_min_entries, gm_max_mb, wait_round_mb << 20,
                                                       wait_ms, &g_base, &g_geom, &g_ctl)
                         : gpu_maps_c_stream_open(sizeof(bsx_rec_t), gm_min_entries, gm_max_mb, &g_base, &g_geom);
        gmh::own_leave();
        if (!stream) {
            if (log_f) fprintf(log_f, "[bsx] stream did not open\n");
            return;
        }
        g_geom = gpu_maps_c_record_geom(g_geom, sizeof(bsx_rec_t));
        g_slot = gpu_maps_c_stream_slot_bytes(stream);
        g_e = gpu_maps_c_stream_entries(stream);
        if (log_f) { fprintf(log_f, "[bsx] stream E %lu slot %lu\n", g_e, g_slot); fflush(log_f); }
        reader = std::thread(reader_fun);
        reader_on = true;
    }
}

static bool wanted(CUcontext ctx, CUfunction f) {
    if (instrumented.count(f)) return true;
    if (skipped.count(f)) return false;
    const char *name = nvbit_get_func_name(ctx, f, true);
    if ((!kernel_filter.empty() && (!name || kernel_filter != name)) || !starts || (mode == Mode::GM && !stream) ||
        (mode == Mode::ORIG && !channel_dev)) {
        skipped.insert(f);
        return false;
    }
    const auto &instrs = nvbit_get_instrs(ctx, f);
    if (instrs.empty()) {
        skipped.insert(f);
        return false;
    }
    const char *exit_fn = mode == Mode::EMPTY ? "bsx_exit_empty" : mode == Mode::NS ? "bsx_exit_ns"
                          : mode == Mode::GM ? (gm_wait ? "bsx_exit_gmw" : "bsx_exit_gm") : "bsx_exit_ch";
    static const char *exit_over = getenv("BSX_EXIT_FN"); // diagnostic: another exit function
    if (exit_over && *exit_over) exit_fn = exit_over;
    nvbit_insert_call(instrs[0], mode == Mode::EMPTY ? "bsx_entry_empty" : "bsx_entry", IPOINT_BEFORE);
    nvbit_add_call_arg_const_val64(instrs[0], (uint64_t)starts);
    uint64_t exits = 0;
    for (auto instr : instrs) {
        if (std::string(instr->getOpcodeShort()) != "EXIT") continue;
        nvbit_insert_call(instr, exit_fn, IPOINT_BEFORE);
        nvbit_add_call_arg_guard_pred_val(instr);
        nvbit_add_call_arg_const_val64(instr, (uint64_t)starts);
        nvbit_add_call_arg_const_val64(instr, mode == Mode::GM ? g_base : (uint64_t)channel_dev);
        nvbit_add_call_arg_const_val64(instr, mode == Mode::GM ? g_geom : 0);
        if (mode == Mode::GM && gm_wait && !(exit_over && *exit_over)) nvbit_add_call_arg_const_val64(instr, g_ctl);
        exits++;
    }
    instrumented.insert(f);
    if (log_f) { fprintf(log_f, "[bsx] instrumented %s: %lu exits\n", name, exits); fflush(log_f); }
    return true;
}

void nvbit_at_cuda_event(CUcontext ctx, int is_exit, nvbit_api_cuda_t cbid, const char *name, void *params,
                         CUresult *pStatus) {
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
        launches++;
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
    uint64_t drops = 0, attempts = 0, of_written = 0, of_waits = 0, of_gone = 0;
    if (mode == Mode::ORIG && channel_dev) {
        if (need_sync && ctx_alive) {
            void *args[] = {&channel_dev};
            nvbit_launch_kernel(ctx, flush_channel_func, 1, 1, 1, 1, 1, 1, 0, nullptr, args, nullptr);
            CUDA_SAFECALL(cudaDeviceSynchronize());
        }
        if (recv_state == 1) {
            recv_state = 2;
            while (recv_state != 3) {
            }
        }
        channel_host.destroy(false);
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
    }
    uint64_t sms = 0;
    for (int i = 0; i < 256; i++) sms += sm_hist[i] != 0;
    FILE *o = fopen(out_path.c_str(), "w");
    if (!o) return;
    fprintf(o, "{\"mode\": \"%s\", \"launches\": %lu, \"records\": %lu, \"attempts\": %lu, \"drops\": %lu, \"E\": %lu, \"sms\": %lu, \"elapsed_avg\": %.1f, \"app_syncs\": %lu, \"overflow_written\": %lu, \"overflow_waits\": %lu, \"gone\": %lu}\n",
            mode == Mode::EMPTY ? "empty" : mode == Mode::NS ? "ns" : mode == Mode::GM ? (gm_wait ? "gmw" : "gm") : "orig", launches, records,
            attempts, drops, g_e, sms, records ? (double)elapsed_sum / records : 0.0, gmh::app_syncs.load(), of_written, of_waits, of_gone);
    fclose(o);
}

void nvbit_at_ctx_term(CUcontext ctx) { finish(ctx, true); }
void nvbit_at_term() { finish(nullptr, false); }
