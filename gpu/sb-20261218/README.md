# The record stream's scan alone: record size, records per pass, a busy GPU (2026-12-18)

Rules: `RULES-sb.md` (written before the runs). Microbenchmark `sb.cu` on the gpu-maps C API
(build `builds/gm-dev`, gpu_maps eeb01a8), no host, no application: a producer writes R records
of S bytes per launch, synchronize, 8 ms pause; optional load = a spin kernel filling every SM.
16 runs under nsys (8 cells x 2 passes, order reversed), every record delivered, no drops.

Scan kernel GPU time per record (both passes):

| record S (slot) | records per launch | no load | full load |
|---|---:|---:|---:|
| 16 B (24 B) | 105 k | 2.22, 2.21 ns | 2.40, 2.44 ns |
| 16 B (24 B) | 158 k | 2.26, 2.27 ns | 2.29, 2.29 ns |
| 32 B (40 B) | 105 k | 5.35, 5.41 ns | 5.50, 5.39 ns |
| 32 B (40 B) | 158 k | 5.43, 5.44 ns | 5.46, 5.48 ns |

Per slot byte: 0.092-0.102 ns at S 16, 0.134-0.138 ns at S 32.

Not as planned: records per pass were not controlled for S 32 (the layer's pacing batched 2-12
launches into a pass, `summary.txt`), so the cells span 103 k to 1.23 M records a pass. That
gives the answer for that factor anyway: per-record scan time does not depend on records per pass
(S 32: 5.35-5.50 ns from 210 k to 1.23 M a pass).

Findings.
1. The scan itself is not proportional to the slot size: S 32 costs 2.4x S 16 per record for
   1.67x the bytes, 1.44x per byte. Predicted 1.4x per record: wrong.
2. Records per pass do not matter (finding above). A busy GPU adds 0-10% alike in every cell.
3. This matches hotspot: bpftime 6.10 ns per record against Neutrino's 2.44 (2.5x), the
   microbenchmark 5.4 against 2.26 (2.4x). The 60 ms left by gpu/hd-20261218 is the scan's
   per-record cost at 32-B records, not bpftime and not sharing the GPU with hotspot.
4. Likely cause (from the code, not measured): `bpftime_rec_scan` copies a record word by word,
   one thread per slot, so a warp's loads and its stores into pinned staging stride by the slot
   size (40 B against 24 B) for every word (4 against 2): the memory transactions grow about
   with words x stride, faster than the bytes. A warp-cooperative copy (lanes on consecutive
   words) would make it proportional to the bytes; at S 16's 0.094 ns/B bpftime's hotspot scans
   would take about 111 ms instead of 180.
