# NVBit block_sched: the 2.6-3.6% gap to NVBit's channel on hotspot and lud (2026-12-19)

User 12-19 "查这个差距". In `gpu/fin-20261219` gpu-maps (drop mode) was slower than NVBit's own
channel on hotspot (5,977 against 6,131 ms) and lud (1,208 against 1,251 ms), level on FAISS IVF
and generation. Rules `RULES-ng.md` (written before the runs; two addenda before the runs they
cover). Runners `run_ng.sh`, `run_ng2.sh`; rows `out/ng.tsv`, `out/ng2.tsv`; lines `out/*.log`.

nsys does not instrument under NVBit (`out/ns-hot-orig.stdout`: NVBit loads, no kernel is
instrumented, region = no tool), so the planned GPU-time split was replaced by timed variants of
the tool's exit function, two passes of 3 each, the second reversed. Every run with a store
delivered every record (hotspot 29,584,000; lud 5,527,040), 0 dropped.

| variant | hotspot (ms) | lud (ms) |
|---|---:|---:|
| ns: the record made, no store | 5,531 | 1,121 |
| gmc: stream open, the check only, nothing written | 5,550 | 1,168 |
| orig: NVBit's channel | 5,963 | 1,212 |
| gm: gpu-maps, delivery every 5 ms (default) | 6,150 (1,022-1,059 passes) | 1,259 (144-146 passes) |
| gm, delivery every 20 ms | 6,114 (269-274 passes) | 1,266 (40-41) |
| gm, delivery every 50 ms | 6,144 (270-276 passes) | 1,258 (40-41) |

Second set (`run_ng2.sh`, same procedure): gm 6,190 / lud 1,273 ms against `gmr0` (the record by
value with no hint load before the reserve) 6,146 / 1,268 ms.

Per record over `ns`: NVBit's channel 14.6 ns (hotspot) and 16.5 ns (lud); gpu-maps 20.9 and
25.1 ns.

## Reading

- **Not the number of delivery passes.** A quarter of the passes leaves the time unchanged
  (H3, NVBit's launch interception of the layer's kernels, and the fixed part of H1 ruled out).
- **Not the hint load.** Without it: hotspot -44 ms (inside the samples' spread), lud -5 ms. The
  prediction that lud would gain most of gmc's +47 ms was wrong; what gmc's +47 ms on lud is
  (the open stream, the check's load, register use) is not split.
- **Left: per-record GPU work.** The scan's share can be estimated from `gpu/sc-20261219` (1.70 ns
  per 16-B record standalone): about 50 ms of hotspot's 187 ms gap and 9 ms of lud's 47 ms. The
  rest is the write itself: gpu-maps reserves with an acq_rel add on one word shared by every SM,
  stores weak, then a release store of the commit word; NVBit's channel (`channel.hpp` push)
  reserves with a relaxed add on its head, copies, then a release add on its tail. Not measured apart:
  nsys cannot see under NVBit, and the tool's ordering variants are not correct protocols.
- H1 (at least half from the layer's kernels): not supported by the estimate. H2 (the write):
  most likely, not measured directly. H3 (per-launch cost): ruled out.

Nothing changed in gpu-maps or the tools.
