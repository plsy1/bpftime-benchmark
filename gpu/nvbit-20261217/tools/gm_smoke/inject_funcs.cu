// gm_smoke inject function: one record per warp at a kernel's first
// instruction, written to a gpu-maps record stream (smoke test for hosting
// gpu-maps on NVBit). Our code; NVBit's utils.h is used as in its tools.
#include <stdint.h>
#include "utils/utils.h"
#include "gpu_maps.cuh"

extern "C" __device__ __noinline__ void gm_smoke_entry(int pred, uint64_t launch_id,
                                                       uint64_t base, uint64_t geom) {
    if (!pred) return;
    const int mask = __ballot_sync(__activemask(), 1);
    const int lane = get_laneid();
    if (lane != __ffs(mask) - 1) return;
    int4 cta = get_ctaid();
    uint64_t rec[4];
    rec[0] = launch_id;
    rec[1] = ((uint64_t)(uint32_t)cta.x) | ((uint64_t)(uint32_t)cta.y << 32);
    rec[2] = ((uint64_t)(uint32_t)cta.z) | ((uint64_t)(uint32_t)get_warpid() << 32);
    rec[3] = (uint64_t)(uint32_t)mask;
    gpu_maps_dev::record_output(base, geom, rec);
}
