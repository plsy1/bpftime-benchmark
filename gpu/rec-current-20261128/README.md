# Record streams from GPU probes (1527): the current state (2026-11-28/29)

The first round of record streams ("做记录流", user, 11-28): today's record path measured on the
Orin before anything is designed. The path is map type 1527 (`GPU_RINGBUF_MAP`), written on the GPU
by helper 25 (`bpf_perf_event_output`, the trampoline's `_bpf_helper_ext_0025`: one fixed ring per
launch-linear thread index) and drained by the syscall server's poll function, which walks every
ring header on every call.

- Rules: `RULES-rec-current.md`, written before any run. Addendum 1 was saved before pass pre3
  (22:26) and addendum 2 before pre4 (22:30), both before the timed passes; addendum 1 re-describes
  the two-stream item after it had run in pre2 (its headings first gave 22:40 and 22:50: corrected
  there). How the rules were made: four read-only readers, a draft, two critiques (43 points), then a
  second review of the rules (14 findings; 12 upheld by skeptics, 2 of them in part): `survey/`. This
  write-up was then checked figure by figure by three read-only checkers (49 corrections applied).
- Build: the prototype worktree's `build-cuda` (built 16:19 on 11-28 from the code of 004216068,
  whose last commit changed only a README; proto/map-model-70f7bc1f; the record path is dev's).
  Nothing in bpftime was changed.
- Board: Jetson Orin Nano, sm_87, CUDA 13.2; cpu5 1,728,000 kHz, GPU 1,020 MHz, EMC 3,199 MHz checked
  before every item. Workload: llama.cpp 7874988, TinyLlama 1.1B Q4_K_M, llama-bench `-r 5` with
  warm-up, graphs on. Every timed item ran once in each of two passes, shuffled: l1 and l2 (47 items
  each), and for tg per thread (none-t, rec-t) t1 and t2 (2 items each).
- Validity: 0 of 98 timed runs invalid; all untimed pre-checks valid.
- Terms: an *attempt* is one helper-25 call; *delivered* = handed to the consumer; *dropped* = counted
  in the ring's `dropped` word (ring full, busy word taken, record too large); *silent* = the thread
  index is at or above the map's thread count: the helper returns without writing or counting.

## Summary

- **Accounting is exact, and integrity holds under one writer per ring.** On pt_victim every attempt
  ended as exactly one of delivered, dropped or silent; no record was duplicated, torn or out of
  order; full rings keep the oldest records. On llama.cpp delivered + dropped + predicted silent =
  the attempts predicted from the census, in every item.
- **Out of the box, almost everything is lost without a word.** kernelretsnoop's map with the default
  thread count (1,024) delivered 6.3-6.4% of rms_norm's records on a 32-token prefill (93.6% silent,
  0.03-0.05% counted drops) and 0.20% of RoPE-K's on a 512-token prefill (the rest silent). The silent
  loss left no log line and no count.
- **A record costs about 54 ns; copying it byte by byte instead of in 8-byte words is about 40 ns of
  that.** rms_norm, one 16-B record per thread: 54.0-54.9 ns per record over the same probe without
  the call. Replacing the byte-by-byte copy with 8-byte loads and stores saves 39.4-40.1 ns; the busy
  word 3.1-3.8 ns; the system fence 1.0-2.1 ns (the lower value at the resolution); the call itself is
  below resolution.
- **The ring layout and the record size cost more than the write itself.** The same 16-B record in a
  map of 128-B values (rings 39 KB apart instead of 6.9 KB, slots 136 B instead of 24 B) costs
  238-241 ns, 184-187 ns more (cause not measured); in that map each byte more costs 15.3-16.1 ns.
- **On real kernels the cost is large.** One record per thread takes rms_norm p32 from 1,378-1,379 to
  513-519 tokens/s, RoPE-K pp512 from 2,509-2,521 to 601-604, and mul_mat_vec_q tg128 from 68.0 (no
  agent; 46.7-47.0 with the probe but no record) to 0.80-0.84, all 15.7 billion records per process
  delivered. One record per warp leader takes tg128 to 9.7 tokens/s (the probe alone: 45.9-46.7),
  with 3.4-3.8% of records dropped.
- **gpu_ext's warp-leader setting** (32-B records, 44 entries) on RoPE-K pp512: 2,039-2,046 tokens/s
  against 2,509-2,521 (about 19% fewer), every record delivered (gpu_ext reported 90.7% lower prefill
  throughput for this setting on an RTX 5090, also with every record collected).
- **With nothing to read, the consumer's cost grows with the thread count; records add to it.** An
  idle poll walks every ring header: 90 µs at 16,384 threads, 10.75 ms at 720,896 (5.5 ns per ring,
  rising to about 15 at large thread counts), so there a 10 ms interval cannot be kept and the polling
  thread uses half a core. With every-thread records on tg, polls took about 30 ms and 0.74 of a core.
- **Two kernels sharing thread indices lose records.** With two streams running at once, 19.1% and
  48.0% of attempts (two runs) were dropped as busy-word collisions (counted). Without the busy word,
  27.9% vanished with a success return and 1.2% of the delivered records were torn.
- **Per hardware slot, demand is small for warp-leader records and large for every-thread records.**
  Spreading llama.cpp's own records evenly over the 384 warp slots [assumption; measured slots are
  uneven], a 1 ms drain needs on average 85 (p32), 1,365 per launch (pp) and 6,485 (tg) entries per
  slot for one record per thread; 3, 43 and 203 for one record per warp leader.

The sections below give the figures, then what was not resolved.

## 1. Accounting and integrity (k1, pt_victim, untimed; `analysis-k1.txt`)

Every record carried the thread index, the SM, warp slot and lane, the time, a per-thread sequence
number and a check word; side counts recorded each return code. 32-B records, 131,072 threads unless
stated.

| item | attempts (D16 / G8) | delivered | dropped (counted) | silent | checks |
|---|---|---|---|---|---|
| every thread, exit, never full | 1,601,536 / 230,400 | all | 0 | 0 | all hold |
| the same, 1 ms sleep between polls (each poll 1.4-1.5 ms, so about one poll per 2.5 ms) | 1,601,536 / 230,400 | all | 0 | 0 | all hold |
| entry probe | 1,601,536 / 230,400 | all | 0 | 0 | all hold |
| lane 0 only | 50,048 / 9,600 | all | 0 | 0 | all hold |
| 1 entry, drained at exit | 1,601,536 / 230,400 | 100,096 / 14,400 | 1,501,440 / 216,000 | 0 | each thread's first record kept |
| thread count 32 | 1,601,536 / 230,400 | 512 / 512 | 0 | 1,601,024 / 229,888 | silent = predicted |
| 40-B record into 32-B values | 1,601,536 / 230,400 | 0 | all | 0 | all counted as oversize |

- D16 = 16 launches of pt_kdiv (391 × 256, divergent exits), G8 = 16 launches of pt_kflat through a graph.
- The server's "(M in all)" line equals the counted drops exactly (P3), so drops on llama.cpp are read
  from it.

**Two streams (Q2).** pt_victim2: 8 blocks × 48 threads, 256 launches on each of two streams at once,
thread count 512, 512 entries (never full): every counted drop is a busy-word collision.

| run | attempts | delivered | collisions (counted) | unaccounted | torn records |
|---|---:|---:|---:|---:|---:|
| pre2 | 196,608 | 159,056 | 37,552 | 0 | 0 |
| pre3 | 196,608 | 102,257 | 94,351 | 0 | 0 |
| busy word removed (override, pre4) | 196,608 | 141,744 | 0 | 54,864 | 1,723 |
| shares | | | 19.1% / 48.0% | 27.9% (removed) | 1.2% of delivered |

The busy word turns concurrent writers' overwrites into counted drops. Surviving records of one
thread index are never closer than 85-86 µs with the busy word (pre2, pre3) and 62 µs without it
(pre4); none are within 2 µs. That the close attempts are the lost ones is inferred, not measured.

## 2. The cost of a record and its parts (rms_norm, `-p 32 -n 0`; `analysis-llama.txt`)

16,384 threads, 705,536 attempts per timed run, 288 entries (never full), drained at exit. Zero point
`none`: the same probe, the same record built and stored on the stack (P1: on the fall-through path in
PTX and SASS), helper 25 behind a branch never taken. Resolution per addendum 1: the largest of the
pass shifts of base, the item and its zero point, samples 3-5, and the A/A pair.

| item | tokens/s (l1 / l2) | ns per attempt over its zero point | resolution |
|---|---|---|---:|
| base (no agent) | 1,377.8 / 1,379.4 | | |
| none (record built, no call) | 1,350.6 / 1,353.6 | | |
| rec (16-B record) | 512.8 / 518.6 | 54.87 / 53.95 | 1.04 |
| the body (rec − call alone) | | 54.00 / 53.72 | 1.04 |
| byte copy replaced by 8-byte loads and stores (rec − o-word) | | 40.11 / 39.36 | 1.04 |
| CAS + exchange (rec − no busy word) | | 3.78 / 3.05 | 1.26 |
| `membar.sys` (rec − no fence) | | 2.15 / 1.05 (l2 at the resolution) | 1.04 |
| the call alone (returns 0 at entry) | | 0.87 / 0.23 | 0.89, within |
| entry probe (rec-te over none-te) | 516.4 / 522.2 | 54.27 / 53.12 (exit: 54.87 / 53.95; difference −0.60 / −0.83) | 3.28, within |
| live consumer, 10 ms polls (rec-live − rec) | 509.0 / 507.1 | 0.66 (within) / 1.98 | 1.04 |

- The parts are overrides of rec's own patched PTX; each logged "PTX override". o-nosys, o-word and
  o-nolock delivered all 4,233,216 records; o-ret, by design, none.
- They need not add up: no override isolates the `rem` (tail % entries), the two `membar.gl`, the
  volatile loads of tail and head, the volatile tail store or the address arithmetic, which stay in
  o-nosys, o-word and o-nolock. The three parts sum to 46.0 / 43.5 ns of the body's 54.0 / 53.7.
- o-word replaces the 24 byte stores and the 16 byte loads from the stack (in a loop) with one 8-byte
  store for the size word and two 8-byte loads and stores for the record: 73% of the record's cost.
  That registered host memory makes each byte store its own write is the likely reason [inferred].

## 3. Drops, silent calls, layout and size

| item | ns per attempt over `none` (l1 / l2) | resolution | note |
|---|---|---:|---|
| drop, rings of 16 (408 B apart) | 8.80 / 8.96 | 0.71 | timed runs are all drops (writes happen in the warm-up) |
| drop, rings of 1 (48 B apart) | 15.43 / 16.36 | 0.88 | 6.63 / 7.40 more than rings of 16; that the drop's atomics share cache lines is the likely reason [inferred] |
| silent (thread count 32) | 0.44 / 0.57 | 0.19 | includes the 8,640 of 4,233,216 attempts (thread indices 0-31) that write; not the silent path alone |
| 16-B record into 128-B slots (rings 39,192 B apart) | 238.5 / 241.0 | 3.71 | +183.6 / +187.0 over 16-B slots (6,936 B apart) |
| 56-B record, same map | 857.8 / 854.7 | 4.01 | +619 / +614 for 40 B: 15.5 / 15.3 ns per byte |
| 128-B record, same map | 2,041.5 / 2,043.5 | 3.84 | +1,803 for 112 B: 16.1 ns per byte |

- Tokens/s: 1,068-1,070 (drop16), 910-925 (drop1), 1,331-1,333 (silent), 165-167 (16 B into 128-B
  slots), 50.9-51.1 (56 B), 21.8-21.9 (128 B).
- Size over the three points: 16.1 ns per byte by least squares, intercept −30 ns [computed]; per byte
  15.3-15.5 ns from 16 to 56 B and 16.4-16.5 ns from 56 to 128 B.
- Why 128-B slots cost so much was not measured: ring spacing (6,936 → 39,192 B), slot spacing
  (24 → 136 B) and the map (108 → 612 MiB) all change together. Every lane of a warp writes to its own
  ring, so one store instruction touches 32 rings spread over 215 KB at 6.9 KB per ring and 1.21 MB at
  39 KB; address translation of registered host memory is a likely cause [inferred].

## 4. Warp leaders, real cells and the examples' settings

| cell, item | tokens/s (l1 / l2) | delivered / dropped / silent (each pass) | ns per record over its zero point |
|---|---|---|---|
| p32 base | 1,377.8 / 1,379.4 | | |
| p32 lane 0, 288 entries | 1,209.0 / 1,210.0 | 132,288 / 0 / 0 | 124.2 / 121.3 |
| p32 16 entries, 10 ms polls (examples' setting, enough threads) | 535.8 / 536.0 | 4,233,216 / 0 / 0 | 51.1 |
| p32 the same, 1 ms polls | 518.8 / 522.9 | 4,233,216 / 0 / 0 | 53.8 / 53.2 |
| p32 kernelretsnoop out of the box (1024-B values, 16 entries, 1,024 threads, 56-B record) | 1,007.2 / 1,014.6 | 268,857 / 1,479 / 3,962,880 and 268,164 / 2,172 / 3,962,880 | (6.3-6.4% delivered) |
| pp base | 2,521.4 / 2,509.2 | | |
| pp every thread, 16 entries, 10 ms | 604.0 / 600.8 | 69,206,016 / 0 / 0 | 55.2 / 55.8 |
| pp lane 0 | 2,113.0 / 2,115.1 | 2,162,688 / 0 / 0 | 87.7 / 92.0 |
| pp gpu_ext's setting (lane 0, 32 B, 44 entries) | 2,046.5 / 2,038.7 | 2,162,688 / 0 / 0 | 108.2 / 107.6 |
| pp kernelretsnoop out of the box | 2,355.4 / 2,336.2 | 135,168 / 0 / 69,070,848 | (0.20% delivered) |
| tg base | 68.04 / 67.99 | | |
| tg lane 0, 16 entries, 10 ms | 9.72 / 9.73 | 474,425,812 / 16,549,420 / 0 and 472,144,177 / 18,831,055 / 0 | 105.9 / 106.2 per attempt |
| tg every thread, 16 entries, 10 ms (passes t1, t2; gate 6.4 passed: projected 214 s) | 0.84 / 0.80 | 15,711,207,424 / 0 / 0 (both) | 47.5 / 50.2 |

- The silent figures on llama.cpp are predicted from the census (side counts are not used there).
- p32's lane-0 records cost more each (121-124 ns) than every-thread records (54-55 ns); a likely
  reason is that a warp's 32 records share one instruction stream [inferred, not measured].
- Against base (l1 / l2): pp lane 0 16.2% / 15.7% fewer tokens/s; gpu_ext's setting 18.8% / 18.8% (its
  zero point none-gx alone 3.8% / 3.9%); every thread 76.0% / 76.1%.
- tg every thread: 98.8% fewer tokens/s; every record delivered. The kernel ran slowly enough (about
  46 launches per second) that a poll cycle of about 39 ms (10 ms sleep + about 30 ms poll) saw at most
  about 2 records per ring against 16 entries [computed]. The loader ran 802 / 844 s (llama-bench
  796 / 838 s); the polling thread used 594 / 621 s of CPU.
- tg lane 0: 85.7% fewer tokens/s in both passes; 3.4% / 3.8% of the attempts dropped, with no reason
  recorded. At about 535 launches per second and a 26-35 ms poll cycle each lane-0 ring receives 14-19
  records per cycle against 16 entries, so full rings are the likely cause [computed]. The tool's own
  zero point (none-w: the lane check comes after computing the thread index; the record is built)
  already runs at 45.9 / 46.7 tokens/s: 22.1 / 21.3 tokens/s, or 32.5% / 31.3%, below base.
- Out of the box nothing reports the silent loss: no log line, no counter.

## 5. The consumer (part D: the loader alone; and in the cells)

Idle polls every 10 ms (sleep, then poll, as the examples), no victim, about 22 s (20 s plus the
log-quiet wait):

| threads | ring size | reserved | load | poll median | poll p99 | CPU per wall second |
|---:|---:|---:|---:|---:|---:|---:|
| 16,384 | 408 B | 6.4 MiB | 79 ms | 90.5 µs | 221 µs | 0.010 |
| 65,536 | 408 B | 25.5 MiB | 85 ms | 499 µs | 824 µs | 0.049 |
| 131,072 | 408 B | 51.0 MiB | 95 ms | 1.67 ms | 2.07 ms | 0.143 |
| 524,288 | 408 B | 204.0 MiB | 152 ms | 7.37 ms | 7.87 ms | 0.423 |
| 720,896 | 408 B | 280.5 MiB | 182 ms | 10.75 ms | 11.10 ms | 0.516 |
| 524,288 | 1,784 B | 892.0 MiB | 405 ms | 8.19 ms | 9.27 ms | 0.450 |

- About 14-16 ns per ring header at large thread counts (14.1-14.9 for 408-B rings, 15.6 for 1,784-B).
  Idle, the median poll passes 10 ms between 524,288 (7.37 ms) and 720,896 rings (10.75 ms), at about
  680,000 by interpolation. In the cells, polls of 524,288 rings already had a p99 above 10 ms: rec-ex
  19.5 / 19.7 ms, rec-gx 10.7 / 10.4 ms, none-gx 11.3 ms in l2.
- In the cells: pp's polls of 524,288 rings took a median 7.3-7.7 ms (408-B rings) or 8.2-8.4 ms
  (1,784-B) and about 10 s of CPU in a 23 s process with nothing to read (rec-ex: 12.7 s in 27 s);
  tg's 720,896 rings 10.7-11.0 ms (rec-w: 19 ms, 66 s of CPU in 108 s; rec-t: about 30 ms, 594-621 s in
  802-844 s).
- Polling empty rings cost no measurable throughput: decl-live − decl on p32 (0.15 / 0.14 ns per
  attempt, resolution 2.26) and decl − empty on pp and tg are within resolution. Draining records did
  cost measurably on p32: ex-1ms − ex 2.76 / 2.12 ns per attempt (resolution 0.70), rec-live − rec
  1.98 ns in l2 (resolution 1.04).
- The final drain of 4,233,216 records took 97 ms (43.6M records per second, one thread, light
  callback, GPU idle); in 128-B slots 109-112 ms whatever the record size.

## 6. Memory, sizing and start-up

- The map reserves (thread count + 1) × ((value + 8) × entries + 24) bytes (one ring is allocated and
  never used). The whole segment is committed and prefaulted in every agent item, whatever the map.
- Today's sizes grow with the grid: kernelretsnoop's layout at RoPE-K's 524,288 threads is 8,268 MiB,
  at the largest launch (4,194,304) 66,144 MiB; 16-B × 16 entries at the largest launch 1,632 MiB.
- **Too large a request (P2, 128 MiB segment):** above the space left, the server halves the thread
  count until it fits ("Clamped ... from 205600 to 102800"), a WARN in the server log only; threads
  past the new count are then silent [inferred from code; P2 ran no victim]. Above the whole segment,
  creation fails with ENOMEM and the tool does not start.
- Loading grows with the reserved bytes: 74-123 ms for p32's maps up to 108 MiB, 291-318 ms at 612 MiB,
  389-417 ms at 892 MiB.

## 7. Demand per SM and warp slot (Q9; `analysis-raw.txt`, `analysis-demand.txt`)

Measured, p32 rec (every record, under the probe's own slowdown):

| unit | records each (min / median / max) | most in any 1 ms | most in any 10 ms |
|---|---|---:|---:|
| SM (8) | 520,192 / 529,920 / 535,040 | 3,072 | 18,432 |
| warp slot (384) | 8,256 / 8,656 / 16,480 | 64 | 512 |

Computed from llama.cpp's own launch times (nsys census, no agent), records spread evenly over the 8
SMs and 384 slots [assumption]. In the measured p32 run the busiest slot received 1.9 times the median
slot's records in all and 1.5 times in the busiest 10 ms window, so these are per-slot means, not the
busiest slot's demand:

| kernel, rate | largest launch, per slot | per slot in the busiest 1 ms | in 10 ms | whole GPU, 1 ms peak |
|---|---:|---:|---:|---:|
| rms_norm p32, every thread | 42.7 | 85 | 811 | 32.8 M/s |
| RoPE-K pp512, every thread | 1,365 | 1,365 | 2,731 | 524 M/s |
| RoPE-K pp512, lane 0 | 43 | 43 | 85 | 16.4 M/s |
| mul_mat_vec_q tg128, every thread | 1,877 | 6,485 | 47,104 | 2,490 M/s |
| mul_mat_vec_q tg128, lane 0 | 59 | 203 | 1,472 | 77.8 M/s |

- A RoPE-K launch lasts 72 µs, so no drain fits inside it: for pp the binding figure is the records of
  one launch per slot.
- The single consumer drained 43.6M records per second at exit (p32: 16,384 rings, light callback, GPU
  idle); in tg rec-t it delivered about 19M per second. At llama.cpp's speed tg128 produces 1,668M
  records per second on average for every-thread records and 52M for lane-0 records (77.8M at the 1 ms
  peak): neither can be delivered by this consumer at any ring size.

## 8. Not resolved, and limits

- **A sparse record (ldr: global thread 0 of each launch of four kernels, 78,202 per process):** ldr
  − ldrf = 5.7 / 1.8 µs per record against a resolution of 3.4 µs (ldrf itself moved 0.054 s per run
  between passes); its fence (o-nosys) and call (o-ret) are within resolution. The about 28 µs per
  record in addendum 2 compared ldr with S8's cheaper filter and is withdrawn.
- **ldr with `GGML_CUDA_GRAPH_OPT=1`** (untimed): 78,202 delivered, 0 dropped, so no collision; llama.cpp's
  default log does not show whether it ran streams at once, so this is no evidence either way.
- On p32 the first timed sample is 0.78-1.00 of the median (0.78-0.95 outside the slow 128-B-slot
  items; 0.82 for base), as in S8. Medians are over all 5 samples; the resolution is the largest of
  the pass shifts of base, the item and its zero point, samples 3-5, and the A/A pair (addendum 1).
- One board, one build; pt_victim timed nothing. On llama.cpp drops are counted per ring without a
  reason (k1 splits full or busy from oversize, and the never-full two-stream items make every drop a
  collision); silent calls on llama.cpp are predicted from the census, not counted. Record latency
  (GPU time to the consumer) was not measured.

## Files

- `RULES-rec-current.md`, `survey/` (readers, draft, critiques, second review).
- `scripts/`: `pt_rec.bpf.c`, `p2.bpf.c`, `build_rec.sh`, `pt_loader_rec.c`, `pt_victim2.cu`,
  `run_rec1.sh`, `run_rec.sh`, `make_ovr.py`, `analyze_rec_*.py`, `pt_common.h.diff` (the spin kernel's
  set); `ovr-diffs/` (the overrides as diffs of the dumped PTX).
- `analysis-*.txt`, `gate.txt`; `out/` (driver logs per pass) and `runs/` (every run's logs,
  `rec.json`, side counts; the raw record files, the 64 MiB P2 array dump and the dumped PTX stay on the
  Jetson under `W/runs/` and `W/proto/rec/dump/`).
