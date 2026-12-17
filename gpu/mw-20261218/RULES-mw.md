# The three frameworks' own tools on more applications (rules, 2026-12-18)

User 12-18 (voice): add the entry-only comparison on NVBit and more workloads than llama.cpp,
"全部排进去，然后全干了". Written after the untimed hook-and-count checks (`out/c*`, `out/n0-*`,
`out/b0-*`, results in the round's README) and before the timed passes. No training workload:
PyTorch is not installed on this board.

## Cells (the 12-03 cells, `../mbench/RULES-mbench.md`)

| cell | program | probed kernel | timer |
|---|---|---|---|
| `hot` | Rodinia hotspot 1024, pyramid 2, 1000 steps | `calculate_temp` (500 launches, 1,893,376 threads) | Region-ms |
| `ludi` | Rodinia lud -s 2048 | `lud_internal` (127 launches, up to 4,129,024 threads) | Time consumed(ms) |
| `csg` | CUTLASS SIMT sgemm 2048^3, 90 launches | the sgemm kernel (65,536 threads) | MB-METRIC |
| `hots`, `luds` | the same with 20 steps / -s 512 | the same kernels | the same |

The small forms are for NVBit's per-instruction tools: the full forms do not finish under
them (instruction count, NVBit's storage: hot did not finish in 900 s). CUTLASS's small form
(1 launch) is not timed: NVBit's instruction count with its own storage did not finish in
400 s (gpu-maps: 22.8 s); reported from the check.

## Items

- NVBit (LD_PRELOAD, `../nvbit/build-tools`): instruction count (icx) on hots, luds: base,
  empty, orig (NVBit's managed counter), gm (sum array); memory trace (mtx) on hots, luds:
  empty, orig (channel), gmw (record stream, wait-when-full: the plain stream at its default
  size drops most records, see the checks); block_sched (bsx, RULES-bsx.md) on hot, ludi,
  csg: base, empty, ns, orig, gm (E 8,947,848), gmw.
- Neutrino: block_sched (stock: Neutrino's per-thread buffers dumped to files; port: our
  record stream, E 8,947,848) and gmem_bytes (stock; port: our sum array) on hot, ludi, csg.
  program_progress is not timed: on these programs it makes billions of records (Neutrino's
  own run was killed on lud, exited 1 on CUTLASS, did not finish in 600 s on hot with 184 GB
  of trace; ours dropped 85-99.7%).
- bpftime (build-cuda at 3198c12ed): gpu_ext's threadhist (1502 against 1532) and
  kernelretsnoop (1527 against 1534) on hot, ludi, csg, plus empty and base. kernelretsnoop
  only on csg: bpftime's 1527 reserves per-thread room and cannot be created for hot's and
  lud's thread counts on this 7 GB board (ENOMEM at 1 GiB and at 8 GiB of segment).

## Procedure and read

- One sample = one process; 3 samples per item per pass; two passes (pass 2 reversed); cpu5
  1728000 and GPU 1020000000 checked before every sample; GPU lock.
- Per item the median of its 6 samples of the program's own timer (ms); added time against
  base; the storage comparison: own storage against ours on the same framework. Counts from the
  checks must hold in every sample (same totals, drops reported).
