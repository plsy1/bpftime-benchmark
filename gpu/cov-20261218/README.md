# Coverage checks: training, irregular access, tensor cores (2026-12-18)

User 12-18: cover compute-heavy, memory-heavy and irregular-access programs plus training; hook
and count checks first (untimed, one run each), the record stream's timed runs after its fixes.
Each framework runs its own tool twice, with its own storage and with gpu-maps; a check passes
when both forms report the same count. bpftime build `ck-wip` (9063814ec, gpu-maps e2bb885),
Neutrino and NVBit hosting gpu-maps from the same layer.

## Workloads

| Cell | Program | Probed kernel | Kind |
|---|---|---|---|
| `ft` / `fts` / `ftbs` / `ftb` | llama.cpp `llama-finetune`, stories110M (llama2.c, f32), wikitext-2 text (60 KB: 121 steps; 2 KB: 1 step; 6 KB: about 10 steps), AdamW, graphs off | `opt_step_adamw_f32` (24% of the run's GPU time, up to 24.6 M threads) or `cross_entropy_loss_back_f32` (backward, 8,192 threads) | training |
| `ftg` | the same, 1 step | a cuBLAS tensor-core GEMM (`cutlass_80_tensorop_s1688gemm_256x128_16x3_tn`) | training, closed-source library |
| `fivf` / `fivfs` | FAISS IVF-Flat, 25 / 1 searches | `ivfInterleavedScan<CodecFloat, L2, 64, 32, 2>` | irregular access |
| `chg` / `chgs` | CUTLASS tensor-op fp16 GEMM 4096^3, 80 / 1 launches | `tensorop_h16816gemm_128x128_32x3` | compute, tensor cores |
| `bp` | Rodinia backprop, 1,048,560 inputs | `bpnn_adjust_weights_cuda` (one launch, 16.8 M threads) | training (minimal) |

The finetune runs on the GPU: 19.5 s, of which 17.1 s of kernels, 41 kernels, 117,739 launches
(`ft-kernels.txt`, nsys with graphs off; with graphs on nsys counts a graph as one item).

## Counts: own storage against gpu-maps

| Framework, tool | training | FAISS IVF | fp16 GEMM | backprop |
|---|---|---|---|---|
| NVBit instruction count (instructions, warp level) | 184,831,632 = (1 step) | 632,747,164 = (1 search) | 170,934,272 = (1 launch) | 24,641,183 = |
| NVBit block_sched (records; gpu-maps wait mode) | 2,560 = (10 steps) | 1,703,936 = | 331,776 = | 524,280 = |
| Neutrino gmem_bytes (bytes) | 6,133,671,936 = (1 step) | 4,842,679,296 = | 0 in both | 603,971,008 = |
| Neutrino block_sched (records) | 30,976 = | 1,703,936 = | 331,776 = | 524,280 = |
| bpftime threadhist (1502 against 1532; total) | 991,232 = | 54,525,952 = | 10,616,832 = | 16,776,960 = |
| bpftime kernelretsnoop (1527 against 1534; records) | 30,976 = | 1527 not created (ENOMEM) | 331,776 = | 1527 not created (ENOMEM) |

Every check passes where both forms ran. block_sched gives the same record count on NVBit and
Neutrino (FAISS, GEMM, backprop).

Untimed wall times on the way (one run each, not a comparison): NVBit instruction count with
gpu-maps against its own counter: training step 53 s against 169 s, FAISS 48 s against 418 s,
GEMM 23 s against 113 s, backprop 2.7 s against 17.5 s. Neutrino gmem_bytes trace: training
86 MB against 922 MB, FAISS 20 MB against 437 MB, backprop 184 KB against 129 MB.

## Found (none of them in gpu-maps)

1. **cuBLAS kernels only under NVBit.** About 40% of the finetune's GPU time is cuBLAS tensor-core
   GEMMs; cuBLAS ships machine code for sm_75/80/86/... and PTX only for sm_75 and sm_120, so the
   PTX-rewriting hosts cannot patch them: Neutrino probed nothing (`ftg`), bpftime delivered 0
   records; NVBit instrumented 170 launches (27,136 records).
2. **NVBit slows the finetune about 100-fold whatever the storage**: 10 steps 312-319 s against
   3.2 s without NVBit; the full 121 steps do not finish in 15 min (both storages). NVBit's per-launch
   cost (117,739 launches). The per-instruction tools ran on 1 step.
3. **bpftime on the finetune needs a small shared segment**: with 2 GB of shared memory and a
   24.6 M-thread map the application ran out of memory and was killed (both map forms); with
   512 MB and the 8,192-thread kernel both ran. The finetune itself needs 3-4 GB of the board's
   7 GB.
4. **Neutrino gmem_bytes counts 0 on the CUTLASS fp16 GEMM** in both forms (block_sched on the
   same kernel works); not looked at.
5. **bpftime's ringbuf (1527) cannot be created** on FAISS IVF and backprop (millions of threads),
   as on hotspot and lud before.
6. Evidence for the record stream's delivery problem (plan `gpu/rs-plan-20261218`, P2): NVBit
   block_sched in wait mode sent 851,968 of FAISS's 1,703,936 records and 491,512 of backprop's
   524,280 through the overflow channel (default stream size 32,768): passes cannot run while
   the application's kernel does.

Harness note: the first training runs under NVBit were wrapped in `env VAR=... program`; NVBit
then loaded into `env`, not into the program, and instrumented nothing. The cells now export
the variable instead.

## Files

`cov_checks.sh`, `cov_rerun.sh` and their logs; `scripts/` (cells, one-run scripts, kernel
names, the instruction-count tool with an exit-time write added); `runs/` (tool JSON, logs,
client tails); `ft-kernels.txt` (the finetune's kernels, GPU time and launches).
