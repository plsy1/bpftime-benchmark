/*
 * SPDX-FileCopyrightText: Copyright (c) 2019 NVIDIA CORPORATION & AFFILIATES.
 * All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 * list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

/* icx: NVBit's instr_count (above notice) with three storage modes, for the
 * gpu-maps comparison. Same instrumentation points and arguments in every
 * mode; ICX_MODE selects the inject function:
 *   empty  icx_empty: returns at once (NVBit's own cost)
 *   orig   count_instrs: instr_count's storage, one managed counter, the
 *          launch serialized under a mutex and synchronized at its exit,
 *          one line per launch (to ICX_LOG instead of stdout)
 *   gm     icx_gm: the same warp counts into a gpu-maps sum array (one key),
 *          no synchronization; the total is read at exit
 * Changes from instr_count: the three modes; GM_KERNEL (exact mangled name)
 * limits instrumentation, and the per-launch work, to that kernel; output
 * to ICX_LOG / ICX_OUT (JSON); no verbose printing. */
#include <stdint.h>
#include "utils/utils.h"
#include "gpu_maps.cuh"

extern "C" __device__ __noinline__ void count_instrs(int predicate,
                                                     int count_warp_level,
                                                     uint64_t pcounter) {
    const int active_mask = __ballot_sync(__activemask(), 1);
    const int predicate_mask = __ballot_sync(__activemask(), predicate);
    const int laneid = get_laneid();
    const int first_laneid = __ffs(active_mask) - 1;
    const int num_threads = __popc(predicate_mask);
    if (first_laneid == laneid) {
        if (count_warp_level) {
            if (num_threads > 0) {
                atomicAdd((unsigned long long*)pcounter, 1);
            }
        } else {
            atomicAdd((unsigned long long*)pcounter, num_threads);
        }
    }
}

extern "C" __device__ __noinline__ void icx_empty(int predicate, int count_warp_level,
                                                  uint64_t pcounter) {
}

/* pcounter: the sum array's device copy; its shard count is a launch-time
 * constant of the tool (icx_shards), set before the first instrumented call */
extern "C" __device__ __noinline__ void icx_gm(int predicate, int count_warp_level,
                                               uint64_t base, uint64_t shards) {
    const int active_mask = __ballot_sync(__activemask(), 1);
    const int predicate_mask = __ballot_sync(__activemask(), predicate);
    const int laneid = get_laneid();
    const int first_laneid = __ffs(active_mask) - 1;
    const int num_threads = __popc(predicate_mask);
    if (first_laneid == laneid) {
        const uint64_t v = count_warp_level ? (num_threads > 0) : (uint64_t)num_threads;
        if (v)
            gpu_maps_dev::slot_add(gpu_maps_dev::sum_slot(base, 8, 1, shards, 0), v);
    }
}
