/* mtx: NVBit's mem_trace record (mem_access_t, BSD-3-Clause, NVIDIA; full
 * notice: LICENSE-NVBIT-TOOL.txt), 288 bytes */
#pragma once
#include <stdint.h>
typedef struct {
    uint64_t grid_launch_id;
    int cta_id_x;
    int cta_id_y;
    int cta_id_z;
    int warp_id;
    int opcode_id;
    uint64_t addrs[32];
} mem_access_t;
