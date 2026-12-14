# Neutrino as a baseline: block_sched on llama.cpp (2026-12-14)

Rules: `RULES-nb.md` (written before the runs; addenda A1 and A2 before the timed passes).
Neutrino (open-neutrino 4a82cd2) with the smoke test's patches plus a fourth (A2), all in
`patches/`; our side on R2 (`builds/r2-4cdabd4c6`). Same tool on both: per warp and launch one
16-B record {start, elapsed, smid}; Neutrino's own built-in `block_sched`, ours `pt_bs.bpf.c`
(start in a thread-local map (1530), records into a record stream (1534)). llama-bench TinyLlama
Q4_K_M `-r 5`, CUDA graphs off for every item (Neutrino does not hook graph launches). Passes n1
and n2, every item valid (rc 0, five samples, clocks fixed); `analysis.txt`.

## Result

| Kernel, workload | Launches per run | Neutrino | Ours | Records |
|---|---:|---:|---:|---|
| rope_norm, tg128 | 22 per token | 26.12 / 26.09% | **0.62 / 0.55%** | equal, all delivered (451,264 per process) |
| rope_norm, pp512 | 22 per test | 4.46 / 4.11% | **2.11 / 2.03%** | equal, all delivered (2,162,688) |
| mul_mat_vec_q (Q4_K), tg128 | 55 per token | 62.88 / 62.70% | 31.64 / 31.86% | Neutrino all 490,975,232; ours delivered 234.8M, **dropped 256.2M (52%)** |

Overhead = 1 - t/s of the item / t/s of the same pass's base. Resolution (|base - base-aa|):
tg 0.42 / 0.24%, pp 0.04 / 0.03%. rope_norm: ours cheaper beyond resolution in both passes,
on both workloads.

Extra time per probed launch (from the overheads; pp: 22 launches per 512-token test):

| Cell | Records per launch | Neutrino | Ours |
|---|---:|---:|---:|
| rope_norm tg | 32 | 255-256 µs | about 4 µs (overhead near the resolution) |
| rope_norm pp | 16,384 | about 440 µs | about 200 µs |
| mmvq tg | about 13,900 | 486-491 µs | 134-135 µs, with half the records dropped |

Read as a fixed cost per launch plus a cost per record: Neutrino pays about 250 µs per launch
whatever it records (sync, copy, file), we pay almost nothing fixed; per record both cost about
10-15 ns. Hence 40x apart on tg rope (32 records per launch) and 2x on pp rope (16,384). This
reading fits the three cells; it is not measured separately.

**mmvq is not an equal-output comparison** (A1): at about 766k records per token (12 MB), 52%
of our records were dropped as stream-full at reservation (`DROP_FULL`; enqueued = consumed, so
nothing was lost after reservation). The stream held 8,947,848 entries (a 429 MB block). The cause
is not separated: the consumer, the delivery pacing, or the scan (R2 caps it at 128 blocks) are
all candidates; A2's sentence about the loader's 74 s of polling is wrong as a cause (that sum is
mostly the 10 ms idle waits of 7,261 polls, 9 of which returned records). Where the 31.7% goes is
not separated either. Neutrino copies every record because it stops the GPU after each launch.

## Checks

- Neutrino: result files = probed launches (132 pp, 14,102 tg rope, 35,255 tg mmvq per
  process); every file's size matches grid x warps x 16 B; sampled records (first, middle, last
  file of each item) all with start > 0, elapsed > 0, smid < 8 (the device's SM count).
- Ours: records + drops = attempts = Neutrino's record count for the same cell; faults 0.
  Content: one extra untimed tg rope run with every record dumped (`PT_REC_RAW`): all 90,816
  records with start > 0, elapsed 448-2,848 ns (median 576), smid < 8; grouped by start they form
  launches of 32 records (one per warp), as Neutrino's files. The timed passes count only.
- Launch counts match the workload: rope 22 x (5 x 128 + 1) = 14,102; mmvq 55 x 641 = 35,255.

## Predictions (RULES-nb.md) against the result

| Prediction | Result |
|---|---|
| Neutrino rope tg 25-35% | held (26.1%) |
| Neutrino rope pp under 1% | missed: 4.1-4.5% (a pp launch copies 16,384 records; about 0.44 ms per launch) |
| ours rope tg 0.5-2% | held (0.55-0.62%) |
| ours rope pp under 1% | missed: 2.0-2.1% |
| Neutrino mmvq tg over 50% | held (62.7-62.9%) |
| ours mmvq tg 5-20% | missed: 31.6-31.9%, with 52% of records dropped |
| equal record counts | held where both deliver everything (rope); mmvq attempts equal, delivery not |

## Neutrino fixes this round needed (on top of the smoke test's three)

- A2: cudart launches with the CUkernel handle; when llama.cpp also asks for the kernel's
  CUfunction (cuKernelGetFunction), stock Neutrino moved the binary's key to the CUfunction and
  later launches ran unprobed ("can't-find"). Patch: keep both keys. Without it Neutrino probed no
  mmvq launch (pre2).
- Neutrino's `-k` filter is applied in its Python step: every other kernel's first launch still
  forks Python once ("python failed" = filtered out), in the untimed warm-up.

## Not covered

Graphs on (Neutrino cannot), one probed kernel per item, one tool. mmvq's cost split on our side.
Neutrino's time units are SM cycles (`%clock64`), ours ns (globaltimer); its lane and SM ids are
inline PTX, ours bpftime helper calls; both are part of each system.
