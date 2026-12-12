# gpu_ext's llama.cpp tools on our maps (2026-12-13)

User 12-13: "嗯开搞", on the offer to port gpu_ext's llama.cpp tools to our map types and compare
them with their original form. Rules written before any run: `RULES-gx.md` (addenda 1 and 2
before the timed passes).

## Outcome (overhead against llama-bench without the agent; passes x1 / x2; build R1b)

| tool | workload | gpu_ext's form | on our maps | verdict |
|---|---|---:|---:|---|
| threadhist (per-thread map 1502 -> our per-thread array 1532) | pp512 | 24.84 / 24.98% | **0.74 / 0.84%** | cheaper in both passes (-24.1 points) |
| | tg128 | 0.65 / 0.70% | 0.27 / 0.54% | cheaper in both passes |
| kernelretsnoop (GPU ringbuf 1527 -> our record stream 1534), stream at its default size | pp512 | 18.57 / 18.68%, every record delivered | **5.82 / 5.56%**, 37-49% delivered, the rest counted as dropped | cheaper in both passes |
| | tg128 | 2.31 / 1.93%, every record delivered | **0.88 / 0.89%**, every record delivered | cheaper in both passes |
| kernelretsnoop, stream sized for a whole pp run | pp512 | (as above) | **7.71 / 7.37%**, every record delivered | cheaper in both passes (-10.9 / -11.3) |
| | tg128 | (as above) | 6.91 / 6.74%, every record delivered | **dearer in both passes (+4.6 / +4.8)** |

- 32 of 32 timed items valid (rc, five samples, the build's own passes), clocks fixed. threadhist's
  map sums equal RoPE-K's exits on both forms (pp 69,206,016; tg 14,440,448); kernelretsnoop's
  1534 forms: ATTEMPTS equal RoPE-K's warps (pp 2,162,688; tg 451,264), delivered plus counted
  drops equal ATTEMPTS. The 1527 form delivered every record (its drops are not counted).
- Memory: the 1527 form's rings for 524,288 threads x 44 x 32 B, about 740 MB (it needed a 1 GiB
  segment); the 1534 stream 2.6 MB at its default size, 173 MB sized for a whole pp run.
- **What carries over:** gpu_ext's tools run on our maps with two-line changes (the map type,
  and for kernelretsnoop `max_entries` 1); `bpf_map_lookup_elem` and `bpf_perf_event_output` stay
  as written. Only the probed kernel's name differs, for our llama.cpp build.

## Caveats

- **The stream's size matters both ways.** At its default size the stream drops most pp records
  (counted) and is cheapest; sized to hold a whole pp run it delivers everything on pp at 7.4-7.7%,
  but on tg it costs 6.7-6.9% against 0.9% at the default size and 1.9-2.3% for gpu_ext's rings.
  Why a larger stream costs more on tg (many more deliveries per run than pp) was not looked into.
- Only threadhist and kernelretsnoop are ported. launchlate is not: one thread per launch runs its
  probe, and its launch-time queue is written by a host uprobe and read by the device, which none
  of our maps is for (`RULES-gx.md`).
- The 1527 ring size (44 entries) was set in the map definition, as gpu_ext's loader set it at
  load time; both forms were loaded with our loaders (`pt_loader`, `pt_loader_srec`), not gpu_ext's.
- Orin with unified memory; gpu_ext's own numbers are from an RTX 5090 (its 18.8%-like warp-leader
  cost on pp here matches `rec-current-20261128`).

## Files

- `RULES-gx.md`; `src/` (gpu_ext's two programs as copied, `*.orig` with our kernel name, `*.port`,
  and the diffs; GPL as their source); `scripts/build_gx.sh`, `run_gx.sh`, `analyze_gx.py`.
- `out/`: `analysis.txt` (x1, x2), `out-x1.log`, `out-x2.log`, `out-pre*.log`.
