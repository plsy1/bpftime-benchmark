/*
 * SPDX-FileCopyrightText: Copyright (c) 2019 NVIDIA CORPORATION & AFFILIATES.
 * All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * (full notice: LICENSE-NVBIT-TOOL.txt in this directory)
 *
 * icx: NVBit's instr_count with three storage modes (see inject_funcs.cu).
 * Environment: ICX_MODE empty|orig|gm (default orig); GM_KERNEL the exact
 * mangled kernel to instrument (empty: every kernel); INSTR_BEGIN,
 * INSTR_END, COUNT_WARP_LEVEL, EXCLUDE_PRED_OFF as instr_count; ICX_OUT the
 * JSON result (default icx.json); ICX_LOG orig's per-launch lines and the
 * layer's diagnostics.
 */
#include <mutex>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <unordered_set>

#include "nvbit_tool.h"
#include "nvbit.h"
#include "utils/utils.h"
#include "gm_host.hpp"

enum class Mode { EMPTY, ORIG, GM };
static bool orig_dev = false; // ICX_MODE orig-dev: the counter in device memory (addendum 1)
static uint64_t *dev_counter = nullptr;
static Mode mode = Mode::ORIG;
static std::string kernel_filter, out_path = "icx.json";
static FILE *log_f = nullptr;

uint32_t kernel_id = 0;
uint64_t tot_app_instrs = 0;
__managed__ uint64_t counter = 0;
uint32_t instr_begin_interval = 0;
uint32_t instr_end_interval = UINT32_MAX;
int count_warp_level = 1;
int exclude_pred_off = 0;
std::recursive_mutex mutex;

static gpu_maps_c_array *gm_arr = nullptr;
static uint64_t gm_base = 0, gm_shards = 0;
static uint64_t launches = 0;

static void finish();
void nvbit_at_init() {
    // a process that exits without destroying its context (llama-finetune) gets no
    // nvbit_at_term: write the result at exit too (finish runs once)
    atexit([] { finish(); });
    setenv("CUDA_MANAGED_FORCE_DEVICE_ALLOC", "1", 1);
    GET_VAR_INT(instr_begin_interval, "INSTR_BEGIN", 0, "first instruction index");
    GET_VAR_INT(instr_end_interval, "INSTR_END", UINT32_MAX, "end instruction index");
    GET_VAR_INT(count_warp_level, "COUNT_WARP_LEVEL", 1, "warp or thread level");
    GET_VAR_INT(exclude_pred_off, "EXCLUDE_PRED_OFF", 0, "exclude predicated-off");
    if (const char *v = getenv("ICX_MODE"))
        mode = std::string(v) == "empty" ? Mode::EMPTY : std::string(v) == "gm" ? Mode::GM : Mode::ORIG;
    if (const char *v = getenv("ICX_MODE")) orig_dev = std::string(v) == "orig-dev";
    if (const char *v = getenv("GM_KERNEL")) kernel_filter = v;
    if (const char *v = getenv("ICX_OUT")) out_path = v;
    if (const char *v = getenv("ICX_LOG")) log_f = fopen(v, "w");
}

void nvbit_tool_init(CUcontext ctx) {
    if (orig_dev && !dev_counter) {
        CUDA_SAFECALL(cudaMalloc(&dev_counter, sizeof(uint64_t)));
    }
    if (mode != Mode::GM || gm_arr) return;
    gmh::own_enter();
    gmh::install(log_f);
    gm_arr = gpu_maps_c_array_open(8, 1, 1, 0, &gm_base, &gm_shards);
    gmh::own_leave();
    if (log_f) { fprintf(log_f, "[icx] sum array base 0x%lx shards %lu\n", gm_base, gm_shards); fflush(log_f); }
}

static std::unordered_set<CUfunction> instrumented, skipped;

static bool wanted(CUcontext ctx, CUfunction f) {
    if (instrumented.count(f)) return true;
    if (skipped.count(f)) return false;
    const char *name = nvbit_get_func_name(ctx, f, true);
    if ((!kernel_filter.empty() && (!name || kernel_filter != name)) || (mode == Mode::GM && !gm_arr)) {
        skipped.insert(f);
        return false;
    }
    // the kernel and the device functions it calls, as instr_count
    std::vector<CUfunction> related = nvbit_get_related_functions(ctx, f);
    related.push_back(f);
    for (auto fn : related) {
        const std::vector<Instr *> &instrs = nvbit_get_instrs(ctx, fn);
        for (auto i : instrs) {
            if (i->getIdx() < instr_begin_interval || i->getIdx() >= instr_end_interval) continue;
            nvbit_insert_call(i, mode == Mode::EMPTY ? "icx_empty" : mode == Mode::GM ? "icx_gm" : "count_instrs",
                              IPOINT_BEFORE);
            if (exclude_pred_off) nvbit_add_call_arg_guard_pred_val(i);
            else nvbit_add_call_arg_const_val32(i, 1);
            nvbit_add_call_arg_const_val32(i, count_warp_level);
            if (mode == Mode::GM) {
                nvbit_add_call_arg_const_val64(i, gm_base);
                nvbit_add_call_arg_const_val64(i, gm_shards);
            } else {
                nvbit_add_call_arg_const_val64(i, orig_dev ? (uint64_t)dev_counter : (uint64_t)&counter);
            }
        }
    }
    instrumented.insert(f);
    if (log_f) { fprintf(log_f, "[icx] instrumented %s\n", name); fflush(log_f); }
    return true;
}

static thread_local bool locked = false;
void nvbit_at_cuda_event(CUcontext ctx, int is_exit, nvbit_api_cuda_t cbid, const char *name,
                         void *params, CUresult *pStatus) {
    if (mode == Mode::GM && gmh::on_cuda_event(is_exit, cbid, pStatus)) return;
    if (!(cbid == API_CUDA_cuLaunchKernel || cbid == API_CUDA_cuLaunchKernel_ptsz ||
          cbid == API_CUDA_cuLaunchKernelEx || cbid == API_CUDA_cuLaunchKernelEx_ptsz))
        return;
    CUfunction func = (cbid == API_CUDA_cuLaunchKernelEx || cbid == API_CUDA_cuLaunchKernelEx_ptsz)
                          ? ((cuLaunchKernelEx_params *)params)->f
                          : ((cuLaunchKernel_params *)params)->f;
    if (!is_exit) {
        mutex.lock();
        const bool on = wanted(ctx, func);
        nvbit_enable_instrumented(ctx, func, on);
        if (!on) { mutex.unlock(); return; }
        launches++;
        if (mode == Mode::GM) gmh::note_launch();
        if (mode == Mode::ORIG) {
            // instr_count resets its managed counter with the GPU idle (it
            // synchronizes after every launch); with GM_KERNEL the launches in
            // between are not synchronized, and this board has no concurrent
            // managed access: wait for them before the host's reset
            CUDA_SAFECALL(cudaDeviceSynchronize());
            if (orig_dev) {
                CUDA_SAFECALL(cudaMemset(dev_counter, 0, sizeof(uint64_t)));
            } else {
                counter = 0;
            }
            locked = true;
            return; // held to the exit, as instr_count
        }
        mutex.unlock();
    } else if (locked) {
        // instr_count's storage: wait for the kernel, read and print its count
        CUDA_SAFECALL(cudaDeviceSynchronize());
        if (orig_dev) {
            uint64_t c = 0;
            CUDA_SAFECALL(cudaMemcpy(&c, dev_counter, sizeof(c), cudaMemcpyDeviceToHost));
            counter = c;
        }
        tot_app_instrs += counter;
        if (log_f)
            fprintf(log_f, "kernel %d - %s - kernel instructions %ld, total instructions %ld\n",
                    kernel_id, nvbit_get_func_name(ctx, func, true), counter, tot_app_instrs);
        kernel_id++;
        locked = false;
        mutex.unlock();
    }
}

static void finish() {
    if (mode == Mode::GM && !gmh::finish()) return;
    static bool done = false;
    if (done) return;
    done = true;
    uint64_t total = tot_app_instrs, del = 0, ex = 0;
    if (mode == Mode::GM && gm_arr) {
        total = gpu_maps_c_array_values(gm_arr)[0];
        del = gpu_maps_c_array_status(gm_arr, 0);
        ex = gpu_maps_c_array_status(gm_arr, 1);
    }
    FILE *o = fopen(out_path.c_str(), "w");
    if (!o) return;
    fprintf(o, "{\"mode\": \"%s\", \"launches\": %lu, \"instructions\": %lu, \"deliveries\": %lu, \"exit_delivery\": %lu, \"app_syncs\": %lu}\n",
            mode == Mode::EMPTY ? "empty" : mode == Mode::GM ? "gm" : orig_dev ? "orig-dev" : "orig", launches, total, del, ex,
            gmh::app_syncs.load());
    fclose(o);
    if (log_f) fflush(log_f);
}

void nvbit_at_ctx_term(CUcontext ctx) { finish(); }
void nvbit_at_term() { finish(); }
