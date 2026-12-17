// Is gpu-maps' recstream.cu correct when nvcc compiles it? One record per warp,
// as gm_smoke writes, without NVBit.
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <cuda.h>
#include "recstream/recstream.cu"
#include "gpu_maps_host.h"
#include "gpu_maps_c.h"
__device__ __forceinline__ unsigned lane_id() { unsigned r; asm volatile("mov.u32 %0, %%laneid;" : "=r"(r)); return r; }
__global__ void k(uint64_t base, uint64_t geom, uint64_t lid) {
    const int mask = __ballot_sync(__activemask(), 1);
    if ((int)lane_id() != __ffs(mask) - 1) return;
    uint64_t rec[4] = {lid, blockIdx.x, threadIdx.x / 32, (uint64_t)(uint32_t)mask};
#ifdef VIA_NOINLINE
    __bpftime_recstream_emit(base, geom, (uint64_t)rec);
#endif
}
static uint64_t slot_b, got = 0;
static int take(void *, const gpu_maps_c_batch *b) { got += b->count; return 0; }
static void lg(void *, int l, const char *f, int n, const char *t) { fprintf(stderr, "[gm %d] %s\n", l, t); }
int main() {
    cudaFree(0);
    static gpu_maps_host h = {};
    h.log = lg;
    gpu_maps_c_set_host(&h);
    uint64_t base = 0, geom = 0;
    gpu_maps_c_stream *s = gpu_maps_c_stream_open(32, 0, 0, &base, &geom);
    if (!s) { printf("open failed\n"); return 1; }
    slot_b = gpu_maps_c_stream_slot_bytes(s);
    {
        using namespace bpftime_recstream;
        geom = make_geom(info_entries(geom), info_value_size(geom) / 8, 32 / 8);
    }
    k<<<98, 1024>>>(base, geom, 7);
    cudaDeviceSynchronize();
    for (int i = 0; i < 50 && got < 3136; i++) { usleep(20000); gpu_maps_c_stream_poll(s, take, nullptr, 0); }
    printf("got %lu status:", got);
    for (uint32_t w = 0; w < 25; w++) printf(" %lu", gpu_maps_c_stream_status(s, w));
    printf("\n");
    return 0;
}
