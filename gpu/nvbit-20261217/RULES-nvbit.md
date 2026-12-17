# NVBit as a third host of gpu-maps: rules (written before the timed passes, 12-17)

## What is compared

Two of NVBit 1.8.2's own tools, each built in one tool with three storage modes that
instrument the same instructions with the same record or count:

- icx (instr_count): every instruction of the kernel calls the inject function.
  - empty: the inject function returns at once (NVBit's own cost).
  - orig: instr_count's storage: one managed counter, one atomic per warp; the
    instrumented launch is serialized under a mutex, the GPU is synchronized before the
    counter reset (this board has no concurrent managed access) and after the launch,
    one line per launch to a log file.
  - gm: the same warp counts into a gpu-maps sum array (one key); no synchronization;
    the total is read at exit after the layer's exit delivery.
- mtx (mem_trace): every memory instruction calls the inject function; one 288-byte
  record per warp per call.
  - empty: returns at once.
  - orig: mem_trace's channel (1 MiB mapped pinned host buffer; a full buffer makes the
    GPU wait for the host's receive thread, which spins).
  - gm: a gpu-maps record stream; a reader thread polls every 10 ms.
  - The receiving side does the same work in orig and gm: a count and an
    order-independent checksum of each record without its warp slot (mem_trace prints
    each record instead).

Kernel: rope_norm, `_Z9rope_normILb1ELb0Ef6__halfEvPKT1_PT2_iiiiiiiiiiiPKifff14rope_corr_dimsfPKfPKlib`
(the reference cell of the bpftime and Neutrino comparisons). Only that kernel is
instrumented (GM_KERNEL), in every mode.

Workloads: llama.cpp tinyllama Q4_K_M, graphs off, llama-bench -r 5:
tg = -p 0 -n 128, pp = -p 512 -n 0.

Items per workload: base (no tool), icx-empty, icx-orig, icx-gm, mtx-empty, mtx-orig,
mtx-gm. 14 runs per pass.

## Procedure

- cpu5 at 1728000 and the GPU at 1020000000 checked at the start of each pass; GPU lock;
  no other heavy work during a pass; leftover processes checked before.
- Two passes; pass 2 runs the items in the reverse order of pass 1.
- Each run's JSON is checked (not timed separately): icx orig and gm give the same
  instruction total; mtx orig and gm give the same record count and checksum; gm drops 0.
  A run that fails its check does not count.

## Metric

- llama-bench avg_ts and stddev_ts. Added time per token against base of the same pass:
  1000/ts − 1000/ts_base (ms). Percent: 1 − ts/ts_base.
- Resolution of a difference between two items in a pass: the sum of their stddevs
  converted to ms per token.

## Predictions (written before the passes)

1. icx: gm is at most the empty mode's time plus resolution plus 5% of the
   empty mode's added time (the sum array adds one reduction per warp per instruction
   on top of NVBit's call); orig is slower than gm by more than resolution in tg (one
   synchronization before and after each of 22 launches per token).
2. mtx: gm is not slower than orig beyond resolution in either workload.
3. pp: the differences are smaller than in tg (fewer, larger launches per token).

## What is reported

The table of absolute ts and added ms per token, then percent; whether each prediction
held; the untimed mul_mat_vec_q indications (16 tokens, one run) as indications only.
Nothing in bpftime or gpu-maps is kept or reverted on these results.

## Addendum 1 (12-17, after the passes, before these runs): where instr_count's cost is

The passes show the same 17,160 counted instructions per token in tg and pp and the same
added cost of NVBit's storage over gpu-maps (9.3 and 9.8 ms per token), with 512x fewer launches
per token in pp: the cost follows counted instructions, not launches. Two diagnostic runs, tg
only, one pass, -r 5:

- INSTR_END=1 (one instrumented instruction per function) in empty, orig and gm: if orig's
  gap to gm shrinks with the instruction count, the per-launch synchronization is not the cost.
- orig-dev: orig with the counter in device memory (cudaMalloc; reset and read by copies, the
  same synchronizations): if it is close to gm, the cost is the managed counter's atomics on
  this board, not one shared counter's contention.

Not a keep decision; it changes only the explanation in the write-up.
