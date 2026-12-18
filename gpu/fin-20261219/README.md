# Final timed round: record tools on three hosts, final builds (2026-12-19)

User 12-19 "开始跑". Timed numbers on the final builds (gpu-maps 60ee023 code: pre-waits on all
three hosts, warp-copy scan, NVBit by-value writes) for the record tools across workloads, and
for the paper's pending boxes (the 80 GB trace, the waiting section, Table 4).

Rules written before any run: `RULES-fin.md` (items, procedure, predictions), with two addenda:
after the pre-check (bpftime's finetune segment; backprop's metric) and after passes 1-2 (a
runner error, below). Runners: `run_fin.sh` (passes 0-2), `run_supp.sh` (passes 3-4),
`bt_tg.sh`; medians: `summarize.py` -> `summary.txt`; raw rows `out/fin.tsv`, raw lines
`out/fin-0.log` (pre-check), `out/fin-12.log`, `out/supp-34.log`.

Procedure: pre-check (one run per item, counts read), then two timed passes of 3 samples per
item, the second in reverse order; clocks checked before every sample (cpu5 1728000, GPU
1020000000; never changed). Per item the median of 6 samples. Metrics: the program's own timer
(region ms), llama-bench t/s (llama.cpp generation, 16 tokens on mul_mat_vec_q), process wall
time for the finetune (ftb) and backprop (bp; 0.1 s resolution, read only for counts).

Cells: hot = Rodinia hotspot (1000 iterations), ludi = Rodinia lud, fivf = FAISS IVF,
bp = Rodinia backprop, tgm = llama.cpp generation, ftb = llama.cpp finetune (10 steps),
csg = CUTLASS fp16 GEMM, hots/luds = small hotspot / lud for the memory trace.

## Counts

Every item gave the pre-check's counts in every timed sample: hotspot 29,584,000; lud 5,527,040;
FAISS IVF 1,703,936; backprop 524,280; llama.cpp generation 98,807,808; finetune 30,976; CUTLASS
186,368; bpftime generation 13,021,184; the 80 GB trace 802,665,472; small hotspot trace
11,587,640; small lud trace 2,166,528. No drop in any gpu-maps item with a large stream. Drops
only where the stream is small by design:

| item | stream | delivered | dropped |
|---|---|---:|---:|
| NVBit memory trace, small lud, drop mode | E 262,144 | 1.86-1.96 M | 0.20-0.31 M (9-14%) |
| NVBit memory trace, small lud, wait mode | E 262,144 | 2,166,528 | 0 |
| NVBit memory trace 80 GB, drop mode | E 4,194,304 | 785.9-786.5 M | 16.1-16.8 M (2.0-2.1%) |
| NVBit memory trace 80 GB, wait mode | E 4,194,304 | 802,665,472 | 0 |
| bpftime block_sched, drop mode | E 262,144 | 12.08-12.10 M | 0.92-0.94 M (7.1%) |
| bpftime block_sched, wait mode | E 262,144 | 13,021,184 | 0 |

## NVBit

block_sched (medians; region ms, generation t/s; base = no tool, empty = NVBit's instrumentation
with no storage call, orig = NVBit's own channel, gm = gpu-maps drop mode):

| cell | base | empty | orig | gm | gm vs orig |
|---|---:|---:|---:|---:|---:|
| hotspot | 1,711 ms | 4,520 | 5,977 | 6,131 | +2.6% |
| lud | 56.0 ms | 1,012 | 1,208 | 1,251 | +3.6% |
| FAISS IVF | 1,071 ms | 1,294 | 1,352 | 1,359 | +0.5% |
| llama.cpp generation | 61.5 t/s | 10.7 | 8.36 | 8.30 | -0.8% |

Memory trace (mem_trace; orig = NVBit's channel; gm = drop, gmw = wait-when-full; E 262,144):

| cell | empty | orig | gm | gmw |
|---|---:|---:|---:|---:|
| small hotspot | 960 ms | 5,014 | 4,898 | 4,962 |
| small lud | 476 ms | 1,146 | 975 (drops 9-14%) | 1,021 (no drop) |

The 80 GB trace (mem_trace on llama.cpp generation, 16 tokens, mul_mat_vec_q, 802.7 M records):

| | empty | orig | gm (drop) | gmw (wait) |
|---|---:|---:|---:|---:|
| t/s | 1.324 | 0.184 | 0.235 (drops 2.0-2.1%) | 0.239 (no drop) |

Wait mode on block_sched. Passes 1-2 ran gmw with the tool's default stream (E 32,768; the
runner gave the size only to gm, addendum 2): every record delivered, 1.2 M (lud) to 21 M
(generation) of them through the overflow path; hotspot 9,667 ms, lud 1,892 ms, FAISS IVF
1,380 ms, generation 4.72 t/s. Passes 3-4 (`run_supp.sh`) ran gm and gmw at the same size
(E 8,947,848 after the 1 GB cap), interleaved:

| cell | gm | gmw, same size | gmw vs gm | overflow records |
|---|---:|---:|---:|---:|
| hotspot | 6,166 ms | 7,466 | +21% | 0 |
| lud | 1,271 ms | 1,498 | +18% | 0 |
| FAISS IVF | 1,365 ms | 1,382 | +1.2% | 0 |
| llama.cpp generation | 8.29 t/s | 6.55 | -21% | 0 |

No record took the overflow path, yet wait mode cost up to a fifth. Cause read from the tool's
source (`proto/nvbit/tools/bsx/inject_funcs.cu`), not yet measured apart: `bsx_exit_gm` writes
through `gpu_maps_dev::record_output_words` (the record's words passed by value, the 12-18 fix
that brought gm level with NVBit's channel), while `bsx_exit_gmw` still calls
`record_output_wait(base, geom, ctl, &r)`, the pointer form, which keeps the record in local
memory (the form gm was slow with before 12-18). gpu-maps has no by-value wait-mode write yet.
The memory trace's wait mode, whose records are written word by word already, shows no such
cost (small hotspot 4,962 against 4,898 ms).

## Neutrino

block_sched (stock = Neutrino's own storage, port = gpu-maps):

| cell | base | stock | port | port vs stock |
|---|---:|---:|---:|---:|
| hotspot | 1,708 ms | 2,642 | 2,073 | -21.5% |
| lud | 56.0 ms | 608 | 572 | -5.9% |
| FAISS IVF | 1,071 ms | 1,107 | 1,066 | -3.7% |
| llama.cpp generation | 61.5 t/s | 23.4 | 39.4 | +68% t/s |
| finetune (wall) | 19.5 s | 24.2 | 24.4 | +0.8% (spread 0.8-1.2%) |

## bpftime

kernelretsnoop (orig = bpftime's own ringbuf 1527, which cannot be created for hotspot, lud,
FAISS IVF and backprop; port = the record stream 1534):

| cell | base | orig | port |
|---|---:|---:|---:|
| CUTLASS fp16 GEMM | 1,046 ms | 1,081 | 1,055 |
| finetune (client ms) | 19,550 | 24,240 | 24,460 |
| hotspot | 1,714 ms | - | 1,893 |
| lud | 56.2 ms | - | 398 |
| FAISS IVF | 1,071 ms | - | 1,166 |
| backprop (client ms) | 971 | - | 1,916 |

block_sched on llama.cpp generation (16 tokens, mul_mat_vec_q, 13,021,184 records):

| stream | t/s | delivered |
|---|---:|---:|
| E 67,108,864 (drop mode, nothing to drop) | 39.40 | all |
| E 262,144, drop mode | 39.21 | 92.9% |
| E 262,144, wait-when-full | 38.52 | all |

## Against the predictions

| prediction | result |
|---|---|
| NVBit block_sched gm within 5% of orig on generation | met: 8.30 against 8.36 t/s |
| gm faster than orig on hotspot and lud | not met: gm 2.6% and 3.6% slower |
| gmw within 5% of gm when nothing drops | not met: up to 21% slower; cause above (pointer-form write) |
| 80 GB: gm drops a few %, gmw delivers all within 5% of orig | met and exceeded: gm drops 2.0%; gmw delivers all and is 30% faster than orig |
| Neutrino port faster than stock everywhere; lud below stock | met on hotspot, lud (572 against 608 ms), FAISS IVF, generation; finetune +0.8%, inside the samples' spread |
| bpftime port no slower than orig on CUTLASS and finetune | met on CUTLASS (1,055 against 1,081 ms); finetune +0.9%, inside the spread |
| bpftime hotspot about 1,894 ms | met: 1,893 ms |
| bpftime small wait delivers every record, within 5% of full | met: all 13,021,184, -2.2% |
| same counts as earlier rounds; no drop outside the small streams | met |

## Findings

1. NVBit block_sched's wait-mode write is the pointer form; gpu-maps lacks a by-value wait-mode
   write. Up to 21% of cost with no record overflowing. Not fixed.
2. NVBit block_sched gm is 2.6-3.6% slower than NVBit's own channel on hotspot and lud (level on
   FAISS IVF and generation). Not diagnosed.
3. The runner error (addendum 2) means passes 1-2's NVBit block_sched gmw rows are "small
   stream, wait mode" numbers, kept as such.
