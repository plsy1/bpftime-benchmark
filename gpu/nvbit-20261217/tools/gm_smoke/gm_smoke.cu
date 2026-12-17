// gm_smoke: hosts a gpu-maps record stream on NVBit (smoke test).
// One record per warp at every instrumented kernel's first instruction
// (gm_smoke_entry); a reader thread polls the stream; at context end the
// layer's exit delivery runs, the reader's last poll follows and the counts
// go to $GM_OUT (JSON). Environment:
//   GM_OUT        result file (default gm_smoke.json)
//   GM_LOG        the layer's diagnostics (default: none)
//   GM_KERNEL     instrument only kernels whose name contains this text
//   GM_MIN_ENTRIES, GM_MAX_MB   the stream's size (0: the layer's defaults)
//   GM_DRAIN_US   the reader's poll interval (default 10000)
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>



#include "nvbit_tool.h"
#include "nvbit.h"

#include "gpu_maps_host.h"
#include "gpu_maps_c.h"

static const uint64_t REC_BYTES = 32;

static std::recursive_mutex mu; // the layer calls the host (at_exit) inside gpu_maps_c_stream_open, under mu
static FILE *log_f = nullptr;
static std::string kernel_filter, out_path = "gm_smoke.json";
static uint64_t drain_us = 10000, min_entries = 0, max_mb = 0;

static gpu_maps_c_stream *stream = nullptr;
static uint64_t g_base = 0, g_geom = 0, g_slot = 0, g_e = 0;
static std::atomic<uint64_t> app_syncs{0}, launches_after_sync{0};
static std::atomic<void (*)(void)> sync_listener{nullptr};
static void (*exit_fn)(void) = nullptr;
static bool exit_done = false;

static std::atomic<bool> stop_reader{false};
static std::thread reader;
static bool reader_on = false;

static uint64_t launch_id = 0;
static uint64_t instrumented_launches = 0;
static std::unordered_set<CUfunction> instrumented, skipped;
static std::unordered_map<uint64_t, uint64_t> per_launch; // reader only
static uint64_t records = 0, bad_records = 0, max_lid = 0;

// The layer's own CUDA calls: NVBit gives no callback for a tool thread.
static thread_local int own_depth = 0;
static uint64_t my_tid() { return std::hash<std::thread::id>{}(std::this_thread::get_id()); }
static void own_enter() { if (own_depth++ == 0) nvbit_set_tool_thread(my_tid()); }
static void own_leave() { if (--own_depth == 0) nvbit_unset_tool_thread(my_tid()); }

// ---------------------------------------------------------------- host
static void h_log(void *, int level, const char *file, int line, const char *text) {
    if (!log_f) return;
    fprintf(log_f, "[gpu_maps %d] %s:%d %s\n", level, file, line, text);
    fflush(log_f);
}
static int h_own_launch(void *, void *f, unsigned gx, unsigned gy, unsigned gz, unsigned bx,
                        unsigned by, unsigned bz, unsigned shared, void *s, void **params,
                        void **extra) {
    own_enter();
    CUresult r = cuLaunchKernel((CUfunction)f, gx, gy, gz, bx, by, bz, shared, (CUstream)s,
                                params, extra);
    own_leave();
    return (int)r;
}
static void h_own_sync_begin(void *) { own_enter(); }
static void h_own_sync_end(void *) { own_leave(); }
static uint64_t h_app_sync_count(void *) { return app_syncs.load(); }
static void h_set_listener(void *, void (*fn)(void)) { sync_listener.store(fn); }
static void h_at_exit(void *, void (*fn)(void)) {
    std::lock_guard<std::recursive_mutex> g(mu);
    exit_fn = fn;
}
static uint64_t h_launches_since(void *) { return launches_after_sync.load(); }

static gpu_maps_host host_if = {
    nullptr,          h_log,           nullptr, h_own_launch, h_own_sync_begin, h_own_sync_end,
    h_app_sync_count, h_set_listener,  h_at_exit, h_launches_since,
};

// ---------------------------------------------------------------- reader
static int take(void *, const gpu_maps_c_batch *b) {
    for (uint32_t i = 0; i < b->count; i++) {
        const uint64_t *r = (const uint64_t *)((const char *)b->data + i * g_slot + 8);
        if (r[0] >= launch_id + 1000000 || r[3] == 0) { bad_records++; continue; }
        per_launch[r[0]]++;
        if (r[0] > max_lid) max_lid = r[0];
        records++;
    }
    return 0;
}
static void reader_fun() {
    own_enter(); // never a CUDA callback from this thread
    while (!stop_reader.load()) {
        gpu_maps_c_stream_poll(stream, take, nullptr, 0);
        usleep(drain_us);
    }
    own_leave();
}

// ---------------------------------------------------------------- NVBit
void nvbit_at_init() {
    if (const char *v = getenv("GM_OUT")) out_path = v;
    if (const char *v = getenv("GM_LOG")) log_f = fopen(v, "w");
    if (const char *v = getenv("GM_KERNEL")) kernel_filter = v;
    if (const char *v = getenv("GM_MIN_ENTRIES")) min_entries = strtoull(v, nullptr, 0);
    if (const char *v = getenv("GM_MAX_MB")) max_mb = strtoull(v, nullptr, 0);
    if (const char *v = getenv("GM_DRAIN_US")) drain_us = strtoull(v, nullptr, 0);
}

void nvbit_tool_init(CUcontext ctx) {
    std::lock_guard<std::recursive_mutex> g(mu);
    if (stream) return; // one stream per process (first context)
    gpu_maps_c_set_host(&host_if);
    stream = gpu_maps_c_stream_open(REC_BYTES, min_entries, max_mb, &g_base, &g_geom);
    if (!stream) {
        if (log_f) fprintf(log_f, "[gm_smoke] stream did not open\n");
        return;
    }
    // the stream hands back its map description; the write takes the geometry
    g_geom = gpu_maps_c_record_geom(g_geom, REC_BYTES);
    g_slot = gpu_maps_c_stream_slot_bytes(stream);
    g_e = gpu_maps_c_stream_entries(stream);
    if (log_f) fprintf(log_f, "[gm_smoke] stream base 0x%lx geom 0x%lx E %lu slot %lu\n",
                       g_base, g_geom, g_e, g_slot);
    reader = std::thread(reader_fun);
    reader_on = true;
}

static void instrument(CUcontext ctx, CUfunction f) {
    if (instrumented.count(f) || skipped.count(f)) return;
    // GM_KERNEL: the exact mangled symbol, as the bpftime and Neutrino probes
    const char *name = nvbit_get_func_name(ctx, f, true);
    if (!stream || (!kernel_filter.empty() && (!name || kernel_filter != name))) {
        skipped.insert(f);
        return;
    }
    const std::vector<Instr *> &instrs = nvbit_get_instrs(ctx, f);
    if (instrs.empty()) { skipped.insert(f); return; }
    Instr *i0 = instrs[0];
    nvbit_insert_call(i0, "gm_smoke_entry", IPOINT_BEFORE);
    nvbit_add_call_arg_guard_pred_val(i0);
    nvbit_add_call_arg_launch_val64(i0, 0);
    nvbit_add_call_arg_const_val64(i0, g_base);
    nvbit_add_call_arg_const_val64(i0, g_geom);
    instrumented.insert(f);
    if (log_f) { fprintf(log_f, "[gm_smoke] instrumented %s\n", name); fflush(log_f); }
}

static bool is_sync(nvbit_api_cuda_t cbid) {
    return cbid == API_CUDA_cuCtxSynchronize || cbid == API_CUDA_cuCtxSynchronize_v2 ||
           cbid == API_CUDA_cuStreamSynchronize || cbid == API_CUDA_cuStreamSynchronize_ptsz ||
           cbid == API_CUDA_cuEventSynchronize;
}

static thread_local bool in_cb = false;
void nvbit_at_cuda_event(CUcontext ctx, int is_exit, nvbit_api_cuda_t cbid, const char *name,
                         void *params, CUresult *pStatus) {
    if (in_cb || own_depth) return;
    in_cb = true;
    if (is_exit && is_sync(cbid)) {
        if (*pStatus == CUDA_SUCCESS) {
            app_syncs.fetch_add(1);
            launches_after_sync.store(0);
            if (auto fn = sync_listener.load()) fn();
        }
    } else if (!is_exit && (cbid == API_CUDA_cuLaunchKernel || cbid == API_CUDA_cuLaunchKernel_ptsz ||
                            cbid == API_CUDA_cuLaunchKernelEx ||
                            cbid == API_CUDA_cuLaunchKernelEx_ptsz)) {
        CUfunction f = (cbid == API_CUDA_cuLaunchKernelEx || cbid == API_CUDA_cuLaunchKernelEx_ptsz)
                           ? ((cuLaunchKernelEx_params *)params)->f
                           : ((cuLaunchKernel_params *)params)->f;
        std::lock_guard<std::recursive_mutex> g(mu);
        instrument(ctx, f);
        if (instrumented.count(f)) {
            static std::unordered_set<CUfunction> shown;
            if (log_f && shown.insert(f).second) {
                unsigned gx, gy, gz, bx, by, bz;
                if (cbid == API_CUDA_cuLaunchKernelEx || cbid == API_CUDA_cuLaunchKernelEx_ptsz) {
                    const CUlaunchConfig *c = ((cuLaunchKernelEx_params *)params)->config;
                    gx = c->gridDimX; gy = c->gridDimY; gz = c->gridDimZ;
                    bx = c->blockDimX; by = c->blockDimY; bz = c->blockDimZ;
                } else {
                    const cuLaunchKernel_params *p = (const cuLaunchKernel_params *)params;
                    gx = p->gridDimX; gy = p->gridDimY; gz = p->gridDimZ;
                    bx = p->blockDimX; by = p->blockDimY; bz = p->blockDimZ;
                }
                fprintf(log_f, "[gm_smoke] first launch grid %u,%u,%u block %u,%u,%u\n", gx, gy, gz, bx, by, bz);
                fflush(log_f);
            }
            nvbit_set_at_launch(ctx, f, launch_id);
            nvbit_enable_instrumented(ctx, f, true);
            launch_id++;
            instrumented_launches++;
            launches_after_sync.fetch_add(1);
        } else {
            nvbit_enable_instrumented(ctx, f, false);
        }
    }
    in_cb = false;
}

static void finish() {
    void (*fn)(void) = nullptr;
    {
        std::lock_guard<std::recursive_mutex> g(mu);
        if (exit_done) return;
        exit_done = true;
        fn = exit_fn;
    }
    if (fn) fn(); // the layer's exit delivery
    if (reader_on) {
        stop_reader.store(true);
        reader.join();
        reader_on = false;
    }
    if (!stream) return;
    gpu_maps_c_stream_poll(stream, take, nullptr, 0);
    uint64_t launches_seen = per_launch.size(), min_per = UINT64_MAX, max_per = 0;
    for (auto &kv : per_launch) {
        if (kv.second < min_per) min_per = kv.second;
        if (kv.second > max_per) max_per = kv.second;
    }
    FILE *o = fopen(out_path.c_str(), "w");
    if (!o) return;
    fprintf(o,
            "{\"records\": %lu, \"bad_records\": %lu, \"launches\": %lu, \"launches_seen\": %lu, "
            "\"min_per_launch\": %lu, \"max_per_launch\": %lu, \"app_syncs\": %lu, \"E\": %lu, "
            "\"attempts\": %lu, \"enqueued\": %lu, \"consumed\": %lu, \"drops\": %lu, "
            "\"exit_delivery\": %lu, \"deliveries\": %lu, \"exit_fn\": %d}\n",
            records, bad_records, instrumented_launches, launches_seen,
            launches_seen ? min_per : 0, max_per, app_syncs.load(), g_e,
            gpu_maps_c_stream_status(stream, 4), gpu_maps_c_stream_status(stream, 6),
            gpu_maps_c_stream_status(stream, 7), gpu_maps_c_stream_status(stream, GPU_MAPS_C_DROPS),
            gpu_maps_c_stream_status(stream, 24), gpu_maps_c_stream_status(stream, 0),
            fn != nullptr);
    fprintf(o, "{\"status\": [");
    for (uint32_t w = 0; w < 32; w++) fprintf(o, "%s%lu", w ? ", " : "", gpu_maps_c_stream_status(stream, w));
    fprintf(o, "]}\n");
    fclose(o);
}

void nvbit_at_ctx_term(CUcontext ctx) { finish(); }
void nvbit_at_term() { finish(); }
