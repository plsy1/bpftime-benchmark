# NVBit block_sched: why gpu-maps is 2.6-3.6% slower than NVBit's channel on hotspot and lud (2026-12-19)

User 12-19 "查这个差距". From gpu/fin-20261219 (medians of 6): hotspot orig 5,977 / gm 6,131 ms
(+154 ms), lud 1,208 / 1,251 ms (+43 ms); level on FAISS IVF (+0.5%) and generation (-0.8%).
Every record delivered in both. Written before any diagnostic run.

Hypotheses:
- H1 the layer's own kernels (switch + scan) take GPU time the application's kernels would use.
  Expected from gpu/sc-20261219: about 1.7 ns per 16-B record in the scan, so ~50 ms on hotspot
  (29.6 M records) and ~10 ms on lud (5.5 M): would explain a third of hotspot's gap, a quarter of
  lud's.
- H2 the probe's write costs more GPU time per record than the channel's push: visible as the
  probed kernel's own GPU time (hotspot `calculate_temp`, lud `lud_internal`), gm against orig.
- H3 host side: the layer's launches from its delivery thread pass through NVBit's launch
  interception (a per-launch callback under NVBit's lock), delaying the application's launches;
  visible as longer gaps between the application's kernels with the same kernel times.

Runs: one nsys run (`nsys profile -t cuda`) per store (orig, gm) on hotspot and lud, NVBit
block_sched as in run_fin.sh (gm: E 16,777,216 asked, 1 GB cap). From each: the probed kernel's
total GPU time and launches; the layer's kernels' total GPU time and launches; the region time
(under nsys); the sum of gaps between consecutive probed-kernel launches. If nsys does not run
under NVBit, fall back to timed variants: `ns` (record made, no store) and `gmc` (stream checked,
nothing written), 3 samples each.

Reading: H1 holds if the layer's GPU time is at least half of the gap; H2 if the probed kernel's
GPU time difference is at least half; H3 if the gaps differ by at least half. Several may share.

## Addendum (before the timed runs): nsys does not instrument under NVBit

- nsys with the tool preloaded (`out/ns-hot-orig.stdout`): NVBit loads, but no kernel is
  instrumented (no tool output; region 1,724 ms = no tool). Fallback as planned, plus a ladder of
  the delivery period, since the gm run logs 1,041 delivery passes on hotspot (each launches the
  layer's kernels through NVBit's launch interception, H3, and runs the scan, H1).
- Variants on hotspot and lud, two passes of 3, the second reversed: `ns` (record made, no
  store), `gmc` (stream open, the inline check only, nothing written: no delivery work), `orig`
  (NVBit's channel), `gm` at the default period (5 ms), `gm` with BPFTIME_GPU_REC_PERIOD_MS=20 and
  =50 (fewer passes; the stream E 8,947,848 holds more than a 50 ms pass's records on both).
- Reading: orig - ns = the channel's cost; gm - gmc = the write and the delivery; if gm falls
  with the period by a good part of the gap, the per-pass cost (H1's fixed part, H3) is the cause;
  the passes are read from the layer's exit line.

## Addendum 2 (after the variant passes, before the no-hint runs)

- The period ladder (passes 1,040 -> 270 on hotspot, 145 -> 40 on lud) left gm's time unchanged
  (hotspot 6,150 / 6,114 / 6,144 ms; lud 1,259 / 1,266 / 1,258): per-pass costs (H3 and H1's fixed
  part) are not the gap. The check alone (gmc) costs +19 ms over ns on hotspot, +47 ms on lud.
- Added: `gmr0` (the tool's existing variant: the record by value, no hint load before the
  reserve; closed and full counted by the word itself, as the emit does after its add), against
  `gm`, hotspot and lud, two passes of 3, the second reversed. Prediction: on lud gmr0 gains most
  of the check's 47 ms; on hotspot a little.
