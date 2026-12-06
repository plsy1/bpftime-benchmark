# Where each map's cost goes: hardware counters (rules, 2026-12-06)

User 12-06 ("开始拆开销吧", after the advisor asked at the 12-04 meeting what fundamentally
produces the overhead). Static data first (`../static/STATIC.md`: registers unchanged; the
per-thread array adds 648-664 SASS instructions and a 632-byte per-thread stack, the record
stream a 592-byte stack; the other three are inlined). This round measures what runs: Nsight
Compute 2026.1.1 under `sudo -n` (the board's GPU counters are admin-only), the victim under
the bpftime agent as in `run_mb.sh` (same probe objects, same loader), started by
`start_loader.sh` / `stop_loader.sh`. Written before the runs.

## Items

Kernels (as the five-map rounds): llama.cpp `mul_mat_vec_q` (tg, `llama-bench -r 1 -p 0 -n 8`),
Rodinia `lud_internal` (`lud -s 2048`), Rodinia `calculate_temp` (hotspot 1024, 1,000 steps).
Probes: `empty`, `empty2`, `mo1530` ... `mo1534` (the objects of the timed rounds). One process
per item; the kernel's launches profiled: lud_internal launches 10-12, calculate_temp 11-13,
mul_mat_vec_q 501-503 (all after warm-up; same launches for every probe of a kernel).

Metrics (summed over the profiled launches): `gpu__time_duration`, `smsp__inst_executed`
(warp instructions), `launch__registers_per_thread`, local-memory sectors loaded and stored
(`l1tex__t_sectors_pipe_lsu_mem_local_op_ld/st`), global bytes by operation
(`l1tex__t_bytes_pipe_lsu_mem_global_op_ld/st/atom/red`), L2 traffic (`lts__t_bytes`), achieved
occupancy (`sm__warps_active.avg.pct_of_peak_sustained_active`), and the WarpStateStats section
(where warps stall).

## Read

Per map, against `empty` (1530 against `empty2`): the added kernel time, the added warp
instructions (and per thread), added local and global traffic, the occupancy change, and which
stall reasons grew. Kernel time under the profiler is not the timed rounds' number (profiling
serializes and replays kernels): it is read only as a ratio within one kernel, beside the
timed rounds' drops.

## Validity

The loader ready, the patched image loaded with the probe (client log line), ncu reports the
kernel's launches; no CUDA error line. Root leaves files: shared memory is removed by
`stop_loader.sh`; `/tmp/bpftime-fatbin-work.*` owned by root are left (debug only, small).

Not concluded: counts (ncu replays kernels; maps are not checked here); anything about the
timed slowdowns beyond attributing them.
