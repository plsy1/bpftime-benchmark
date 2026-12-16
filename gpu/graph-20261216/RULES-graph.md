# The record stream with CUDA graphs on (2026-12-16)

User 12-16 ("行，那开始测吧"): measure the maps with llama.cpp's CUDA graphs on (its default).
Written before any run.

## What is already known (from the runners, before any run)

- Rounds run with graphs ON (no `GGML_CUDA_DISABLE_GRAPHS`): the five maps' minimal probes
  (mbench, cum, acc), every optimization-plan step, the real tools (rt: latency histogram,
  threadhist), the gpu_ext port except launchlate (gx), the warp-combine round (wa).
- Rounds with graphs OFF: every Neutrino comparison (nb, gate, x3/x6/x7), the record stream at
  high volume (rsd, b1, b2, pace), the hash tool on llama.cpp, launchlate (ll), x2/x4 timing.
- Mechanism (code): kernels in graphs run the substituted (patched) module; the graph-node hooks
  only swap functions on the late path. Launches into a capturing stream pass straight to the
  original, and `cuGraphLaunch` is not hooked: no launch notes, so `LAUNCHES_AFTER_LAST_SYNC`
  (status only) undercounts under graphs. Deliveries follow application syncs and timers, which
  graphs do not change. Neutrino does not see graph launches at all (its limit, not measured).

## Cells (bpftime host, build `pace-fix-wip` = 3d79fc533, llama-bench `-r 5`)

Items in one pass, order shuffled per pass: `tg:base`, `tg:base-aa`, `tg:base+g`, `tg:base-aa+g`,
`pp:base`, `pp:base+g`, `tg:port-ropek`, `tg:port-ropek+g`, `pp:port-ropek`, `pp:port-ropek+g`,
`tg:port-mmvq`, `tg:port-mmvq+g` (block_sched port on the record stream; `+g` = graphs on; E as
in the pace round). Two passes, g1 and g2.

## Checks (untimed parts in the same runs)

- Graphs used: `tg:base+g` faster than `tg:base` beyond resolution (expected about 67 vs 61.5
  t/s); pp: whether graphs change anything (expected not: prefill batches are not graphed).
- Counts: for each tool, attempts and records exactly equal with graphs on and off; every
  record delivered (`DROP*` 0) with graphs on.
- One extra untimed run of `tg:port-mmvq+g` with the delivery trace: drops, largest pass against
  E/2, the delivery thread's share (graphs on deliver faster records: the pacing change's first
  case beyond gain 1).

## Reported

Per cell, graphs on and off: tokens/s, added microseconds per token against the base of the same
graph setting (first), overhead percent (last). No ruling: this round measures, it changes no
code. Predictions: added µs per token about equal on and off (the probe's work does not depend on
how the launch was issued); overhead percent higher with graphs on (smaller base time per token).
