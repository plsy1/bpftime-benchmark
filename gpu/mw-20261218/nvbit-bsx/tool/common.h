/* bsx: Neutrino's block_sched record (start u64, elapsed u32, SM u32), 16 bytes */
#pragma once
#include <stdint.h>
typedef struct {
    uint64_t start;
    uint32_t elapsed;
    uint32_t smid;
} bsx_rec_t;
