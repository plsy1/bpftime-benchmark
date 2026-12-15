# X6: the latency histogram on Neutrino, with the thread-local state in Neutrino's probe registers (2026-12-16)

Plan `gpu/extract-plan-20261214`, step X6 ("1530 on Neutrino, if a tool needs state the DSL's
registers cannot carry; decided after X5"). Rules: `RULES-x6.md` (written before the timed runs).

## Why no move

The thread-local map (1530) has no host-neutral code to move: its CPU object holds no values
(lookups ENOENT), and the rest is the rewriting of llvmbpf's probe code (a `.local` area per probed
kernel, the by-value carry of step S3) in `nv_thread_local_routing.cpp`. Its role, per-thread state
carried from a kernel's entry to a thread's exit within one kernel run, is what Neutrino's probe
registers already provide. So 1530 stays a host feature: each host implements it in its own
probe language. This round checks that a real tool combining such state with the layer's maps
works on Neutrino and costs no more than on bpftime.

## The tool

bpftime's latency histogram (`proto/tools/pt_lat.bpf.c`): every thread's entry-to-exit time,
log2 ns, key k*65 + bucket in a sum array (1531). On Neutrino (`scripts/lat_*.toml`): the start
(`%globaltimer`) in probe register NR0 at the kernel's start, every thread; at each exit the same
bucket and +1 into the layer's sum array through a new keyed "sumk" map type in Neutrino's patcher
and shim (`patches/`; the shim opens it from `NEUTRINO_GPUMAPS_SUMK=<entries>` and writes the
values at exit). Layer libraries and bpftime build: `x5f-5442de08b`. CUDA graphs off everywhere.

## Results (`analysis.txt`)

C1 counts hold in every run: the histogram totals are equal on both hosts and equal threads x
probed launches (rope tg: 2,906,112 at -r 1; mmvq tg: 3,161,849,856 at -r 1), no "no start"
entries on bpftime, Neutrino's exit delivery done.

C2 timing (llama-bench tokens/s, median of 5; overhead against no agent; two passes, a third for
the one cell that missed one pass):

| Cell | bpftime: thread-local map + sum array | Neutrino: registers + layer's sum array | resolution | C2 |
|---|---|---|---|---|
| rope_norm, tg128 | 0.40 / 0.52% | 0.25 / 0.34% | 0.49 / 0.11% | holds |
| rope_norm, pp512 | 0.09 / 0.23% (x3 0.24%) | 0.17 / 0.33% (x3 0.27%) | 0.01 / 0.13% (x3 0.55%) | x1 miss (+0.08 vs 0.01), x2 and x3 hold |
| mul_mat_vec_q, tg128 | 14.85 / 14.94% | 8.22 / 8.44% | 0.23 / 0.24% | holds |

Absolute tokens/s, mmvq tg: base 61.48-61.52, bpftime 52.29-52.39, Neutrino 56.29-56.46.

Histogram shape: same totals and the same upper buckets; the low buckets sit one or two buckets
lower on Neutrino (rope tg: bpftime 256-512 ns, Neutrino 128-256 ns), as predicted: bpftime's
entry and exit probes are function calls inside the measured interval, Neutrino's are inline.
Neutrino's rope pp shows ~7,000 exits in the 0-ns bucket (the global timer did not advance).

## Decision

Kept (user 12-16: "推送").
