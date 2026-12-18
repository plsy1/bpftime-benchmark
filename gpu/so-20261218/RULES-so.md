# The record stream's set-up time (rules, 2026-12-18)

User 12-18: "那160毫秒，你想办法处理一下" (lud under Neutrino: the gpu-maps form +160 ms over the
first launches, gpu/nw-20261218). Written after the diagnosis, before the change:
- strace of lud under Neutrino: +66 ms before the first patcher (the stream's creation at the first
  launch), +10-13 ms in each patcher process, +34 ms in the one that patches (ptxas 38 against 30 ms).
- The creation alone (`so.c`, E 4,194,304, S 16): 70 ms; CUDA calls 19 ms; perf: about half of the
  process's samples in two memsets: the host area in `stream_open` (capi) and the pinned staging in
  `make_block` (deliver), plus page faults.

## Change (gpu-maps)

1. capi `stream_open`: the host area from an anonymous private mmap (zero-filled by the kernel,
   documented in mmap(2); pages faulted in when first used) instead of aligned_alloc + memset; freed
   with munmap.
2. deliver `make_block`: no memset of the pinned staging. Every staging word the host reads in a pass
   is written by that pass's kernels first (the header by the switch kernel's thread 0, the counter
   rows by threads 1-64, the tags of slots 0..n-1 by the scan), and the host reads nothing from staging
   in a pass whose kernels did not complete (SH_PASS check).

## Checks

- gpu-maps' tests (record stream device tests through bpftime's suites; recwait tests) as before.
- `so.c`: creation time before and after (3 runs each). Expectation: below 35 ms.
- lud under Neutrino, block_sched, gpu-maps form: lud's own timer and the strace gap before the first
  patcher, 3 runs before and after; records delivered unchanged (lossless).
- Not changed here: the patcher processes (+10-13 ms each, Neutrino's side) and the larger module.
