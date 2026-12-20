# RULES-rf: gpu-maps refactor, layers one and two (2026-12-20)

Goal: tidy gpu-maps without changing what it does (user 12-20: "先做前两层").

- Layer one (host side): split the long delivery functions (snapshot delivery,
  record stream consume, block set-up, drain loop) into their phases; one shared
  helper file for the six copies between the two delivery files (the env reader
  keeps each side's zero rule); store-level accessors for the words the C API
  and the delivery read or write by hand; the hand-written snapshot kernels
  moved unchanged into their own header; the two C record-output wrappers made
  one; dead field and the debug-only env switch removed; misplaced, wrong and
  history comments fixed, plan tags and private paths removed.
- Layer two: the emitters' internal duplicates (record_output's shared
  prologue and counter address, hash_lookup's header test, the (SM, lane) shard
  lines) as helpers.
- Out of scope: device sources and generated *_ptx.h, names (bpftime_ prefixes,
  env names other than the debug switch), the C and host interfaces, the
  behaviour bugs found in the audit (separate commits, if the user wants them).

Base: gpu-maps c22fc05 (code as 01402e2, the submodule bpftime runs at; the two
commits since are docs). First commit: test/emit_golden (63 cases, golden
from c22fc05).

## Kept if all hold (else find the step that changed behaviour and fix it)

- C1 test/emit_golden/run.sh: PASS (identical to the golden from c22fc05),
  after every step.
- C2 the snapshot kernels' PTX text byte-identical before and after the move.
- C3 bpftime built with the refactored submodule: the 71 probe objects' patched
  PTX identical to the w2 dumps (proto/x5 dump-w2, dumpv/*-w2); suites as w2:
  record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 132 of 133
  (the known ptx-failure case).
- C4 gpu-maps test/recwait/build_run.sh: all cases PASS, control CAUGHT;
  test/device_forms/check.py: no differences.
- C5 the C hosts with the refactor's C libraries (builds/gm-rf; before: builds/gm-w2libs, a
  copy of gm-dev at 01402e2): NVBit block_sched (gpu-maps drop mode, the tool of the w2
  round, libraries by LD_LIBRARY_PATH over its RUNPATH) and Neutrino block_sched (port, GMB)
  on hotspot and lud: every record delivered, 0 dropped, as in the w2 round.
- C6 timing (the delivery is CPU code; the GPU text is identical), before vs after
  interleaved, two passes of 3 (the second reversed), clocks checked before every unit:
  NVBit and Neutrino block_sched as in C5; bpftime threadhist (per-thread array) and
  kernelretsnoop (record stream) ports on hotspot and lud (frozen w2-wip vs rf-wip); bpftime
  lud with the minimal probes of the sum array, per-thread array, hash map and record stream
  and the empty probe (run_cum_r1.sh, w2 vs rf, 5 processes per item per pass). Kept if no
  cell is more than 2% slower in both passes.

Amended before any run (12-20): C5 and C6 name the cells and tools above.

Prediction: C1-C5 identical or equal; C6 within the passes' spread (no
GPU-visible change; the delivery's work per pass unchanged).
