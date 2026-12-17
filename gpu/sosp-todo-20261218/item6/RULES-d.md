# SOSP to-do item 6: kernelretsnoop and block_sched in one round on one build (rules, 2026-12-18)

Written before any run of this round. Paper draft notes/jetson-todo.md item 6: the table's
kernelretsnoop rows mixed rounds (own storage from gpuext-port, build R1b; ours from r2-scangrid,
build R2) and block_sched had one valid pass, with 4 of 20 Neutrino-hosted mul_mat_vec_q runs
dropping 0.7-2.1% (gate x3, 12-15, before the pacing fix of 12-16).

## Build and items

bpftime `builds/wf-wip` (3198c12ed with gpu-maps fc23b78), Neutrino with gpu-maps' libraries
from the same gpu-maps commit (`builds/gm-dev`), stock Neutrino the frozen copy. llama.cpp
tinyllama Q4_K_M, graphs off, llama-bench -r 5; pp = -p 512 -n 0, tg = -p 0 -n 128.

- kernelretsnoop on rope_norm (pp, tg): `krs-orig` (bpftime's GPU ringbuf 1527, gpu_ext's map)
  and `krs-port` (our record stream 1534, sized to hold a whole pp run: E from 2,162,688).
- block_sched: `neut-*` (stock Neutrino), `port-*` (ours on bpftime), `ours-*` (ours on Neutrino);
  rope_norm (pp, tg) and mul_mat_vec_q (tg), stream sizes as the gate's (E 4,194,304; mmvq
  67,108,864).
- `base` per workload. Two passes d1, d2, each item once, order shuffled by the pass label.

## Read

- Throughput lost against the pass's base (1 - t/s / base t/s), per pass.
- Records: kernelretsnoop and ours delivered vs attempted (status words); Neutrino's own counted
  from its files. A row is valid only if every record is delivered (0 dropped).

## Drop check (untimed)

20 processes of `ours-mmvq` (tg, -r 1), each counted: records delivered and dropped. Expectation:
0 dropped in all 20 (the 12-15 drops came before the pacing fix). If any drop, the trace of
that process (BPFTIME_GPU_REC_TRACE) is kept and read.
