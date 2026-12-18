# Record stream: one plan for the problems found 12-18

User 12-18: list every problem first, then one plan; coverage checks first (hooks and counts),
the record stream's timed runs after its fixes, so they run once. The coverage checks
(`gpu/cov-20261218`) found no new record-stream problem; they add evidence to P2.

## Problems (measured)

| # | Problem | Measured | Source |
|---|---|---|---|
| P1 | On NVBit, writing a record costs more than NVBit's own channel | block_sched on `mul_mat_vec_q`, storage over "start/elapsed only": channel 10.7-11.1 ms per token, gpu-maps 48.4-48.8, wait mode 109.7-111.0 (same 62 M records, 0 dropped) | `gpu/mw-20261218` section 1 |
| P2 | Delivery passes wait behind the application's queued kernels | hotspot queues 500 launches without a sync; the scan kernel launched about 400 ms into the run completed at about 2,080 ms; the plain stream drops 70% on hot (Neutrino and NVBit); wait mode lossless but nearly every record goes through the overflow | `gpu/mw-20261218` section 3 |
| P2 (more) | Same cause on single long launches | NVBit block_sched, wait mode: 851,968 of FAISS IVF's 1,703,936 records and 491,512 of backprop's 524,280 went through the overflow (stream size 32,768) | `gpu/cov-20261218` |
| P3 | block_sched on lud under Neutrino is slower with gpu-maps | 698-738 ms against Neutrino's own 606-610 ms, both lossless | `gpu/mw-20261218` section 3 |

Known parts of P1 (single runs): spills under NVBit's 24-register cap (about 47 local-memory
operations against 14 for the channel), `record_output` reads the stream word inline and again
inside the emit, the emit not inlined. Inlined and without the second read: 6.97 against
6.08 t/s (the channel 8.0-8.2). The rest is not explained.

Not ours, kept for the paper: bpftime's GPU ringbuf cannot be created for kernels with millions
of threads on this board.

## Steps

Diagnose first, one rule file per step written before its runs; nothing fixed per finding.

1. **D2: why the scan kernel waits (P2).** nsys trace of hot with block_sched (Neutrino, gpu-maps):
   the delivering thread's CUDA calls and how long each takes, the scan kernel's launch, start and
   end, the application's kernels around it. Questions, each answered by the trace:
   - does the first launch of the layer's own kernels load their module lazily and wait for the
     device (compare with the layer's module loaded at stream creation);
   - does the launch call itself block (the driver's queue full);
   - does the kernel sit queued while the application's kernels run (priority not honoured on
     this board).
2. **F2: fix by cause.** Candidates, chosen by step 1:
   - lazy load: load the layer's kernels when the stream is created;
   - the launch or the kernel cannot get in while the application queues work: no kernel for
     delivery on integrated GPUs, i.e. the direct-read mode measured 12-17 (`gpu/odr-20261217`:
     the CPU reads records the GPU wrote to pinned memory; saves the scan and switch kernels'
     1.9 ms of GPU time per token on the reference cell; pinned writes 6-18% slower with the
     stream's atomic). Discrete GPUs keep the scan.
3. **D1: the rest of P1.** Variants of the NVBit device form, each checked in SASS (local-memory
   operations, registers) and timed (16 tokens, two passes): inlined emit with one read of the
   stream word; the slot address from a 32-bit index; fewer values live across the atomic.
4. **F1:** keep the variants that pass their rule; the bpftime and Neutrino paths emit PTX into
   the probe (no 24-register cap) and are checked for the same second read.
5. **D3: P3.** nsys on lud under Neutrino, both storages: probe time against delivery time.
6. **The record stream's timed runs** for every record tool on every coverage cell (bpftime
   kernelretsnoop and block_sched, Neutrino block_sched, NVBit block_sched and memory trace),
   after steps 2 and 4.

## Not in this plan (found by the coverage checks, not the record stream's)

cuBLAS kernels only under NVBit (no usable PTX); NVBit's own per-launch cost on the finetune;
bpftime's shared segment beside a large application; Neutrino gmem_bytes counting 0 on the
CUTLASS GEMM; bpftime's ringbuf not created for kernels with millions of threads. Reported in
`gpu/cov-20261218`, for the paper's discussion.
