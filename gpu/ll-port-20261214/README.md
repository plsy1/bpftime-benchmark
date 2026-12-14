# launchlate on our maps, pairing moved to the CPU (2026-12-14)

User 12-14: "那就按反过来的做法移植 launchlate 试试". gpu_ext's launchlate needs a CPU-written,
GPU-read queue (none of our five maps); the port lets the GPU only record each start (record
stream 1534) and pairs on the CPU. Rules before any run: `RULES-ll.md` (addenda A1-A3, each
written before the timed passes). Build R2 (`builds/r2-4cdabd4c6`); llama-bench TinyLlama Q4_K_M
`-r 5`; CUDA graphs off for every item (A3).

## Result (overhead against base, passes l1 / l2; all 20 items valid, every pairing gate met)

| workload | up-only (uprobe alone) | ll-orig (gpu_ext's form) | **ll-port** | port - orig |
|---|---:|---:|---:|---|
| pp512 | 0.08 / 0.51% | 0.84 / 1.38% | **0.88 / 0.76%** | within resolution |
| tg128 | -0.42 / -0.09% | 1.40 / 1.96% | **0.60 / 0.84%** | cheaper in both passes (-0.80 / -1.12 points) |

Resolution |base - base-aa|: pp 0.048 / 0.698%, tg 0.199 / 0.388%.

| workload | launches per process | ll-orig histogram (bins 3-7: 10 us ... 1 s) | ll-port histogram | ll-port median |
|---|---:|---|---|---:|
| pp512 | 132 host = 132 device | 0, 1, 6, 59, 66 (both passes) | 0, 1, 6, 59, 66 (both passes) | 100.5-100.7 ms |
| tg128 | 14,102 host = 14,102 device | 640, 644-647, 11,536-11,539, 1,278-1,279 | 640, 679-697, 12,101-12,107, 658-682 | 5.07-5.11 ms |

- **The port runs on our maps and gives the same answer:** every launch paired (host = device =
  the expected count, no negative difference, no order violation), the same histogram on pp, and
  on tg the same bins with about 600 of 14,102 samples on the other side of the 10 ms boundary.
- **On tg the port is cheaper than gpu_ext's form** by 0.8-1.1 points. ll-orig's cost is its
  host-shared queue (1513): its uprobe does three lookups, an atomic add and an update on it per
  launch, its device probe reads and writes it from the GPU; the port's halves are one CPU ring
  output and one record-stream record. Which half carries the difference was not separated.
- up-only ran faster than base in three of four measurements, so base is not a clean zero for the
  agent items: the port's device half costs about 0.9-1.0 points over up-only on tg.
- Pairing by order mis-pairs every later launch after one lost record on either side; the gate
  (host = device = expected) is what makes the pairs trustworthy, and it held in every item.
- **The tg histograms differ in the same direction as the cost** (ll-orig has about 600 more
  samples above 10 ms, in both passes): possibly its higher cost deepens the launch queue it
  measures. Not tested.

## What it took to run gpu_ext's form here (A1-A3)

| finding | change (both forms alike) |
|---|---|
| The rope_norm host stub is inlined; its out-of-line copy is never called. Gum refuses `__cudaLaunchKernel@plt` (`GUM_ATTACH_WRONG_SIGNATURE`). | The uprobe attaches at `cudaLaunchKernel` in libcudart (`__cudaLaunchKernel` tail-calls it, arg 0 unchanged), the function gpu_ext's PLT entry reaches. |
| gpu_ext's loader finds the target in the binary's x86-64 PLT. | Our loader writes `host_target` from the victim's `/proc/<pid>/maps` (libcudart base + 0x77ff8, libggml-cuda base + 0x3b80330); the BPF arithmetic is gpu_ext's. |
| CUDA 13 passes the stub's kernel handle (its static `__handle`), not the stub's address, as arg 0. | The filter reads `__handle` once (`bpf_probe_read_user`), keeps it in `host_target.handle`, compares arg 0 with it. |
| globaltimer is CLOCK_MONOTONIC_RAW + constant here, not REALTIME (gpu_ext's calibration); MONOTONIC is slewed about 67 us/s by timesyncd. | The loader writes `clock_offset = (RAW - MONOTONIC)(now) + C` every 10 ms; C from `gtcal r` (stable within 2 us over the round). |
| This llama.cpp replays CUDA graphs without recapture on pp and tg: 44 host hits against 132 / 14,102 device starts. | `GGML_CUDA_DISABLE_GRAPHS=1` for every item, base included (base tg 67.9 -> 62.5-63.0 t/s). |

ll-orig's BPF diff from gpu_ext's: the kernel name and A2's handle filter (`src/launchlate.orig.diff`).
With graphs on, launchlate (either form) only sees the capture launches: with these changes the
tool measures launch latency only when the application launches each kernel itself.

## Predictions against results

| prediction | result |
|---|---|
| up-only, ll-orig, ll-port within resolution of each other, each within about 1% of base | pp: yes (port vs orig within); tg: ll-orig 1.4-2.0%, ll-port cheaper than ll-orig in both passes, both dearer than up-only |
| pp latencies 10-100 us or above | 1 ms - 1 s, median 100 ms (llama-bench enqueues the whole 512-token forward ahead) |
| tg latencies 1-100 us | mostly 1-10 ms, median 5.1 ms (the CPU runs ahead of the GPU by a third of a token) |

## Files

`RULES-ll.md`; `analysis.txt` (`scripts/analyze_ll.py out/l1-* out/l2-*`); `src/` (gpu_ext's
`launchlate.gpu_ext.bpf.c` and loader as copied from `refs-untrusted/gpu_ext` 50a51ad, GPL;
`launchlate.orig.bpf.c`, `launchlate.port.bpf.c`, `uponly.bpf.c`, diffs); `scripts/` (build, run,
analysis, `pt_loader_ll.c`, `clk/` the clock tools, `dbg/` the func_ip probe); `out/` (driver logs
and each agent run's `ll.json` and `meta.txt` for the pre-checks llpre-llpre4 and passes l1, l2;
`dbg/` the two debug runs).
