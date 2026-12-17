#ifndef _NV_GPU_RECORD_STREAM_AGENT_HPP
#define _NV_GPU_RECORD_STREAM_AGENT_HPP
// The agent's side of the record stream (1534): the layer's delivery
// (gpu_maps/deliver/recstream_deliver.hpp, which says what it does) with
// bpftime as its host (plan gpu/extract-plan-20261214, step X2). This file
// keeps the names bpftime's callers and tests use; the first block installs
// the host (spdlog, the consumer wake-up through the segment, the launch
// hook's bypass, agent_sync_scope, the application's synchronizations,
// atexit).
#include "nv_gpu_record_stream_map.hpp"
#include "recstream_deliver.hpp"
#include "cuda.h"
#include <cstdint>

namespace bpftime::recstream_agent
{
using bpftime_gpu_maps::recstream::ENQUEUE_CHUNK_BYTES;
using bpftime_gpu_maps::recstream::enqueue_counts;
using bpftime_gpu_maps::recstream::enqueue_slots;
using bpftime_gpu_maps::recstream::grants;
using bpftime_gpu_maps::recstream::scan_blocks;
using bpftime_gpu_maps::recstream::exit_now_for_test;
using bpftime_gpu_maps::recstream::passes_for_test;
using bpftime_gpu_maps::recstream::refuse_staging_for_test;
using bpftime_gpu_maps::recstream::fail_next_query_for_test;
using bpftime_gpu_maps::recstream::fail_next_header_for_test;
using bpftime_gpu_maps::recstream::launches_for_test;

// install_host (nv_gpu_record_stream_map.hpp): the agent before its first
// block, the syscall server at a map's creation, a reader at its claim.
// This process's block of map (0: none, or refused); *packed (may be
// null) = pack_map_info(E, S, has_buffers), 0 without a block.
CUdeviceptr find_block(nv_gpu_record_stream_map_impl *map, uint64_t *packed);
// Makes this process's block of map once (a context current) and
// registers it for delivery; returns it (0: refused). Never throws.
CUdeviceptr make_block(nv_gpu_record_stream_map_impl *map);
// Wait-when-full mode: the map's overflow channel in this process (0: the
// mode off, or no block here).
CUdeviceptr find_wait_ctl(nv_gpu_record_stream_map_impl *map);
} // namespace bpftime::recstream_agent

#endif
