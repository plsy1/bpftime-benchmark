# X2: the record stream's CPU side and delivery behind a host interface (2026-12-15)

Step X2 of `gpu/extract-plan-20261214`. bpftime b11e1ba0b (the move, frozen `builds/x2-b11e1ba0b`)
and d437edfb1 (three fixes from the review, frozen `builds/x2f-d437edfb1`) on
`proto/map-model-70f7bc1f`. Rules: `RULES-x2.md`, written before the build and the runs.

What moved: the record stream map's area operations (status words, claims, queue positions,
write_entry, batch poll) from `runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.cpp` to
`gpu_maps/store/` (a view over the host's buffer); the delivery (blocks, switch and scan kernels,
consume, schedule, exit) from `nv_gpu_record_stream_agent.cpp/.hpp` to `gpu_maps/deliver/`; both
reach the host only through `gpu_maps/host/gpu_maps_host.h` (C-callable). bpftime keeps the map
object (segment buffer, bpf() semantics, per-record shim) and `recstream_agent::` as forwarders
and installs itself as the host.

| Check | Result |
|---|---|
| C1 moved-lines diff (`out/c1-moved-lines.txt`) | **holds**: every moved function is identical to X1's after the listed call-target renames, except `find_block` and `make_block`, whose key is now the area's address and generation instead of the map object (as designed) |
| C2 flags and binaries | **holds as stated**: the layer's targets compile with `-O2 -g -fPIC -std=gnu++20` as the runtime target; they lack the runtime's `-ftls-model=initial-exec`, `-fno-common` and warning flags (the layer has no thread-local or common symbols). One `state()` and one static per binary (agent, syscall server); a frozen build is still five files |
| C3 patched PTX of the 71 objects against X0 | **holds** on both builds: 71 of 71 byte-identical, every item 0 overrides, 0 patch failures |
| C4 suites | **holds** on both builds: record stream 27/27, other GPU 81/81, `[cuda-no-device]` 1/1, nv_attach 127/128 with only `[ptx-failure]`. Record-stream assertion counts vary run to run (41,282 X1; 41,283 and 41,288 X2; 41,304 at reduced clocks): the reference test draws random rounds |
| C5 status words and records, three cells, against X0 | **holds** on both builds: ATTEMPTS, RESERVED, ENQUEUED, CONSUMED, every DROP_*/LOST_*, EXIT_DELIVERY, STATE equal; records equal (rope tg 90,816, rope pp 720,896, mmvq tg 98,807,808); rope records decode in range; log lines ("... passes, ... records enqueued", block lines) unchanged in text |
| C6 timed, X2 (`x2-b11e1ba0b`) against B2 in the same pass | see below |

## C6

llama-bench tokens/s (median of 5), block_sched port; overhead against the pass's base.

| Pass | Cell | base | X2 | B2 | X2 overhead | B2 overhead | gap (points) | resolution |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| x2a | pp rope | 2,471.76 | 2,444.14 | 2,428.07 | 1.12% | 1.77% | -0.65 | 0.624% |
| x2a | tg rope | 62.93 | 62.43 | 62.34 | 0.79% | 0.93% | -0.14 | 0.111% |
| x2a | tg mmvq | 62.93 | 37.04 | 37.06 | 41.14% | 41.11% | +0.03 | 0.111% |
| x2b | pp rope | 2,478.69 | 2,447.88 | 2,443.85 | 1.24% | 1.41% | -0.17 | 0.402% |
| x2b | tg rope | 62.70 | 62.39 | 62.37 | 0.50% | 0.54% | -0.04 | 0.453% |
| x2b | tg mmvq | 62.70 | 37.05 | 37.34 | 40.90% | 40.45% | +0.449 | 0.453% |
| x2c | tg mmvq | 62.89 | 36.96 | 37.19 | 41.23% | 40.86% | +0.36 | 0.030% |

Every record delivered in every port run (records = attempts, drops 0).

By the rule: rope cells never slower; mmvq slower beyond resolution in no pass of the two (x2b's
gap 0.449 points against 0.453%, from unrounded medians), so C6 holds after two passes. The third
pass (x2c) was run on a misreading of x2b's rounded figures and is outside the rule; it shows X2
0.36 points slower with a base resolution of 0.03%. The base-vs-base-aa resolution is not this
cell's noise: the B2 control itself moved 37.06-37.34 t/s across the passes.

Machine code (`machine-code/`, addresses stripped): the delivery's hot functions differ, all in
X2's favour in instruction count: `consume` 719 -> 568 instructions, `launch` 141 -> 118,
`drain_loop` 608 -> 481; the same 29 / 8 calls; the fewer loads are the boost offset-pointer
arithmetic of the segment buffer, which the view replaces by a plain pointer. Nothing in the
delivery's code explains a slowdown; what remains is placement or run spread. Not resolved.

## Fixes after the review (d437edfb1)

- The layer's log macro never throws (it is used in catch handlers and in "never throws" paths;
  spdlog used to swallow failures).
- A block's view is allocated before its registration record, so a registered record never has a
  null view.
- The host is installed on the consumer's claim and the batch poll too: a reader process that
  neither made the map nor a block now logs the store's diagnostics.
C3-C5 were rerun on the fixed build (`out/out-x2f.log`); no timing (no fix is on the delivery's
path). A first rerun ran at reset clocks after a reboot at about 09:00 (the runner refused the
timed parts; two host-call timing tests failed); clocks were restored with `jetson_clocks` and the
rerun repeated.

## Decision

Kept (user 12-15: "保留"). bpftime b11e1ba0b + d437edfb1; build-cuda is the fixed build.
