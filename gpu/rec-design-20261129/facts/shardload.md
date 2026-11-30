# Shard load under five shard keys, from data that already exists (reader "shardload", 2026-11-29)

Scope: how records would load each shard under the keys (SM) = 8 shards, (SM, lane) = 256,
(SM, warp slot) = 384, lane slot = (SM, warp slot, lane) = 12,288, and one global ring. No GPU run,
nothing built, no git ref touched. Everything below comes from one script,
`/home/jetson/src/bpftime-gpu-work/proto/recdesign/analyze_shardload.py` (run as `python3 -I
analyze_shardload.py`, CPU only, about 4 s; `ps` showed no benchmark running before each run). Its
complete output is section C (text and numbers unchanged, layout adapted). Section A is the short answer, section B the method and the
assumptions, section D what the tables do and do not show, section E the gaps, section F what follows
for a design (all of F is inference and is marked so).

Names used here: "warp slot" = the value of `%warpid` (0..47 on this board) as the probe recorded it;
"lane slot" = (SM, warp slot, lane); "position" = one SM's group of 16 consecutive warp slots (0-15,
16-31, 32-47), the unit one rms_norm block occupies; "even spread" = records divided equally over the
shards that can receive them; "first occupant / second occupant" = the first and the second block that
report the same position inside one launch.

## A. Short answers

All "measured" figures are from the raw p32 run (rms_norm, exit probe, every thread, 16-B records,
4,233,216 records, 270 launches) and are taken under today's 1527 write, which stretches a launch from
4.6-12.9 us (census, no agent) to 622-834 us. Tables: section C.

**A.1 Load per shard, measured p32 (C.1a, C.1b).** One launch of 16,384 threads:

| shard key | shards used (every thread / lane 0) | records per shard per launch, every thread (min / median / max) | lane 0 (min / median / max) | busiest over median | busiest over even spread | most in any 1 ms (every thread / lane 0) | most in any 10 ms (every thread / lane 0) |
|---|---:|---:|---:|---:|---:|---:|---:|
| (SM) | 8 / 8 | 1,536 / 2,048 / 3,072 | 48 / 64 / 96 | 1.50 | 1.50 | 3,072 / 96 | 18,432 / 576 |
| (SM, lane) | 256 / 8 | 48 / 64 / 96 | 48 / 64 / 96 | 1.50 | 1.50 | 96 / 96 | 576 / 576 |
| (SM, warp slot) | 384 / 384 | 32 / 32 / 64 | 1 / 1 / 2 | 2.00 | 1.50 | 64 / 2 | 512 / 16 |
| lane slot | 12,288 / 384 | 1 / 1 / 2 | 1 / 1 / 2 | 2.00 | 1.50 | 2 / 2 | 16 / 16 |
| global | 1 / 1 | 16,384 | 512 | 1.00 | 1.00 | 20,448 / 639 | 128,000 / 4,000 |

Ring capacity per shard for zero drops in that run (records): drain between launches = the max column
of "per launch" (3,072 / 96 / 64 / 2 / 16,384 every thread; 96 / 96 / 2 / 2 / 512 lane 0); drain every
1 ms: the same except global 20,448 (639); drain every 10 ms: 18,432 / 576 / 512 / 16 / 128,000 (lane 0:
576 / 576 / 16 / 16 / 4,000). In payload bytes over all used shards, every thread: 393,216 B for every
sharded key against 262,144 B for the global ring when drained between launches; 2,359,296 to
3,145,728 B against 2,048,000 B at 10 ms (C.1a, last table).

The unevenness is structural, not noise: a 16,384-thread launch is 32 blocks of 16 warps on 24
positions, so in every one of the 258 launches exactly 8 positions host two blocks (C.0b); 1,954 of the
2,064 second occupants sat in warp slots 0-15. Those slots receive 64 records per launch and the rest
32, which is the 2.00 over the median and the 1.9 over the run's median slot that the rec-current
README reports (`R/rec-current-20261128/README.md:236`).

**A.2 Writers at once (C.2).** All 32 lanes of a warp carried one identical timestamp and one identical
(SM, warp slot) in 132,288 of 132,288 warps, so for the keys without the lane ((SM), (SM, warp slot),
global) 32 writers arrive at one shard in the same 32-ns timer tick; for (SM, lane) and lane slot it is
1; for lane-0 records it is 1 under every key. Distinct warps arriving at one shard within 1 us / 10 us
(max): (SM) and (SM, lane) 16 / 35; global 128 / 259; (SM, warp slot) and lane slot 1 / 1. Two different
warps never reported the same (SM, warp slot) closer than 471.8 us (576.1 us inside one launch). The
timestamp is the timer read before the helper call, so it shows arrivals, not how long writes overlap
(D.2).

**A.3 Slots do not repeat (C.3).** The warp slot is not a function of the thread index: every thread
index used at least 4 distinct (SM, warp slot) values over its 258-270 launches (median 4, max 57), and
between two consecutive launches the same thread index changed (SM, warp slot) in 3,415,040 of
4,216,832 pairs (81.0%) and changed SM in 929,792 (22.0%). Blocks 0-23 kept one position in all 258
launches but their warps moved among 4 slots inside it; blocks 24-31 used 8-17 different positions.
[inferred] Per-thread order across launches therefore does not survive any key that contains a
hardware position; of the five keys only the global ring keeps one thread's records in one shard.

**A.4 RoPE-K pp512 and mul_mat_vec_q tg128 (C.4, C.4m).** Largest launch, per shard, even spread
[estimate], and scaled by p32's per-launch ratio of 1.50 [estimate]:

| kernel, rate | launch total | (SM): even / scaled | (SM, lane) | (SM, warp slot) | lane slot | global |
|---|---:|---:|---:|---:|---:|---:|
| RoPE-K, every thread | 524,288 | 65,536 / 98,304 | 2,048 / 3,072 | 1,365.3 / 2,048 | 42.7 / 64 | 524,288 |
| RoPE-K, lane 0 | 16,384 | 2,048 / 3,072 | 2,048 / 3,072 (8 shards) | 42.7 / 64 | 42.7 / 64 (384 shards) | 16,384 |
| mul_mat_vec_q, every thread, over the 288 warp slots seen in use | 720,896 | 90,112 / 135,168 | 2,816 / 4,224 | 2,503.1 / 3,755 | 78.2 / 118 (9,216 lane slots) | 720,896 |
| the same over all 384 warp slots | 720,896 | 90,112 / 135,168 | 2,816 / 4,224 | 1,877.3 / 2,816 | 58.7 / 88 | 720,896 |
| mul_mat_vec_q, lane 0, over the 288 warp slots seen in use | 22,528 | 2,816 / 4,224 | 2,816 / 4,224 (8 shards) | 78.2 / 118 | 78.2 / 118 (288 shards) | 22,528 |
| the same over all 384 warp slots | 22,528 | 2,816 / 4,224 | 2,816 / 4,224 (8 shards) | 58.7 / 88 | 58.7 / 88 (384 shards) | 22,528 |

Two measured facts qualify these estimates (C.1c): (a) the RoPE-K lane-0 record runs delivered at most
271,448 records to one SM and 5,836 to one warp slot over 132 launches, so some launch gave one SM at
least 2,057 and one slot at least 45: a ring sized to the even spread (2,048 / 43) is certain to drop;
over the whole run the busiest slot was 1.036 times the mean slot and the busiest SM 1.004 times, far
below p32's 1.495 / 1.011; (b) mul_mat_vec_q used only 288 of the 384 warp slots in all four tg record
runs, so its even spread per used slot is 78.2 (lane 0) and 2,503.1 (every thread), not 58.7 / 1,877.3;
the table gives both. mul_mat_vec_q has two launch sizes (4,224 launches of 262,144 threads, 2,816 of
720,896); the table is the larger one, the smaller one is 0.36 times it (C.4, third table).

Memory for zero drops on RoPE-K lane 0, payload only, one launch's burst (C.4m): the global ring
256 KiB at 16 B and 512 KiB at 32 B (doubled for a switched buffer 512 / 1,024 KiB); any sharded key at
the even spread 256-258 KiB (16 B), at 1.50 times 384 KiB (16 B) and 768 KiB (32 B), doubled 768 /
1,536 KiB; (SM) rounded to a power of two 512 KiB (16 B). If every shard the key defines is sized like
the lane-0 shards, (SM, lane) needs 8,192-16,384 KiB and lane slot 8,256-12,288 KiB at 16 B, because
lane-0 records reach 8 of 256 and 384 of 12,288 shards.

## B. Method and assumptions

### B.1 Inputs

| input | path | what it is |
|---|---|---|
| raw records | `/home/jetson/src/bpftime-gpu-work/runs/rec-pre2-20261128-220421-raw-p32.raw` (67,731,456 B; sha256 starts `5ae8d1050a5848c7`) | item `raw:p32` of the rec-current round: `run_rec.sh:129-130` (`THR=16384; ARGS="-p 32 -n 0"; OBJ=r_rec_288`), `PT_REC_RAW` set at `run_rec.sh:135`; object built at `build_rec.sh:30` (`mk r_rec_288 RMS REC -DREC_MAX=288`). Run directory with `meta.txt`, `rec.json`: `/home/jetson/src/bpftime-gpu-work/runs/rec-pre2-20261128-220421-raw-p32/` (copy without the raw file: `/home/jetson/src/results/gpu/rec-current-20261128/runs/rec-pre2-20261128-220421-raw-p32/`). The raw file itself is not in the results tree (`R/rec-current-20261128/README.md:278`). |
| record layout | `/home/jetson/src/bpftime-gpu-work/proto/rec/pt_rec.bpf.c:112-115` | word 0 = tid, SM << 32, warp slot << 40, lane << 48, kernel << 56; word 1 = `bpf_get_globaltimer()`. The lane filter of the lane-0 probes is at `:99-103`; the helper call is at `:131`, after the timer read at `:115`. |
| where the ids come from | `/home/jetson/src/bpftime-proto-70f7/attach/nv_attach_impl/trampoline_ptx.h:2509` (`mov.u32 %r1, %warpid;`, helper 510), `trampoline/default_trampoline.cu:676-678` | the warp slot is `%warpid` read at the probe |
| run totals of the other record runs | `rec.json` in `/home/jetson/src/bpftime-gpu-work/runs/<run>/` (same files under `/home/jetson/src/results/gpu/rec-current-20261128/runs/<run>/`); written by `pt_loader_rec.c:375-389` from the counters at `:99-101` | `per_sm`, `slots_used`, `max_per_slot`: totals over the whole process, no per-launch data |
| census | `/home/jetson/src/bpftime-gpu-work/llama/census/{pp32,pp512,tg128}-graph.sqlite`, table `CUPTI_ACTIVITY_KIND_KERNEL` joined to `StringIds` on `mangledName` (the query of `proto/rec/analyze_rec_demand.py:29-31`, plus grid, block and register columns) | llama.cpp without the agent, one repetition: start, end, grid and block of every launch |

Earlier analysis this builds on: `proto/rec/analyze_rec_raw.py` (per-SM and per-slot window peaks of the
same raw file) and `proto/rec/analyze_rec_demand.py` (even-spread demand from the census), outputs in
`R/rec-current-20261128/analysis-raw.txt` and `analysis-demand.txt`, summarised in
`R/rec-current-20261128/README.md:226-250`. This report reproduces their figures where they overlap
(SM and warp slot window peaks; census peaks) and adds the per-launch view, the other keys, the lane-0
subset, contention, slot repetition and memory.

### B.2 How launches are identified

By the kernel's launch structure, not by gaps in time. Each launch gives every thread index exactly one
record, the final drain delivered the rings in thread order, and time increases within one thread index
(checked: C.0). So the n-th record of a thread index belongs to the n-th launch that contained that
thread index. Thread indices 512..16383 have 258 records each and 0..511 have 270: 258 launches of
16,384 threads and 12 of 512 threads (one block). Which of a low thread index's 270 records belong to
512-thread launches is decided by time against the intervals of the 258 large launches; all 512 low
thread indices agree (launches 43, 44, 88, 89, ... 268, 269). Checks that passed: every launch has
16,384 or 512 records, each thread index at most once per launch; the launches' intervals (first to
last record) are disjoint and ordered; 270 = 6 x 45, and each group of 45 has the sizes of the census's
45 rms_norm launches in the same order (43 x 16,384 then 2 x 512). The 6 groups are llama-bench's runs
(`-r 5` plus one more, the warm-up [inferred]; `R/rec-current-20261128/README.md:103` gives 705,536
attempts per timed run and 6 x 705,536 = 4,233,216).

Time gaps cannot do this: a large launch spans 622-834 us and its records come in three clusters (C.0b),
so a gap threshold of 50 us finds 715 "bursts" (the figure in `analysis-raw.txt`), 300 us finds 376 and
1 ms finds 9, never 270.

### B.3 Definitions

- Shard index: (SM) = sm; (SM, lane) = sm * 32 + lane; (SM, warp slot) = sm * 48 + slot; lane slot =
  (sm * 48 + slot) * 32 + lane; global = 0. Lane-0 subset = the records with lane == 0 of the
  every-thread run (lane == tid % 32 in every record).
- "Records per shard per launch": for each of the 258 large launches and each shard, the number of
  records; min / median / max over all (launch, shard) pairs with at least one record, and again with
  empty shards counted as 0 (the two agree here because every shard that is used at all is used in
  every large launch).
- "Most in any 1 ms / 10 ms": for each shard, the largest number of its records whose timestamps fall
  in one window [x, x + w); reported for the busiest shard and the median shard.
- "Busiest over even spread": the busiest shard's figure divided by (the whole GPU's figure / shards
  used).
- Capacity for zero drops: drain between launches = the largest count any shard receives in one
  launch; drain every 1 ms or 10 ms = max(that, the window peak), because the brief rules out a drain
  inside a launch.
- A warp = (launch, thread index // 32); its time = the smallest timestamp of its lanes (all 32 are
  equal, C.0b).

### B.4 Assumptions (each one changes a figure if it is wrong)

1. **Idealised drain.** A drain empties every shard at once and takes no time. A real drain takes time
   and may have to wait for a running launch (up to 95.8 us for RoPE-K, 308.9 us for mul_mat_vec_q,
   527.5 us for a chain of three mul_mat_vec_q launches, C.4), so the timed capacities are lower bounds.
2. **Measured windows are under today's write.** In the raw run launches start 1,286 us apart (median)
   and last 652 us; without the agent they start 718 us apart and last 8.1 us. C.1d replays the measured
   per-launch placement at the census times [estimate]; it assumes the placement does not change with a
   cheaper write, which the lane-0 runs contradict in degree (assumption 6).
3. **Census placement.** For RoPE-K and mul_mat_vec_q all records of a launch are placed at its end
   time (exit probes), as `analyze_rec_demand.py` does; the census is one repetition of llama.cpp without
   the agent and carries one kernel each.
4. **Even spread** over the shards that can receive records [estimate]: 8 SMs; 384 warp slots (and a
   288-slot variant for mul_mat_vec_q, see A.4); lane-0 records reach 8 of the 256 (SM, lane) shards and
   384 of the 12,288 lane slots.
5. **Scaling by p32's unevenness** [estimate]: the per-launch ratio (busiest shard in any launch over
   the even spread) and the window ratios (busiest shard's window peak over whole-GPU peak / shards) of
   p32, with the lane-0 ratios for lane-0 rows. p32's ratio comes from 32 blocks landing on 24
   positions; RoPE-K (2,048 blocks of 8 warps) and mul_mat_vec_q (2,048 or 5,632 blocks of 4 warps) have
   other shapes, so the ratio is a placeholder, not a property of those kernels (D.4).
6. **A lane-0 subset is not a lane-0 run.** The lane-0 rows of C.1b are the lane-0 records of the
   every-thread run. The real lane-0 p32 runs placed blocks differently: busiest slot 445-449 against
   515 in the subset, busiest SM over mean 1.088-1.098 against 1.011 (C.1c).
7. **Memory** counts payload bytes only (capacity x record size x shards); headers, reservation words,
   drop counters and alignment are not included.

## C. Tables (output of analyze_shardload.py)

The script's output with its text and numbers unchanged; only the layout was adapted for this file:
its headings are one level deeper, and its plain lines are shown as list items. The script's section
numbers are kept, so "C.1a" is "1.a" below, "C.4m" is "4m".

### 0. Input and launch identification

- raw file: /home/jetson/src/bpftime-gpu-work/runs/rec-pre2-20261128-220421-raw-p32.raw
- records 4,233,216; thread indices 16,384 (0..16383); kernel ids [0]; SMs [0, 1, 2, 3, 4, 5, 6, 7]; warp slot 0..47; lane 0..31
- file is sorted by thread index, time strictly increasing within a thread index: True
- lane == tid % 32 in every record: True
- globaltimer step: every value is a multiple of 32 ns: True; smallest non-zero difference 32 ns
- GPU-time span first to last record: 13474.7 ms
- records per thread index: {258: 15872, 270: 512}
- launches: 270 (258 of 16,384 threads, 12 of 512 threads); the 512-thread launches are launches [43, 44, 88, 89, 133, 134, 178, 179, 223, 224, 268, 269]
- checks passed: every low thread index (0..511) agrees on which launches are the 512-thread ones; every launch has 16,384 or 512 records, each thread index at most once; the launches' time intervals (first to last record) are disjoint and in order
- launches per llama-bench run: 45 (warm-up + 5 timed runs = 6 runs); sizes in order within a run: 43 x 16,384 then 2 x 512
- 16,384-thread launches, first to last record: min 622.3, median 652.4, max 834.3 us
- 512-thread launches, first to last record: min 0.22, median 0.26, max 0.35 us
- last record of a launch to first record of the next: min 471.7, median 598.1 us; start to start: min 472.1, median 1285.9 us; gaps above 100 ms: [7612.3, 177.4, 5311.0] ms
- bursts found by time gaps alone (for comparison): gap > 20 us: 1142, gap > 50 us: 715, gap > 100 us: 669, gap > 200 us: 546, gap > 300 us: 376, gap > 500 us: 334, gap > 1000 us: 9
- census pp32 (no agent): 45 rms_norm launches with the same sizes in the same order: True

### 0b. How a 16,384-thread launch fills the warp slots (measured)

- (warp slot % 16) - (warp index in block), value: records: {-3: 263808, -2: 526336, -1: 796800, 0: 1062912, 1: 791424, 2: 526336, 3: 265600}
- warps (launch, tid // 32): 132,288, each with all 32 lanes present
- warps whose 32 lanes all report the same (SM, warp slot): 132,288 of 132,288
- globaltimer spread over the 32 lanes of one warp (ns: warps): {0: 132288}
  - warps whose 32 lanes carry one identical timestamp: 132,288 (100.00%); largest spread 0 ns
- every block (512 threads = 16 warps) sits on one SM and fills one 16-slot group (0-15, 16-31 or 32-47) exactly, one warp per slot: True
- blocks per (SM, 16-slot group) position within one 16,384-thread launch (count: positions over 258 launches): {1: 4128, 2: 2064}
  - positions used twice per launch: min 8, median 8, max 8 of 24 (32 blocks on 24 positions needs 8)
- second occupants of a position in the same launch: 2,064 blocks; their block indices: min 24, max 31; first occupants: block index min 0, max 23
  - time from the first occupant's last timestamp to the second occupant's first timestamp on the same position: min 575.8, median 629.6, max 828.0 us
- records of the 16,384-thread launches by slot group 0-15 / 16-31 / 32-47: 2,057,216 / 1,111,552 / 1,058,304
- second occupants by slot group 0-15 / 16-31 / 32-47: 1,954 / 107 / 3
- exit timestamps relative to the launch's first record: first occupants' last record median 4.6 us (max 459.4); second occupants' first record median 631.0 us (min 576.4)
- records per SM per 16,384-thread launch (records: SM-launches): {1536: 110, 2048: 1847, 2560: 104, 3072: 3}; the busiest SM of a launch: {2048: 163, 2560: 92, 3072: 3}
- record timestamps relative to the launch's first record, all records of the 16,384-thread launches (us): p10 0.4, p25 1.7, p50 20.3, p70 315.4, p75 488.7, p80 616.8, p90 636.2, p99 676.8, p100 834.3
  - share of a 16,384-thread launch's records stamped within 1 us of its first record: median over launches 25.0%
  - share of a 16,384-thread launch's records stamped within 10 us of its first record: median over launches 50.0%
  - share of a 16,384-thread launch's records stamped within 100 us of its first record: median over launches 58.7%

### 1. Measured on p32 (rms_norm, exit probe, under today's 1527 write)

#### 1.a every thread records (4,233,216 records, 16,384 per 16,384-thread launch, 512 per 512-thread launch)

- Per launch, the 258 launches of 16,384 threads:

| shard key | shards defined | shards used in the run | shards used per launch (min / median / max) | records per used shard per launch (min / median / max; shards with none in that launch left out) | the same with those shards counted as 0 | busiest / median (used) | busiest / even spread over the used shards |
|---|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 8 | 8 / 8 / 8 | 1,536 / 2,048 / 3,072 | 1,536 / 2,048 / 3,072 | 1.50 | 1.50 |
| SM,lane | 256 | 256 | 256 / 256 / 256 | 48 / 64 / 96 | 48 / 64 / 96 | 1.50 | 1.50 |
| SM,warp slot | 384 | 384 | 384 / 384 / 384 | 32 / 32 / 64 | 32 / 32 / 64 | 2.00 | 1.50 |
| lane slot | 12,288 | 12,288 | 12,288 / 12,288 / 12,288 | 1 / 1 / 2 | 1 / 1 / 2 | 2.00 | 1.50 |
| global | 1 | 1 | 1 / 1 / 1 | 16,384 / 16,384 / 16,384 | 16,384 / 16,384 / 16,384 | 1.00 | 1.00 |

- Per launch, the 12 launches of 512 threads (one block):

| shard key | shards used per launch (min / median / max) | records per used shard (min / median / max) |
|---|---:|---:|
| SM | 1 / 1 / 1 | 512 / 512 / 512 |
| SM,lane | 32 / 32 / 32 | 16 / 16 / 16 |
| SM,warp slot | 16 / 16 / 16 | 32 / 32 / 32 |
| lane slot | 512 / 512 / 512 | 1 / 1 / 1 |
| global | 1 / 1 / 1 | 512 / 512 / 512 |

- Whole run and time windows (windows slide over the records' own timestamps; whole GPU: most records in any 1 ms 20,448, in any 10 ms 128,000):

| shard key | records per shard in the run (min / median / max) | busiest / median | busiest / mean | most in any 1 ms: busiest shard | median shard | busiest / median | busiest / (whole GPU peak / shards used) | most in any 10 ms: busiest shard | median shard | busiest / median | busiest / (whole GPU peak / shards used) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 520,192 / 529,920 / 535,040 | 1.01 | 1.01 | 3,072 | 3,072 | 1.00 | 1.20 | 18,432 | 17,152 | 1.07 | 1.15 |
| SM,lane | 16,256 / 16,560 / 16,720 | 1.01 | 1.01 | 96 | 96 | 1.00 | 1.20 | 576 | 536 | 1.07 | 1.15 |
| SM,warp slot | 8,256 / 8,656 / 16,480 | 1.90 | 1.49 | 64 | 64 | 1.00 | 1.20 | 512 | 336 | 1.52 | 1.54 |
| lane slot | 258 / 270 / 515 | 1.90 | 1.49 | 2 | 2 | 1.00 | 1.20 | 16 | 10 | 1.52 | 1.54 |
| global | 4,233,216 / 4,233,216 / 4,233,216 | 1.00 | 1.00 | 20,448 | 20,448 | 1.00 | 1.00 | 128,000 | 128,000 | 1.00 | 1.00 |

- Ring capacity per shard for zero drops in this run (records; payload bytes = capacity x 16 B x shards used; a timed drain cannot land inside a launch, so the timed figures are max(one launch's burst, window peak)):

| shard key | shards used | drain between launches: records per shard | payload B, all used shards | drain every 1 ms: records per shard | payload B | drain every 10 ms: records per shard | payload B | 10 ms, every defined shard sized alike: payload B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 3,072 | 393,216 | 3,072 | 393,216 | 18,432 | 2,359,296 | 2,359,296 |
| SM,lane | 256 | 96 | 393,216 | 96 | 393,216 | 576 | 2,359,296 | 2,359,296 |
| SM,warp slot | 384 | 64 | 393,216 | 64 | 393,216 | 512 | 3,145,728 | 3,145,728 |
| lane slot | 12,288 | 2 | 393,216 | 2 | 393,216 | 16 | 3,145,728 | 3,145,728 |
| global | 1 | 16,384 | 262,144 | 20,448 | 327,168 | 128,000 | 2,048,000 | 2,048,000 |

#### 1.b lane 0 records (132,288 records, 512 per 16,384-thread launch, 16 per 512-thread launch)

- Per launch, the 258 launches of 16,384 threads:

| shard key | shards defined | shards used in the run | shards used per launch (min / median / max) | records per used shard per launch (min / median / max; shards with none in that launch left out) | the same with those shards counted as 0 | busiest / median (used) | busiest / even spread over the used shards |
|---|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 8 | 8 / 8 / 8 | 48 / 64 / 96 | 48 / 64 / 96 | 1.50 | 1.50 |
| SM,lane | 256 | 8 | 8 / 8 / 8 | 48 / 64 / 96 | 48 / 64 / 96 | 1.50 | 1.50 |
| SM,warp slot | 384 | 384 | 384 / 384 / 384 | 1 / 1 / 2 | 1 / 1 / 2 | 2.00 | 1.50 |
| lane slot | 12,288 | 384 | 384 / 384 / 384 | 1 / 1 / 2 | 1 / 1 / 2 | 2.00 | 1.50 |
| global | 1 | 1 | 1 / 1 / 1 | 512 / 512 / 512 | 512 / 512 / 512 | 1.00 | 1.00 |

- Per launch, the 12 launches of 512 threads (one block):

| shard key | shards used per launch (min / median / max) | records per used shard (min / median / max) |
|---|---:|---:|
| SM | 1 / 1 / 1 | 16 / 16 / 16 |
| SM,lane | 1 / 1 / 1 | 16 / 16 / 16 |
| SM,warp slot | 16 / 16 / 16 | 1 / 1 / 1 |
| lane slot | 16 / 16 / 16 | 1 / 1 / 1 |
| global | 1 / 1 / 1 | 16 / 16 / 16 |

- Whole run and time windows (windows slide over the records' own timestamps; whole GPU: most records in any 1 ms 639, in any 10 ms 4,000):

| shard key | records per shard in the run (min / median / max) | busiest / median | busiest / mean | most in any 1 ms: busiest shard | median shard | busiest / median | busiest / (whole GPU peak / shards used) | most in any 10 ms: busiest shard | median shard | busiest / median | busiest / (whole GPU peak / shards used) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 16,256 / 16,560 / 16,720 | 1.01 | 1.01 | 96 | 96 | 1.00 | 1.20 | 576 | 536 | 1.07 | 1.15 |
| SM,lane | 16,256 / 16,560 / 16,720 | 1.01 | 1.01 | 96 | 96 | 1.00 | 1.20 | 576 | 536 | 1.07 | 1.15 |
| SM,warp slot | 258 / 270 / 515 | 1.90 | 1.49 | 2 | 2 | 1.00 | 1.20 | 16 | 10 | 1.52 | 1.54 |
| lane slot | 258 / 270 / 515 | 1.90 | 1.49 | 2 | 2 | 1.00 | 1.20 | 16 | 10 | 1.52 | 1.54 |
| global | 132,288 / 132,288 / 132,288 | 1.00 | 1.00 | 639 | 639 | 1.00 | 1.00 | 4,000 | 4,000 | 1.00 | 1.00 |

- Ring capacity per shard for zero drops in this run (records; payload bytes = capacity x 16 B x shards used; a timed drain cannot land inside a launch, so the timed figures are max(one launch's burst, window peak)):

| shard key | shards used | drain between launches: records per shard | payload B, all used shards | drain every 1 ms: records per shard | payload B | drain every 10 ms: records per shard | payload B | 10 ms, every defined shard sized alike: payload B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 96 | 12,288 | 96 | 12,288 | 576 | 73,728 | 73,728 |
| SM,lane | 8 | 96 | 12,288 | 96 | 12,288 | 576 | 73,728 | 2,359,296 |
| SM,warp slot | 384 | 2 | 12,288 | 2 | 12,288 | 16 | 98,304 | 98,304 |
| lane slot | 384 | 2 | 12,288 | 2 | 12,288 | 16 | 98,304 | 3,145,728 |
| global | 1 | 512 | 8,192 | 639 | 10,224 | 4,000 | 64,000 | 64,000 |

#### 1c. Whole-run totals kept by the consumer in the other record runs (rec.json; no per-launch data)

| kernel and rate | run | records delivered | per SM: min | mean | max | max / mean | warp slots used | mean per used slot | busiest slot | busiest / mean of used slots | busiest / mean over 384 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| p32 rms_norm, every thread (this raw run) | rec-pre2-20261128-220421-raw-p32 | 4,233,216 | 520,192 | 529,152 | 535,040 | 1.011 | 384 | 11,024.0 | 16,480 | 1.495 | 1.495 |
| p32 rms_norm, every thread | rec-l1-20261128-223330-p32-rec | 4,233,216 | 521,728 | 529,152 | 534,528 | 1.010 | 384 | 11,024.0 | 16,192 | 1.469 | 1.469 |
| p32 rms_norm, every thread | rec-l2-20261128-230218-p32-rec | 4,233,216 | 523,776 | 529,152 | 535,552 | 1.012 | 384 | 11,024.0 | 16,416 | 1.489 | 1.489 |
| p32 rms_norm, lane 0 probe | rec-l1-20261128-223330-p32-rec-w | 132,288 | 15,296 | 16,536 | 17,984 | 1.088 | 384 | 344.5 | 445 | 1.292 | 1.292 |
| p32 rms_norm, lane 0 probe | rec-l2-20261128-230218-p32-rec-w | 132,288 | 15,424 | 16,536 | 18,160 | 1.098 | 384 | 344.5 | 449 | 1.303 | 1.303 |
| pp512 RoPE-K, every thread | rec-l1-20261128-223330-pp-rec-ex | 69,206,016 | 8,648,192 | 8,650,752 | 8,653,824 | 1.000 | 384 | 180,224.0 | 183,296 | 1.017 | 1.017 |
| pp512 RoPE-K, every thread | rec-l2-20261128-230218-pp-rec-ex | 69,206,016 | 8,647,424 | 8,650,752 | 8,653,056 | 1.000 | 384 | 180,224.0 | 182,944 | 1.015 | 1.015 |
| pp512 RoPE-K, lane 0 probe | rec-l1-20261128-223330-pp-rec-w | 2,162,688 | 269,400 | 270,336 | 271,448 | 1.004 | 384 | 5,632.0 | 5,836 | 1.036 | 1.036 |
| pp512 RoPE-K, lane 0 probe | rec-l2-20261128-230218-pp-rec-w | 2,162,688 | 268,632 | 270,336 | 270,984 | 1.002 | 384 | 5,632.0 | 5,836 | 1.036 | 1.036 |
| tg128 mul_mat_vec_q, lane 0 probe (3.4-3.8% dropped) | rec-l1-20261128-223330-tg-rec-w | 474,425,812 | 58,906,881 | 59,303,226 | 59,529,999 | 1.004 | 288 | 1,647,311.8 | 1,695,028 | 1.029 | 1.372 |
| tg128 mul_mat_vec_q, lane 0 probe (3.4-3.8% dropped) | rec-l2-20261128-230218-tg-rec-w | 472,144,177 | 58,776,560 | 59,018,022 | 59,233,114 | 1.004 | 288 | 1,639,389.5 | 1,687,441 | 1.029 | 1.372 |
| tg128 mul_mat_vec_q, every thread | rec-t1-20261128-233229-tg-rec-t | 15,711,207,424 | 1,963,684,608 | 1,963,900,928 | 1,964,035,200 | 1.000 | 288 | 54,552,803.6 | 55,200,768 | 1.012 | 1.349 |
| tg128 mul_mat_vec_q, every thread | rec-t2-20261128-234655-tg-rec-t | 15,711,207,424 | 1,963,713,024 | 1,963,900,928 | 1,964,017,152 | 1.000 | 288 | 54,552,803.6 | 55,211,616 | 1.012 | 1.349 |

- Lower bounds for one launch from these totals (if a shard received X records over N equal launches, it received at least ceil(X / N) in one of them):

| kernel and rate | run | launches (records / records per launch) | even spread per SM per launch | busiest SM: at least, in some launch | even spread per warp slot per launch | busiest warp slot: at least, in some launch |
|---|---:|---:|---:|---:|---:|---:|
| pp512 RoPE-K, lane 0 probe | rec-l1-20261128-223330-pp-rec-w | 132 | 2,048 | 2,057 | 42.7 | 45 |
| pp512 RoPE-K, lane 0 probe | rec-l2-20261128-230218-pp-rec-w | 132 | 2,048 | 2,053 | 42.7 | 45 |
| pp512 RoPE-K, every thread | rec-l1-20261128-223330-pp-rec-ex | 132 | 65,536 | 65,560 | 1,365.3 | 1,389 |
| pp512 RoPE-K, every thread | rec-l2-20261128-230218-pp-rec-ex | 132 | 65,536 | 65,554 | 1,365.3 | 1,386 |

- lane-0 subset of the every-thread raw run, for comparison with the lane 0 probe rows: per SM min 16,256, mean 16,536, max 16,720 (max / mean 1.011); busiest slot 515, mean 344.5 (ratio 1.495)

#### 1d. p32 at llama.cpp's own pace [estimate]: the measured per-launch placement of each run, the launches placed at the census end times (no agent)

- census pp32 rms_norm: launch 4.6-12.9 us (median 8.1); end of one to start of the next: min 341.7, median 709.7 us; starts median 718 us apart

| records | shard key | one launch, busiest shard (measured) | any 1 ms: busiest shard | even spread | ratio | any 10 ms: busiest shard | even spread | ratio | 10 ms capacity x 16 B x shards used |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| every thread | SM | 3,072 | 5,632 | 4,096.0 | 1.38 | 43,008 | 38,912.0 | 1.11 | 5,505,024 |
| every thread | SM,lane | 96 | 176 | 128.0 | 1.38 | 1,344 | 1,216.0 | 1.11 | 5,505,024 |
| every thread | SM,warp slot | 64 | 128 | 85.3 | 1.50 | 1,216 | 810.7 | 1.50 | 7,471,104 |
| every thread | lane slot | 2 | 4 | 2.7 | 1.50 | 38 | 25.3 | 1.50 | 7,471,104 |
| every thread | global | 16,384 | 32,768 | 32,768.0 | 1.00 | 311,296 | 311,296.0 | 1.00 | 4,980,736 |
| lane 0 | SM | 96 | 176 | 128.0 | 1.38 | 1,344 | 1,216.0 | 1.11 | 172,032 |
| lane 0 | SM,lane | 96 | 176 | 128.0 | 1.38 | 1,344 | 1,216.0 | 1.11 | 172,032 |
| lane 0 | SM,warp slot | 2 | 4 | 2.7 | 1.50 | 38 | 25.3 | 1.50 | 233,472 |
| lane 0 | lane slot | 2 | 4 | 2.7 | 1.50 | 38 | 25.3 | 1.50 | 233,472 |
| lane 0 | global | 512 | 1,024 | 1,024.0 | 1.00 | 9,728 | 9,728.0 | 1.00 | 155,648 |

### 2. Writers per shard at once (measured timestamps, p32)

- A warp = (launch, thread index // 32): 132,288 warps. Lanes of one warp with one identical timestamp: see section 0b.

| shard key | records | lanes of one warp that hit one shard in one instruction | warps with the same timestamp in one shard (median / p99 / max, the warp itself counted) | distinct warps in one shard within 1 us (median / p99 / max) | max writers within 1 us (warps x lanes) | within 10 us (median / p99 / max) | max writers within 10 us | within 100 us (median / p99 / max) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | every thread | 32 | 1 / 6 / 11 | 5 / 16 / 16 | 512 | 9 / 31 / 35 | 1,120 | 13 / 47 / 48 |
| SM | lane 0 | 1 | 1 / 6 / 11 | 5 / 16 / 16 | 16 | 9 / 31 / 35 | 35 | 13 / 47 / 48 |
| SM,lane | every thread | 1 | 1 / 6 / 11 | 5 / 16 / 16 | 16 | 9 / 31 / 35 | 35 | 13 / 47 / 48 |
| SM,lane | lane 0 | 1 | 1 / 6 / 11 | 5 / 16 / 16 | 16 | 9 / 31 / 35 | 35 | 13 / 47 / 48 |
| SM,warp slot | every thread | 32 | 1 / 1 / 1 | 1 / 1 / 1 | 32 | 1 / 1 / 1 | 32 | 1 / 1 / 1 |
| SM,warp slot | lane 0 | 1 | 1 / 1 / 1 | 1 / 1 / 1 | 1 | 1 / 1 / 1 | 1 | 1 / 1 / 1 |
| lane slot | every thread | 1 | 1 / 1 / 1 | 1 / 1 / 1 | 1 | 1 / 1 / 1 | 1 | 1 / 1 / 1 |
| lane slot | lane 0 | 1 | 1 / 1 / 1 | 1 / 1 / 1 | 1 | 1 / 1 / 1 | 1 | 1 / 1 / 1 |
| global | every thread | 32 | 2 / 20 / 41 | 15 / 124 / 128 | 4,096 | 47 / 247 / 259 | 8,288 | 99 / 368 / 384 |
| global | lane 0 | 1 | 2 / 20 / 41 | 15 / 124 / 128 | 128 | 47 / 247 / 259 | 259 | 99 / 368 / 384 |

- Successive warps reporting the same (SM, warp slot): 131,904 pairs; timestamp difference min 471.8 us, 1st percentile 539.0 us, median 951.2 us. Pairs inside one launch: 33,024, difference min 576.1 us, median 630.7 us. Pairs closer than 1 us: 0, closer than 10 us: 0, closer than 100 us: 0
- First occupants per SM in a 16,384-thread launch: min 48, max 48 warps (48 slots per SM); timestamps of these first occupants span, per launch: median 329.5 us, max 459.4 us

### 3. Does a thread index keep its shard from launch to launch? (measured, p32)

| shard key | distinct shards one thread index used over its launches (min / median / max over thread indices) | consecutive launches of the same thread index that changed shard | of pairs | share |
|---|---:|---:|---:|---:|
| SM | 1 / 1 / 8 | 929,792 | 4,216,832 | 22.0% |
| SM,lane | 1 / 1 / 8 | 929,792 | 4,216,832 | 22.0% |
| SM,warp slot | 4 / 4 / 57 | 3,415,040 | 4,216,832 | 81.0% |
| lane slot | 4 / 4 / 57 | 3,415,040 | 4,216,832 | 81.0% |
| global | 1 / 1 / 1 | 0 | 4,216,832 | 0.0% |

- distinct (SM, 16-slot group) positions one block index used over the 258 launches of 16,384 threads: min 1, median 1, max 17 of 24
- share of launches in which a block index sat on its most frequent position: min 12.0%, median 100.0%, max 100.0%
  - block indices 0-23 (first occupants): distinct positions min 1, median 1, max 1; block indices 24-31 (second occupants): min 8, median 11, max 17
- distinct warp slot numbers (0-47) one warp index (thread index // 32) used over its launches: min 4, median 4, max 10; warp indices of blocks 0-23 only: min 4, median 4, max 4
- distinct SMs per block index: min 1, max 8
- the 512-thread launches (block 0 alone, 12 launches): positions used (SM, slot group): [(0, 0)]

### 4. RoPE-K pp512 and mul_mat_vec_q tg128 from the census (llama.cpp without the agent)

| kernel | launches | shapes (grid x block, registers per thread without the agent) | thread executions | launch length us (min / median / max) | end to next start of the same kernel us (min / median) | starts apart us (median) |
|---|---:|---:|---:|---:|---:|---:|
| p32 rms_norm | 45 | 1 block(s) x 512 threads (16 warps), 32 registers; 32 block(s) x 512 threads (16 warps), 32 registers | 705,536 | 4.6 / 8.1 / 12.9 | 341.7 / 709.7 | 718 |
| pp512 RoPE-K | 22 | 2,048 block(s) x 256 threads (8 warps), 17 registers | 11,534,336 | 70.2 / 72.3 / 95.8 | 9360.6 / 9391.2 | 9,463 |
| tg128 mul_mat_vec_q | 7,040 | 2,048 block(s) x 128 threads (4 warps), 56 registers; 5,632 block(s) x 128 threads (4 warps), 56 registers | 3,137,339,392 | 76.2 / 137.3 / 308.9 | 2.3 / 5.8 | 255 |

- Launches of the same kernel that follow each other too closely for a drain between them (a chain = consecutive launches whose end-to-start gaps are all below the limit):

| kernel | gap limit | chains | launches in the longest chain | median chain | most records in one chain, every thread | lane 0 | that chain lasts us | over the largest single launch |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| p32 rms_norm | 10 us | 45 | 1 | 1 | 16,384 | 512 | 12.9 | 1.00 |
| p32 rms_norm | 100 us | 45 | 1 | 1 | 16,384 | 512 | 12.9 | 1.00 |
| p32 rms_norm | 1000 us | 4 | 42 | 1 | 688,128 | 21,504 | 22822.0 | 42.00 |
| pp512 RoPE-K | 10 us | 22 | 1 | 1 | 524,288 | 16,384 | 95.8 | 1.00 |
| pp512 RoPE-K | 100 us | 22 | 1 | 1 | 524,288 | 16,384 | 95.8 | 1.00 |
| pp512 RoPE-K | 1000 us | 22 | 1 | 1 | 524,288 | 16,384 | 95.8 | 1.00 |
| tg128 mul_mat_vec_q | 10 us | 2,840 | 3 | 2 | 1,245,184 | 38,912 | 527.5 | 1.73 |
| tg128 mul_mat_vec_q | 100 us | 2,816 | 3 | 2 | 1,245,184 | 38,912 | 543.1 | 1.73 |
| tg128 mul_mat_vec_q | 1000 us | 129 | 55 | 55 | 24,510,464 | 765,952 | 14255.5 | 34.00 |

- Records per shard per launch under an even spread [estimate], over all launches of the kernel (min / median / max; launch sizes: pp512 RoPE-K: 22 launches of 524,288 threads; tg128 mul_mat_vec_q: 4,224 launches of 262,144 threads, 2,816 launches of 720,896 threads):

| kernel | records | shard key | shards that receive records | records per shard per launch (min / median / max) |
|---|---:|---:|---:|---:|
| pp512 RoPE-K | every thread | SM | 8 | 65,536.0 / 65,536.0 / 65,536.0 |
| pp512 RoPE-K | every thread | SM,lane | 256 | 2,048.0 / 2,048.0 / 2,048.0 |
| pp512 RoPE-K | every thread | SM,warp slot | 384 | 1,365.3 / 1,365.3 / 1,365.3 |
| pp512 RoPE-K | every thread | lane slot | 12,288 | 42.7 / 42.7 / 42.7 |
| pp512 RoPE-K | every thread | global | 1 | 524,288.0 / 524,288.0 / 524,288.0 |
| pp512 RoPE-K | lane 0 | SM | 8 | 2,048.0 / 2,048.0 / 2,048.0 |
| pp512 RoPE-K | lane 0 | SM,lane | 8 | 2,048.0 / 2,048.0 / 2,048.0 |
| pp512 RoPE-K | lane 0 | SM,warp slot | 384 | 42.7 / 42.7 / 42.7 |
| pp512 RoPE-K | lane 0 | lane slot | 384 | 42.7 / 42.7 / 42.7 |
| pp512 RoPE-K | lane 0 | global | 1 | 16,384.0 / 16,384.0 / 16,384.0 |
| tg128 mul_mat_vec_q | every thread | SM | 8 | 32,768.0 / 32,768.0 / 90,112.0 |
| tg128 mul_mat_vec_q | every thread | SM,lane | 256 | 1,024.0 / 1,024.0 / 2,816.0 |
| tg128 mul_mat_vec_q | every thread | SM,warp slot | 384 | 682.7 / 682.7 / 1,877.3 |
| tg128 mul_mat_vec_q | every thread | SM,warp slot, 288 slots in use | 288 | 910.2 / 910.2 / 2,503.1 |
| tg128 mul_mat_vec_q | every thread | lane slot | 12,288 | 21.3 / 21.3 / 58.7 |
| tg128 mul_mat_vec_q | every thread | lane slot, 288 slots in use | 9,216 | 28.4 / 28.4 / 78.2 |
| tg128 mul_mat_vec_q | every thread | global | 1 | 262,144.0 / 262,144.0 / 720,896.0 |
| tg128 mul_mat_vec_q | lane 0 | SM | 8 | 1,024.0 / 1,024.0 / 2,816.0 |
| tg128 mul_mat_vec_q | lane 0 | SM,lane | 8 | 1,024.0 / 1,024.0 / 2,816.0 |
| tg128 mul_mat_vec_q | lane 0 | SM,warp slot | 384 | 21.3 / 21.3 / 58.7 |
| tg128 mul_mat_vec_q | lane 0 | SM,warp slot, 288 slots in use | 288 | 28.4 / 28.4 / 78.2 |
| tg128 mul_mat_vec_q | lane 0 | lane slot | 384 | 21.3 / 21.3 / 58.7 |
| tg128 mul_mat_vec_q | lane 0 | lane slot, 288 slots in use | 288 | 28.4 / 28.4 / 78.2 |
| tg128 mul_mat_vec_q | lane 0 | global | 1 | 8,192.0 / 8,192.0 / 22,528.0 |

#### pp512 RoPE-K, every thread: largest launch 524,288 records; whole GPU, most in any 1 ms 524,288 (524.3 M/s), in any 10 ms 1,048,576 (104.9 M/s)

| shard key | shards that receive records | even spread [estimate]: one launch, per shard | any 1 ms, per shard | any 10 ms, per shard | p32 ratios used (launch / 1 ms / 10 ms; busiest over even, section 1) | scaled [estimate]: capacity, drain between launches | drain every 1 ms | drain every 10 ms | p32 ratios at the census pace (1 ms / 10 ms; section 1d) | scaled with those: drain every 1 ms | drain every 10 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 65,536.0 | 65,536.0 | 131,072.0 | 1.50 / 1.20 / 1.15 | 98,304 | 98,304 | 150,995 | 1.38 / 1.11 | 98,304 | 144,870 |
| SM,lane | 256 | 2,048.0 | 2,048.0 | 4,096.0 | 1.50 / 1.20 / 1.15 | 3,072 | 3,072 | 4,719 | 1.38 / 1.11 | 3,072 | 4,528 |
| SM,warp slot | 384 | 1,365.3 | 1,365.3 | 2,730.7 | 1.50 / 1.20 / 1.54 | 2,048 | 2,048 | 4,195 | 1.50 / 1.50 | 2,048 | 4,096 |
| lane slot | 12,288 | 42.7 | 42.7 | 85.3 | 1.50 / 1.20 / 1.54 | 64 | 64 | 132 | 1.50 / 1.50 | 64 | 128 |
| global | 1 | 524,288.0 | 524,288.0 | 1,048,576.0 | 1.00 / 1.00 / 1.00 | 524,288 | 524,288 | 1,048,576 | 1.00 / 1.00 | 524,288 | 1,048,576 |

#### pp512 RoPE-K, lane 0: largest launch 16,384 records; whole GPU, most in any 1 ms 16,384 (16.4 M/s), in any 10 ms 32,768 (3.3 M/s)

| shard key | shards that receive records | even spread [estimate]: one launch, per shard | any 1 ms, per shard | any 10 ms, per shard | p32 ratios used (launch / 1 ms / 10 ms; busiest over even, section 1) | scaled [estimate]: capacity, drain between launches | drain every 1 ms | drain every 10 ms | p32 ratios at the census pace (1 ms / 10 ms; section 1d) | scaled with those: drain every 1 ms | drain every 10 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 2,048.0 | 2,048.0 | 4,096.0 | 1.50 / 1.20 / 1.15 | 3,072 | 3,072 | 4,719 | 1.38 / 1.11 | 3,072 | 4,528 |
| SM,lane | 8 | 2,048.0 | 2,048.0 | 4,096.0 | 1.50 / 1.20 / 1.15 | 3,072 | 3,072 | 4,719 | 1.38 / 1.11 | 3,072 | 4,528 |
| SM,warp slot | 384 | 42.7 | 42.7 | 85.3 | 1.50 / 1.20 / 1.54 | 64 | 64 | 132 | 1.50 / 1.50 | 64 | 128 |
| lane slot | 384 | 42.7 | 42.7 | 85.3 | 1.50 / 1.20 / 1.54 | 64 | 64 | 132 | 1.50 / 1.50 | 64 | 128 |
| global | 1 | 16,384.0 | 16,384.0 | 32,768.0 | 1.00 / 1.00 / 1.00 | 16,384 | 16,384 | 32,768 | 1.00 / 1.00 | 16,384 | 32,768 |

#### tg128 mul_mat_vec_q, every thread: largest launch 720,896 records; whole GPU, most in any 1 ms 2,490,368 (2490.4 M/s), in any 10 ms 18,087,936 (1808.8 M/s)

| shard key | shards that receive records | even spread [estimate]: one launch, per shard | any 1 ms, per shard | any 10 ms, per shard | p32 ratios used (launch / 1 ms / 10 ms; busiest over even, section 1) | scaled [estimate]: capacity, drain between launches | drain every 1 ms | drain every 10 ms | p32 ratios at the census pace (1 ms / 10 ms; section 1d) | scaled with those: drain every 1 ms | drain every 10 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 90,112.0 | 311,296.0 | 2,260,992.0 | 1.50 / 1.20 / 1.15 | 135,168 | 374,140 | 2,604,663 | 1.38 / 1.11 | 428,032 | 2,498,992 |
| SM,lane | 256 | 2,816.0 | 9,728.0 | 70,656.0 | 1.50 / 1.20 / 1.15 | 4,224 | 11,692 | 81,396 | 1.38 / 1.11 | 13,376 | 78,094 |
| SM,warp slot | 384 | 1,877.3 | 6,485.3 | 47,104.0 | 1.50 / 1.20 / 1.54 | 2,816 | 7,795 | 72,352 | 1.50 / 1.50 | 9,728 | 70,656 |
| SM,warp slot, 288 slots in use | 288 | 2,503.1 | 8,647.1 | 62,805.3 | 1.50 / 1.20 / 1.54 | 3,755 | 10,393 | 96,469 | 1.50 / 1.50 | 12,971 | 94,208 |
| lane slot | 12,288 | 58.7 | 202.7 | 1,472.0 | 1.50 / 1.20 / 1.54 | 88 | 244 | 2,261 | 1.50 / 1.50 | 304 | 2,208 |
| lane slot, 288 slots in use | 9,216 | 78.2 | 270.2 | 1,962.7 | 1.50 / 1.20 / 1.54 | 118 | 325 | 3,015 | 1.50 / 1.50 | 406 | 2,944 |
| global | 1 | 720,896.0 | 2,490,368.0 | 18,087,936.0 | 1.00 / 1.00 / 1.00 | 720,896 | 2,490,368 | 18,087,936 | 1.00 / 1.00 | 2,490,368 | 18,087,936 |

#### tg128 mul_mat_vec_q, lane 0: largest launch 22,528 records; whole GPU, most in any 1 ms 77,824 (77.8 M/s), in any 10 ms 565,248 (56.5 M/s)

| shard key | shards that receive records | even spread [estimate]: one launch, per shard | any 1 ms, per shard | any 10 ms, per shard | p32 ratios used (launch / 1 ms / 10 ms; busiest over even, section 1) | scaled [estimate]: capacity, drain between launches | drain every 1 ms | drain every 10 ms | p32 ratios at the census pace (1 ms / 10 ms; section 1d) | scaled with those: drain every 1 ms | drain every 10 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | 8 | 2,816.0 | 9,728.0 | 70,656.0 | 1.50 / 1.20 / 1.15 | 4,224 | 11,692 | 81,396 | 1.38 / 1.11 | 13,376 | 78,094 |
| SM,lane | 8 | 2,816.0 | 9,728.0 | 70,656.0 | 1.50 / 1.20 / 1.15 | 4,224 | 11,692 | 81,396 | 1.38 / 1.11 | 13,376 | 78,094 |
| SM,warp slot | 384 | 58.7 | 202.7 | 1,472.0 | 1.50 / 1.20 / 1.54 | 88 | 244 | 2,261 | 1.50 / 1.50 | 304 | 2,208 |
| SM,warp slot, 288 slots in use | 288 | 78.2 | 270.2 | 1,962.7 | 1.50 / 1.20 / 1.54 | 118 | 325 | 3,015 | 1.50 / 1.50 | 406 | 2,944 |
| lane slot | 384 | 58.7 | 202.7 | 1,472.0 | 1.50 / 1.20 / 1.54 | 88 | 244 | 2,261 | 1.50 / 1.50 | 304 | 2,208 |
| lane slot, 288 slots in use | 288 | 78.2 | 270.2 | 1,962.7 | 1.50 / 1.20 / 1.54 | 118 | 325 | 3,015 | 1.50 / 1.50 | 406 | 2,944 |
| global | 1 | 22,528.0 | 77,824.0 | 565,248.0 | 1.00 / 1.00 / 1.00 | 22,528 | 77,824 | 565,248 | 1.00 / 1.00 | 77,824 | 565,248 |

#### 4m. Memory for zero drops on RoPE-K lane 0 (one launch's burst per shard; payload bytes only, no ring headers)

| shard key | capacity basis | records per shard | shards a lane-0 record reaches | 16-B records: KiB | doubled (switched buffer): KiB | 32-B records: KiB | doubled: KiB | all shards the key defines | 16-B, every defined shard sized alike: KiB | doubled: KiB | 32-B: KiB | doubled: KiB |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| SM | even spread [estimate] | 2,048 | 8 | 256.0 | 512.0 | 512.0 | 1,024.0 | 8 | 256.0 | 512.0 | 512.0 | 1,024.0 |
| SM | x 1.50 (p32 lane-0 subset, per launch) [estimate] | 3,072 | 8 | 384.0 | 768.0 | 768.0 | 1,536.0 | 8 | 384.0 | 768.0 | 768.0 | 1,536.0 |
| SM | the same, rounded up to a power of two [estimate] | 4,096 | 8 | 512.0 | 1,024.0 | 1,024.0 | 2,048.0 | 8 | 512.0 | 1,024.0 | 1,024.0 | 2,048.0 |
| SM | floor from the lane 0 probe runs' totals (section 1c): at least | 2,057 | 8 | 257.1 | 514.2 | 514.2 | 1,028.5 | 8 | 257.1 | 514.2 | 514.2 | 1,028.5 |
| SM,lane | even spread [estimate] | 2,048 | 8 | 256.0 | 512.0 | 512.0 | 1,024.0 | 256 | 8,192.0 | 16,384.0 | 16,384.0 | 32,768.0 |
| SM,lane | x 1.50 (p32 lane-0 subset, per launch) [estimate] | 3,072 | 8 | 384.0 | 768.0 | 768.0 | 1,536.0 | 256 | 12,288.0 | 24,576.0 | 24,576.0 | 49,152.0 |
| SM,lane | the same, rounded up to a power of two [estimate] | 4,096 | 8 | 512.0 | 1,024.0 | 1,024.0 | 2,048.0 | 256 | 16,384.0 | 32,768.0 | 32,768.0 | 65,536.0 |
| SM,lane | floor from the lane 0 probe runs' totals (section 1c): at least | 2,057 | 8 | 257.1 | 514.2 | 514.2 | 1,028.5 | 256 | 8,228.0 | 16,456.0 | 16,456.0 | 32,912.0 |
| SM,warp slot | even spread [estimate] | 43 | 384 | 258.0 | 516.0 | 516.0 | 1,032.0 | 384 | 258.0 | 516.0 | 516.0 | 1,032.0 |
| SM,warp slot | x 1.50 (p32 lane-0 subset, per launch) [estimate] | 64 | 384 | 384.0 | 768.0 | 768.0 | 1,536.0 | 384 | 384.0 | 768.0 | 768.0 | 1,536.0 |
| SM,warp slot | the same, rounded up to a power of two [estimate] | 64 | 384 | 384.0 | 768.0 | 768.0 | 1,536.0 | 384 | 384.0 | 768.0 | 768.0 | 1,536.0 |
| SM,warp slot | floor from the lane 0 probe runs' totals (section 1c): at least | 45 | 384 | 270.0 | 540.0 | 540.0 | 1,080.0 | 384 | 270.0 | 540.0 | 540.0 | 1,080.0 |
| lane slot | even spread [estimate] | 43 | 384 | 258.0 | 516.0 | 516.0 | 1,032.0 | 12,288 | 8,256.0 | 16,512.0 | 16,512.0 | 33,024.0 |
| lane slot | x 1.50 (p32 lane-0 subset, per launch) [estimate] | 64 | 384 | 384.0 | 768.0 | 768.0 | 1,536.0 | 12,288 | 12,288.0 | 24,576.0 | 24,576.0 | 49,152.0 |
| lane slot | the same, rounded up to a power of two [estimate] | 64 | 384 | 384.0 | 768.0 | 768.0 | 1,536.0 | 12,288 | 12,288.0 | 24,576.0 | 24,576.0 | 49,152.0 |
| lane slot | floor from the lane 0 probe runs' totals (section 1c): at least | 45 | 384 | 270.0 | 540.0 | 540.0 | 1,080.0 | 12,288 | 8,640.0 | 17,280.0 | 17,280.0 | 34,560.0 |
| global | even spread [estimate] | 16,384 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 |
| global | x 1.00 (p32 lane-0 subset, per launch) [estimate] | 16,384 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 |
| global | the same, rounded up to a power of two [estimate] | 16,384 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 |
| global | floor from the lane 0 probe runs' totals (section 1c): at least | 16,384 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 | 1 | 256.0 | 512.0 | 512.0 | 1,024.0 |

- For scale, RoPE-K every thread: one launch is 524,288 records = 8,192 KiB at 16 B, 16,384 KiB at 32 B (payload, any key, even spread; doubled 16,384 / 32,768 KiB).
- mul_mat_vec_q largest launch: 720,896 records every thread = 11,264 KiB at 16 B; lane 0 22,528 records = 352 KiB at 16 B.

## D. What the tables show and what they cannot show

### D.1 Per-launch load on p32 (C.0b, C.1a, C.1b)

- A 16,384-thread rms_norm launch is 32 blocks of 512 threads = 16 warps (census: grid 32, block 512,
  32 registers per thread, C.4 first table). Every block sat on one SM and filled one 16-slot group
  exactly, one warp per slot. 24 blocks (always block indices 0-23) are first occupants and fill all 384
  warp slots; the other 8 (always block indices 24-31) are second occupants. In all 258 launches exactly
  8 of the 24 positions hosted two blocks.
- This fixes the per-launch figures: a warp slot receives 32 or 64 records (1 or 2 for lane 0), an SM
  receives 3 to 6 blocks = 1,536 to 3,072 records. Per SM and launch: 1,536 in 110 SM-launches, 2,048 in
  1,847, 2,560 in 104, 3,072 in 3; the busiest SM of a launch had 2,048 in 163 launches, 2,560 in 92 and
  3,072 in 3. So the per-launch maximum of 3,072 per SM is a 3-in-258 event; the per-slot maximum of 64
  happens in every launch.
- The second occupants are not spread evenly over the slot groups: 1,954 of 2,064 went to slots 0-15,
  107 to 16-31, 3 to 32-47. Over the run this gives the slot totals 8,256 / 8,656 / 16,480 (min / median
  / max) and the ratios 1.90 (busiest over median) and 1.49 (busiest over mean). Because the same slots
  are favoured in every launch, the unevenness does not average out over longer windows: the busiest
  slot is 1.52 times the median slot in the 10 ms window too.
- The per-SM load does average out: 1.50 per launch, 1.07 over the median in 10 ms, 1.01 over the run.
- Shape of a launch in time (timestamps relative to the launch's first record): in the median large
  launch 25.0% of the records are stamped within 1 us and 50.0% within 10 us; pooled over all large
  launches the quartiles are 1.7, 20.3 and 488.7 us; the last 25% (the second occupants) start at 576 us
  or later. [inferred] The 576-828 us between a first occupant's last
  timestamp and the second occupant's first timestamp on the same position is the time the first
  occupant spends in today's helper before its warp slots are free: the timestamp is taken before the
  helper call (`pt_rec.bpf.c:115` against `:131`) and the whole launch lasts 4.6-12.9 us without the
  agent. This was not measured directly.
- The 512-thread launches are one block; in all 12 it sat on SM 0, slots 0-15, and its 16 warps were
  stamped within 0.22-0.35 us.

### D.2 What the timestamps can and cannot show (C.2)

They can show:
- that the 32 lanes of a warp reach the probe together: one identical `globaltimer` value and one
  identical (SM, warp slot) in 132,288 of 132,288 warps. For keys without the lane this is 32
  reservations on one shard in one warp instruction; with an every-thread probe there is no key without
  the lane that avoids it;
- how many different warps arrive at a shard close together. In one SM: 5 (median) and 16 (max) warps
  within 1 us, 9 and 35 within 10 us, 13 and 48 within 100 us; in the same 32-ns tick 1 (median), 6
  (99th percentile), 11 (max). Whole GPU: 15 / 128 within 1 us, 47 / 259 within 10 us, 99 / 384 within
  100 us. As writers of an every-thread probe (warps x 32): up to 512 on one (SM) shard and 4,096 on the
  global ring within 1 us; 1,120 and 8,288 within 10 us. On an (SM, lane) shard these are single lanes:
  up to 16 within 1 us and 35 within 10 us;
- that no two warps reported the same (SM, warp slot) within 100 us: the closest pair was 471.8 us
  apart (two launches), 576.1 us inside one launch, over 131,904 successive pairs.

They cannot show:
- when a record is stored. The timestamp is the timer read before the helper call; today's store
  follows inside the next several hundred microseconds (D.1). The number of writers that are inside the
  write path at the same time is therefore larger than the arrival counts above and is not observable
  here;
- anything below 32 ns: every value is a multiple of 32 ns. "Same timestamp" means same 32-ns tick, not
  same instruction, except within one warp where the lanes execute the read as one instruction
  [inferred from identical values in all warps];
- the arrival pattern of a cheaper write: spacing between warps of different blocks is shaped by
  today's 54 ns per record (`R/rec-current-20261128/README.md` section 2); a faster write lets the
  second occupants arrive sooner and launches follow each other faster;
- that a warp slot is exclusive. Zero pairs within 100 us is consistent with one warp per slot at a
  time; it is an observation on one kernel at exit, not a guarantee (the brief, section 3: uniqueness of
  `%smid` / `%warpid` is not documented).

Bounds that need no timestamps [arithmetic on the board's 8 x 48 x 32 layout; they assume one warp per
warp slot at a time, which is observed, not documented]: warps resident on one SM at most 48, so at
most 48 x 32 = 1,536 threads can be inside a write to one (SM) shard, 48 to one (SM, lane) shard, 32 to
one (SM, warp slot) shard, 1 to one lane slot, 12,288 to a global ring. The first occupants of a large
launch were 48 warps on every SM in every launch (C.2, last line).

### D.3 Slots across launches (C.3)

- (SM, warp slot) of a thread index changed between consecutive launches in 81.0% of the pairs; the SM
  alone in 22.0%. The 22.0% is the second occupants: blocks 0-23 used one position in all 258 launches,
  blocks 24-31 used 8 to 17 positions (median 11) and up to 8 SMs.
- Inside a fixed position the warp-to-slot order is not fixed either: (warp slot % 16) minus the warp's
  index in its block took the values -3..3 (C.0b), and a warp index of blocks 0-23 used exactly 4 slot
  numbers over the run.
- So for every key that contains a hardware position, the records of one thread index from different
  launches lie in different shards most of the time. Within one launch this data has one record per
  thread, so it cannot show whether one thread's records would split inside a launch.

### D.4 How far the p32 ratios carry to RoPE-K and mul_mat_vec_q (C.1c, C.4)

- The ratio 1.50 (busiest over even, per launch) is 2 blocks on a position where the mean is 32 / 24 =
  1.33. It is a quantisation effect of this kernel's 32 blocks on 24 positions [inferred from C.0b].
  RoPE-K has 2,048 blocks of 8 warps per launch and mul_mat_vec_q 2,048 or 5,632 blocks of 4 warps, so a
  position hosts tens to hundreds of blocks per launch and the same mechanism would give a much smaller
  relative spread [inferred; not measured per launch].
- What is measured on those kernels is run totals only: RoPE-K lane 0, busiest slot 5,836 against a mean
  of 5,632 (1.036), busiest SM 1.002-1.004 times the mean; RoPE-K every thread 1.015-1.017 and 1.000;
  mul_mat_vec_q 1.012 (every thread) and 1.029 (lane 0, a run with 3.4-3.8% drops) over the 288 slots in
  use, SM 1.000-1.004. A total cannot bound one launch from above; it bounds it from below: at least 45
  records on one slot and 2,057 on one SM in some RoPE-K lane-0 launch (even spread 42.7 and 2,048), at
  least 1,386-1,389 per slot and 65,554-65,560 per SM for every thread (even 1,365.3 and 65,536).
- The busiest RoPE-K slot stays above the mean over 132 launches (5,836 against 5,632 is 1.55 records
  per launch more than the mean), so RoPE-K also has slots that are favoured launch after launch
  [inferred from totals].
- mul_mat_vec_q used 288 warp slots in all four tg record runs, lane-0 probe and every-thread probe
  alike (C.1c): 96 of the 384 (SM, warp slot) shards and 3,072 of the 12,288 lane slots would stay empty
  for this kernel. [inferred] 288 = 8 SMs x 36 slots = 9 blocks of 4 warps per SM; a register limit on
  occupancy is the likely cause (56 registers per thread in the census, C.4), not measured. A probe that
  changes the kernel's register count could change the number of slots in use.
- The scaled columns of C.4 use the p32 ratios as the task asked; with the above they are better read as
  a generous allowance for RoPE-K and mul_mat_vec_q than as a prediction.

### D.5 Launch spacing and the "drain between launches" model (C.0, C.1d, C.4)

- p32 without the agent: a launch lasts 4.6-12.9 us and the next rms_norm launch starts 341.7 us later
  at the earliest (median 709.7 us). At that pace 1 ms holds two launches and 10 ms nineteen: the busiest
  (SM, warp slot) shard would receive 128 records in 1 ms and 1,216 in 10 ms [estimate, C.1d], against
  64 and 512 measured under today's write. Whole GPU 32,768 and 311,296 against 20,448 and 128,000.
- RoPE-K: one launch every 9.5 ms (starts 9,463 us apart), 70.2-95.8 us long: a drain between launches fits; a 10 ms window can
  hold two launches (C.4: 1,048,576 records every thread, 32,768 lane 0).
- mul_mat_vec_q: the next launch of the same kernel starts 2.3 us (min) and 5.8 us (median) after the
  previous one ends. With a gap limit of 10 us the launches form 2,840 chains of up to 3 launches; the
  largest chain carries 1,245,184 records (every thread) or 38,912 (lane 0) in 527.5 us, 1.73 times the
  largest single launch. With a limit of 1 ms a chain is a whole token: 55 launches, 24,510,464 records
  (765,952 lane 0) in 14.3 ms. A drain "between launches" does not exist for this kernel at the 10 us
  scale; the unit that must fit in a shard between two drains is at least a chain.

## E. Gaps (not found or not measurable from the existing data)

1. Per-launch load per shard for RoPE-K and mul_mat_vec_q. Only run totals exist (`rec.json`); the only
   raw record file of an llama.cpp kernel is the p32 one. The upper end of a RoPE-K slot's or SM's burst
   in one launch is unknown (known: at least 45 and 2,057 for lane 0).
2. Per-launch load of a real lane-0 run. The lane-0 figures are a subset of the every-thread run; the
   real lane-0 p32 runs show a different placement in their totals (busiest slot 445-449 against 515;
   busiest SM over mean 1.088-1.098 against 1.011).
3. Placement under a cheaper write. All measured placement is under today's 54 ns record; whether the
   second occupants still concentrate on slots 0-15, and how wide the per-SM spread becomes, is not
   known.
4. Whether `%smid` / `%warpid` change inside a launch for one thread: one record per thread per launch
   cannot show it.
5. How long writers overlap in the write path: the timestamps mark arrival only (D.2).
6. Why mul_mat_vec_q uses 288 slots, and whether that holds with a different probe body.
7. More than one probed kernel, more than one stream, and a second process: the raw run and the census
   figures are one kernel on one stream (census `streamId` 15 for all three kernels). Load when several
   kernels of one tool write to the same shards was not computed.
8. Drain duration and drain delay are not modelled (assumption 1); the census clock and the records'
   `globaltimer` were not aligned with each other.
9. The first occupants' exit timestamps spread over a median of 329.5 us per launch (max 459.4) although
   the kernel lasts 4.6-12.9 us without the agent; the cause was not examined [probably today's write
   path; inferred].
10. Kernels other than rms_norm, RoPE-K and mul_mat_vec_q (for example one-block launches such as the
   512-thread rms_norm, where the whole launch lands on one SM and 16 slots) were not surveyed across the
   tools.

## F. What this forces or rules out in a design (all [inferred] from the facts above)

1. **A shard cannot be sized from the even spread.** Measured: the busiest (SM, warp slot) shard takes
   2.00 times the median and 1.50 times the even spread in every p32 launch; RoPE-K lane 0 exceeded the
   even spread on some launch (at least 45 against 42.7 per slot, 2,057 against 2,048 per SM). Zero drops
   on A1 with shards needs headroom that the existing data cannot bound from above.
2. **Only the global ring has a burst that is known in advance**: a launch's record count follows from
   its grid (16,384 for RoPE-K lane 0), so 256 KiB at 16 B (512 KiB at 32 B) holds one launch for
   certain; doubled for a switched buffer 512 / 1,024 KiB. Sharded keys need the same total times the
   headroom: 384 KiB at 1.50, and 512 KiB for (SM) at a power-of-two capacity (16 B, one buffer).
3. **Lane keys multiply memory by 32 for lane-0 tools unless the shards are sized or allocated
   unequally**: lane-0 records reach 8 of 256 (SM, lane) shards and 384 of 12,288 lane slots; sizing
   every defined shard for the RoPE-K lane-0 burst costs 8-16 MiB (16 B) against 0.25-0.5 MiB. For lane-0
   records (SM, lane) loads exactly like (SM), and lane slot exactly like (SM, warp slot).
4. **Small shards cannot hold a 10 ms window at llama.cpp's pace for every-thread records**: lane slot
   needs 2 per launch but 38 per 10 ms on p32 at the census pace and about 1,963-3,015 per used lane slot
   per 10 ms on mul_mat_vec_q [estimate]; the timed-drain capacity is set by the drain period and the
   launch rate, not by the key.
5. **Keys without the lane put 32 simultaneous reservations on one shard for every-thread probes** (all
   32 lanes arrive in one tick in every warp measured); (SM) adds up to 16 warps within 1 us and all 48
   within 100 us, the global ring up to 128 and 384. Keys with the lane see one writer per warp, and
   lane slot saw no second writer within 100 us at all. Exclusivity still has to come from an atomic
   (brief, section 3); what the key changes is how often that atomic is contended.
6. **Per-thread order across launches is lost by every key with a hardware position** (81.0% of
   consecutive launches change (SM, warp slot), 22.0% change SM). If the consumer is promised per-thread
   order it must come from the drain (all shards emptied between two launches) or from a field in the
   record; for mul_mat_vec_q there is no gap between launches to drain in (2.3-5.8 us).
7. **For mul_mat_vec_q the burst unit is a chain of launches, not a launch**: up to 1,245,184 records
   every thread (38,912 lane 0) arrive in 527.5 us with gaps of a few microseconds; and a quarter of the
   (SM, warp slot) shards are idle (288 in use), so the load per used slot is 1.33 times the 384-slot
   even spread.
8. **Windows measured under today's write understate the load of a cheaper write**: p32 at the census
   pace gives 1.6 times the whole-GPU 1 ms peak (32,768 against 20,448) and 2.4 times the 10 ms peak
   (311,296 against 128,000) [estimate].
9. **A cheap first check would close gaps 1-3**: one raw record run on RoPE-K lane 0 (2,162,688 records
   of 16 B = 34.6 MB with today's path, as item raw:p32 did for rms_norm) gives the per-launch maximum
   per SM and per slot directly. This reader did not run it (no GPU work in this task).
