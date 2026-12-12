# gpu_ext's llama.cpp tools on our maps (2026-12-13)

Written before any build or run of this round. User 12-13: "嗯开搞", on the offer: port gpu_ext's
llama.cpp tools to our map types and compare them with their original form on the Orin.

## What is ported

gpu_ext (`refs-untrusted/gpu_ext`, 50a51ad) evaluated three llama.cpp tools in its final runs
(`workloads/llama.cpp/observability_overhead/revision-rq4/results-table1-warp-plt-575-03`); the
other device-side llama files are earlier variants of the same three.
- **threadhist** (`threadhist.bpf.c`): every thread's exit adds 1 to its own slot of a per-thread
  map (`*cnt += 1`, 1502). Port: the map type 1532 (our per-thread array); no other change.
- **kernelretsnoop** (`kernelretsnoop.bpf.c`): lane 0 of each warp writes a 32-B record (warp
  coordinate, block y and z, globaltimer) with `bpf_perf_event_output` into the GPU ringbuf
  (1527, per-thread rings; its runs: 44 entries, `BPFTIME_KERNELRETSNOOP_RING_ENTRIES`). Port: the
  map type 1534 (our record stream), `max_entries` 1, the same value and call; no other change.
- **launchlate** is not ported: one thread per launch runs its probe, and its launch-time queue is
  written by a host uprobe and read by the device, which none of our five maps is for; a port could
  not change a measurable cost.
- In all four programs only the probed kernel's name changes: gpu_ext's rope_norm signature is from
  its llama.cpp; ours is `K_ROPEK` of `tools/pt_common.h`. Sources as copied and the diffs kept.

## Runs

- Build: the current one, R1b (`builds/r1b-c508f10d0`, its own passes and a module cache under
  `proto/gx`). Both forms run on it; the original forms use bpftime's existing maps, unchanged by
  the plan except S2's gate (both forms share it).
- llama-bench TinyLlama Q4_K_M `-r 5`, pp512 and tg128, as the real-tools round;
  `BPFTIME_MAP_GPU_THREAD_COUNT=524288` (gpu_ext's capacity for 512 tokens).
- Loaders: threadhist (both forms) with `tools/pt_loader` (dumps the map at exit); kernelretsnoop
  (both forms) with `srec/pt_loader_srec`, a 10 ms poll as gpu_ext's loader, `PT_REC_SZ=32`; the
  1527 form with 44 entries per ring.
- Items per workload: `base` and `base-aa` (no agent), `empty` (the exit-only empty probe on
  RoPE-K, `srec/bpf/empty_ropek`), `th-orig`, `th-port`, `krs-orig`, `krs-port`. One process each;
  pre-check (read alone), then passes x1 and x2, order shuffled per pass.

## Validity and reading

- rc 0, five samples, the build's own pass path.
- threadhist: the map's sum equals RoPE-K's exits per run (`proto/meas/analyze.py` step0 counts:
  pp 6 x 11,534,336; tg within 5-5 1/64 x 2,883,584).
- kernelretsnoop: the 1534 form's ATTEMPTS equal RoPE-K's warps (the thread count / 32), and its
  delivered records plus counted drops equal ATTEMPTS; the 1527 form's delivered records are
  reported against the same attempts (drops it does not count are the difference).
  The loader's per-record checks assume our record layout and are not read.
- Overhead = (base - item) / base, median of five samples; resolution |base - base-aa| / base; a
  difference counts beyond twice the resolution in both passes.
- The result per tool: orig against port (overhead and, for kernelretsnoop, records delivered).

## Predictions (for honesty, not a rule)

- threadhist on pp: about as `hist` against `histold` on RoPE-K alone (1532 cheaper than 1502).
- kernelretsnoop: 1534 cheaper than 1527 per record on pp (11-28: the 1527 warp-leader form 18.8%
  on pp); on tg the 1527 form loses records when rings fill (11-28 with 16 entries: 3-4%), the 1534
  form counts its drops.
- (Before any run.) The 1527 form's 44 entries per ring are written into its map definition
  (`src/kernelretsnoop.orig.diff`): gpu_ext's loader set them at load time, and this round loads
  both forms with `pt_loader_srec`.
- **Addendum 1 (12-13, after the first pre-check, before any timed run):** the 1527 form could not
  be created ("Unable to allocate map 1527": 524,288 rings x 44 x 32 B, about 740 MB, did not fit
  the default segment). Every agent item now runs with `BPFTIME_SHM_MEMORY_MB=1024` on the server
  and the application (as `rec-current-20261128`), both forms alike; the pre-check is run again
  (`out-pre2.log`). The first pre-check's other items were valid.
- **Addendum 2 (12-13, after pre-check 2, before any timed run):** pre-check 2 showed the 1534 port
  at its default size (one 32,768-record buffer, 64 MB cap) delivering 835,584 of 2,162,688 pp
  records (the rest counted as full) while the 1527 form, with about 740 MB of per-thread rings,
  delivered all. To compare cost at equal delivery, one more item, `krs-port-full`: the same port
  with the stream sized to hold a whole pp run (server `BPFTIME_GPU_REC_MIN_ENTRIES=2162688`,
  `BPFTIME_GPU_REC_MAX_MB=1024`). Valid only if it delivers every attempt. The default-size port
  stays (the out-of-the-box form). Each form's memory is reported from its log lines.
