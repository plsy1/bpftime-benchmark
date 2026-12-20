# gpu-maps refactor, layers one and two (2026-12-20)

Rules: [RULES-rf.md](RULES-rf.md) (written before the runs; C5 and C6 amended before any run).
gpu-maps c22fc05 (code of 01402e2) -> 8c92dfc, seven commits; bpftime's submodule moved to it.

**Kept by the rule as written. Decision: kept (user 12-20: "保留并推送").**

## What changed (no behaviour change)

| | before | after |
|---|---|---|
| snapshot delivery (`deliver/model_deliver.cpp`) | 1,521 lines; `deliver_locked` 273 lines, the due rule and bookkeeping written twice | 1,188 lines; `deliver_array`, `read_hash`, `deliver_hash` and one `schedule` type; the three kernels unchanged in `model_snapshot_ptx.h` |
| record stream delivery (`deliver/recstream_deliver.cpp`) | 1,434 lines in one file; `consume` 192, `make_block` 173 lines | 918 lines + `recstream_wait.cpp` (wait-when-full channel, 329) + `recstream_trace.cpp` (per-pass trace, 117) + `prewait.cpp` (57); `consume` split into `enqueue_job`, `take_deltas`, `store_status`, `note_pass`; `make_block`'s checks, block words and registration separate |
| copies between the two delivery files | clock, env reader, context scope, shard count, own-stream wait (each twice) | once, in `deliver_common.hpp` (the env reader keeps each side's zero rule) |
| words read or written past the store | C API: map header word by word, DELIVERIES at a hand-computed offset; delivery: the overflow queue's positions | `area_view::format`, `acquire_status`, `overflow_producer_position` / `overflow_consumer_position` / `publish_overflow_entries` |
| emitters | record_output's prologue and counter address, hash_lookup's header test, the (SM, lane) shard lines each written twice; two identical C wrappers | helpers; one C wrapper body |
| removed | | unread field `last_change_ns`; the debug-only `GPU_MAPS_RECWAIT_DEBUG` and its log lines |
| comments | plan tags, private results paths and "moved from bpftime" history in about 20 files; a few misplaced or wrong | removed or rewritten (comment-only in the device sources and layout headers: the code with comments stripped is unchanged) |
| new test | | `test/emit_golden`: 63 cases, every emitter's text over its branches against a golden copy |

Longest host-side functions now: the emitter `record_output` (125 lines, most of it the PTX
text of its two modes), `make_block` (112, a third of it the refusal path), the hash mirror's
`apply_delivery` (92, not touched); the deliveries' others are 80 lines or fewer.

## Checks

| | result |
|---|---|
| C1 emitter text (`test/emit_golden`, golden from c22fc05) | PASS after every commit |
| C2 the snapshot kernels' text | identical (2 of 2 raw strings) |
| C3 bpftime: 71 probe objects' patched PTX | 71 of 71 identical to w2 |
| C3 bpftime suites | record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 132 of 133 (the known `[ptx-failure]` case), as w2 |
| C4 gpu-maps wait-mode suite | 10 cases PASS, control CAUGHT |
| C4 device forms (`check.py`) | 8 cases, 0 threads differ |
| C5 counts, before and after | NVBit and Neutrino block_sched, bpftime kernelretsnoop: every record delivered (hotspot 29,584,000; lud 5,527,040), 0 dropped; bpftime threadhist sums identical (hotspot 946,688,000; lud 176,865,280) |

## Timing (C6)

Two passes of 3 (minimal probes: 5 per item), the second reversed, before and after
interleaved, clocks checked before every unit. Region ms (minimal probes: lud's time), median
of all samples; after vs before in each pass.

| host and tool | cell | before | after | after vs before | pass 1 | pass 2 |
|---|---|---:|---:|---:|---:|---:|
| NVBit block_sched | hotspot | 6,192 | 6,186 | -0.1% | -1.9% | +2.4% |
| NVBit block_sched | lud | 1,254 | 1,251 | -0.3% | +0.2% | -0.5% |
| Neutrino block_sched | hotspot | 2,096 | 2,082 | -0.7% | +0.1% | -0.7% |
| Neutrino block_sched | lud | 563 | 571 | +1.4% | -0.1% | +3.2% |
| bpftime threadhist | hotspot | 1,728 | 1,728 | +0.0% | +0.0% | +0.0% |
| bpftime threadhist | lud | 83.9 | 84.0 | +0.1% | -0.1% | +0.2% |
| bpftime kernelretsnoop | hotspot | 1,887 | 1,889 | +0.1% | -0.1% | +0.6% |
| bpftime kernelretsnoop | lud | 410 | 410 | -0.1% | -0.2% | +0.0% |
| bpftime, empty probe | lud | 56.6 | 56.6 | 0.0% | +0.1% | -0.1% |
| bpftime, sum array probe | lud | 58.9 | 59.0 | +0.2% | +0.4% | +0.1% |
| bpftime, per-thread array probe | lud | 84.0 | 83.9 | -0.1% | -0.1% | -0.0% |
| bpftime, hash map probe | lud | 73.1 | 73.2 | +0.1% | +0.2% | +0.1% |
| bpftime, record stream probe | lud | 70.8 | 70.9 | +0.1% | -0.0% | +0.2% |

Neutrino lud's +3.2% in pass 2 (after 578-601 ms, before 563-570) against level in pass 1:
five more alternating pairs afterwards gave before 576.8, after 569.7 ms (-1.2%;
`out/ne-ludi-extra.log`). Not part of the rule's verdict.

## Against the rules

| | result |
|---|---|
| C1-C5 | met |
| C6: no cell more than 2% slower in both passes | met (worst cell's better pass: +0.1%) |
| prediction: C1-C5 identical or equal | met |
| prediction: C6 within the passes' spread | met |

## Files

- `RULES-rf.md`, `build_check.sh` (C3, C4), `run_rf.sh` (C5, C6 three hosts), `run_all.sh`
  (the passes; the minimal probes by `proto/x5/run_cum_r1.sh`)
- `out/`: `out-build-check.log`, the suites' logs, `recwait.log`, `device_forms.log`, `rf.tsv`,
  `rf-{0,1,2}.log`, `cum-{1,2}.log`, `ne-ludi-extra.log`, `analysis.txt`
