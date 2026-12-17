# gpu-maps on NVBit: a third host (2026-12-17)

gpu-maps 11c8e67 (plsy1/gpu-maps). NVBit 1.8.2 (aarch64) on the Jetson Orin (sm_87, CUDA 13), llama.cpp tinyllama Q4_K_M,
graphs off. Rules written before the timed passes: `RULES-nvbit.md`.

## Result

| Workload, tool | NVBit, empty inject | NVBit's own storage | gpu-maps | Same output |
|---|---:|---:|---:|---|
| tg, instruction count | 29.5 t/s | 22.6-22.7 t/s | 28.7 t/s | 10,999,560 both |
| pp, instruction count | 636-641 t/s | 87.5 t/s | 602-604 t/s | 52,715,520 both |
| tg, memory trace | 58.9-59.1 t/s | 55.2 t/s | 55.5-55.7 t/s | 282,040 records, same checksum, 0 dropped |
| pp, memory trace | 2173-2184 t/s | 1852-1865 t/s | 1840-1844 t/s | 1,351,680 records, same checksum, 0 dropped |

No tool: tg 61.4-61.6 t/s, pp 2431-2443 t/s. Instrumented kernel: rope_norm (the
reference kernel of the bpftime and Neutrino comparisons), every instruction (count) or
every memory instruction (trace). Two passes, llama-bench -r 5 each; all numbers and the
added time per token: `analysis.txt`.

Added time per token against no tool (ms; pass 1 / pass 2):

| | empty inject | own storage | gpu-maps | gpu-maps against own storage |
|---|---:|---:|---:|---:|
| tg, count | 17.58 / 17.59 | 27.81 / 27.94 | 18.52 / 18.58 | -9.29 / -9.36 |
| pp, count | 1.151 / 1.162 | 11.02 / 11.02 | 1.252 / 1.244 | -9.77 / -9.77 |
| tg, trace | 0.688 / 0.684 | 1.808 / 1.861 | 1.658 / 1.781 | -0.150 / -0.081 |
| pp, trace | 0.051 / 0.047 | 0.131 / 0.125 | 0.133 / 0.132 | +0.002 / +0.007 |

- **Instruction count:** gpu-maps' sum array costs 0.95-0.99 ms per token over NVBit's empty
  call in tg (0.08-0.10 in pp); instr_count's storage costs 10.2-10.4 ms (tg) and 9.9 ms
  (pp) over it. Both workloads count the same 17,160 warp instructions per token (tg: 22
  launches of 780; pp: one launch of 399,360 per 23 tokens), so in pp the cost follows the
  counted instructions, not launches. Addendum 1 (tg, `analysis-addendum1.txt`) splits tg:
  - with one instrumented instruction per kernel (32 counted per launch) instr_count's
    storage still costs 4.85 ms per token more than gpu-maps (5.07 against 0.22): about half
    of tg's gap is the synchronization around each of the 22 launches per token;
  - with instr_count's counter in device memory instead of managed memory, the full gap
    falls from 9.3 to 6.1-6.2 ms per token (24.41 t/s; against gpu-maps of the passes): about
    3.2 ms is the managed counter's atomics on this board;
  - the rest (about 1.3 ms) is one counter against the sum array's shards; not measured
    apart.
- **Memory trace:** gpu-maps' record stream and mem_trace's channel cost the same within a
  few percent: tg gpu-maps 0.08-0.15 ms per token cheaper, pp 0.002-0.007 ms per token
  (0.4-1.4%) more expensive. The channel already writes straight into mapped host memory
  with no per-launch synchronization; both deliver every record.
- **NVBit's empty call** costs 17.6 ms per token in tg and 1.15 ms in pp for the same 17,160
  executed calls per token, and 0.16 ms in tg with one instrumented instruction per kernel:
  it grows with the instrumented code per launch more than with executed calls; the cause is
  not separated.

## Predictions (`RULES-nvbit.md`)

1. Count, gpu-maps within resolution + 5% of the empty mode's added time: **not held**
   (tg 0.95-0.99 ms against a bound of 0.89-0.90; pp 0.08-0.10 against 0.06). Count, own storage
   slower than gpu-maps beyond resolution: **held** (tg and pp).
2. Trace, gpu-maps not slower than the channel beyond resolution: **held in tg, not held
   in pp** (+0.002 and +0.007 ms per token against resolutions of 0.001 and 0.002).
3. Differences smaller in pp than in tg: **held for the trace, not for the count** (its
   cost follows counted instructions, the same per token in both).

## Mul_mat_vec_q (untimed indications, 16 tokens, one run)

- Instruction count, empty inject: 0.12 t/s (NVBit's call on every instruction of a kernel
  that runs 2048 blocks per launch).
- Memory trace: empty 1.32 t/s, channel 0.18 t/s, gpu-maps 0.18 t/s. 278 million records of
  288 bytes (80 GB) in 16 tokens: both are bound by the receiving thread's per-record work;
  the channel holds the GPU back and loses nothing, the record stream (E 725,501, its byte
  cap) dropped 6.1%.
- Record stream on its own (gm_smoke, one 32-byte record per warp at the kernel's entry,
  E 5.4 million): 765,952 records per token, all delivered, the same count as the bpftime
  and Neutrino cells.

## How gpu-maps is hosted on NVBit

- **Device side:** NVBit's inject functions are CUDA C compiled by nvcc, so the probe calls
  gpu-maps' CUDA C forms (`device/gpu_maps.cuh` in gpu-maps: `sum_slot`, `slot_add`,
  `record_output`; the record stream's device functions are `recstream.cu` itself, now
  nvcc-clean). A test in gpu-maps (`test/device_forms/check.py`) checks that every thread gets
  the same slot from the CUDA C form and from the PTX emitter.
- **Host side** (`tools/gm_common/gm_host.hpp`, 112 lines): the layer's own CUDA calls
  run with the thread marked as an NVBit tool thread (`nvbit_set_tool_thread`), so NVBit
  neither calls back nor instruments them; the application's synchronizations come from
  NVBit's driver callbacks; the layer's exit delivery runs at context end.
- **Problems on the way:**
  - Passing the stream's map description where the write wants its geometry made every
    record a fault. Fixed with `gpu_maps_c_record_geom` in gpu-maps' C API.
  - The layer calls the host's `at_exit` from inside the stream open, so the tool's lock
    around the open must be recursive.
  - instr_count's reset of its managed counter needs the GPU idle on this board; with only
    one kernel instrumented, the orig mode synchronizes before the reset too.

## Files

- `tools/`: gm_smoke (smoke test), icx (instr_count, three modes), mtx (mem_trace, three
  modes), gm_common (host interface, build helper), nvcc_check.cu (the record stream compiled
  by nvcc, without NVBit). icx and mtx are derived from NVBit's BSD-3-Clause tools; their
  notice is kept (`LICENSE-NVBIT-TOOL.txt`). NVBit's core (libnvbit.a, headers) is NVIDIA's
  and is not here.
- Addendum 1: `RULES-nvbit.md` (written before its runs), `analysis-addendum1.txt`, `runs/a1-*`.
- `run_pass.sh`, `run_tool.sh`, `run_gm.sh`, `build.sh`, `analyze.py`; `runs/`: every run's
  llama-bench output and tool JSON (two logs trimmed of their per-launch lines).
