# The record stream end to end, and the five maps in one table (2026-12-03)

Stage one of the record stream (map type 1534; design `gpu/rec-design-20261129/STAGE1.md`, build
steps B1-B6 and two independent reviews in `gpu/rec-design-20261129/build/`) runs as built on
bpftime `proto/map-model-70f7bc1f` at 08ff7993f. This round is build step B7: the record probe
of `rec-current-20261128` with its map declared as 1534, on llama.cpp (TinyLlama 1.1B Q4_K_M,
llama-bench `-r 5`, graphs on), first for correctness (part 1), then for cost beside the other
four maps of the model, all as built, in the same passes (part 2). Rules written before the runs:
`RULES-srec.md`.

## Part 1: every attempt counted once, every kept record delivered once

One exit probe on one kernel, a 32-B record with a check word, the probe's own counts in a sum
array (`chk`: attempts, returns of 0, other returns). The consumer is `pt_loader_srec`, the
batch poll waiting for the producer's wake-up.

| item | attempts | kept and delivered | refused (DROP_FULL) | kept | tokens/s |
|---|---:|---:|---:|---:|---:|
| tg every thread (`mul_mat_vec_q`) | 15,711,207,424 | 105,054,208 | 15,606,153,216 | 0.67% | 34.57 |
| tg lane 0 | 490,975,232 | 95,116,137 | 395,859,095 | 19.37% | 38.26 |
| pp every thread (RoPE-K) | 69,206,016 | 3,932,160 | 65,273,856 | 5.68% | 2,272.38 |
| pp lane 0 | 2,162,688 | 1,572,864 | 589,824 | 72.73% | 2,387.22 |

In every item all ten checks held (`analysis-e2e.txt`): the routing pass made the call an emit
call (nothing left to the trampoline); ATTEMPTS equals the probe's own count, and equals RESERVED
+ OPEN + the DROP words; RESERVED equals the probe's count of returns of 0, and equals ENQUEUED +
PENDING + the exit's words (all 0 here); ENQUEUED = CONSUMED = records received; every record
whole (check word, size), none twice, none out of range; FAULTS, UNACCOUNTED_MAX, DROP_NO_ROOM
and READER_STATE 0, EXIT_DELIVERY 1, STATE exited, the claim given back; the probe's other
returns equal ATTEMPTS - RESERVED. (tokens/s here include the check counters: not a cost.)

## Part 2: the five maps, every thread, against the empty probe

One operation per probe (`pt_mo5.bpf.c`: 1530 store then load in the thread-local area, 1531
add to key 0, 1532 add to the thread's own key 0, 1533 look up a prefilled key and add, 1534
write one 8-B record). 1534 twice: with the consumer polling during the run, and without one
(the queue fills, the shard is held, attempts are refused at the hint; drained at exit). Two
passes s1, s2, 20 items each, shuffled; all 40 valid (rc 0; 1534's identities held in each).

Median tokens/s (pass s1 | s2):

| item | tg (`mul_mat_vec_q`) | pp (RoPE-K) |
|---|---:|---:|
| no agent (`base`) | 68.03 \| 67.93 | 2,518.10 \| 2,501.56 |
| empty exit probe (`empty`) | 66.66 \| 66.64 | 2,501.11 \| 2,518.11 |
| empty entry and exit probes (`empty2`) | 65.42 \| 65.36 | 2,498.91 \| 2,517.73 |
| 线程本地 map(1530) | 63.95 \| 63.97 | 2,486.59 \| 2,484.70 |
| 求和数组(1531) | 63.31 \| 63.41 | 2,519.85 \| 2,503.87 |
| 每线程数组(1532) | 50.12 \| 50.11 | 2,244.76 \| 2,258.08 |
| 设备哈希表(1533) | 60.73 \| 60.25 | 2,513.56 \| 2,493.91 |
| 记录流(1534), a consumer | 58.69 \| 58.82 | 2,468.57 \| 2,468.17 |
| 记录流(1534), no consumer | 59.65 \| 59.66 | 2,510.64 \| 2,491.31 |

Drop against the zero point (1530 against `empty2`, the others against `empty`), per pass, and
the resolution (pass shifts, samples 3-5, the A/A pair):

| map | tg | pp |
|---|---|---|
| framework: empty exit probe vs no agent | 2.01 / 1.91% (res 0.16%) | within resolution |
| 1530 | 2.25 / 2.14% (res 0.62%) | 0.49 / 1.31% (res 0.75%) |
| 1531 | 5.02 / 4.85% (res 0.16%) | -0.75 / 0.57% (res 0.68%; signs differ) |
| 1532 | 24.81 / 24.81% (res 0.16%) | 10.25 / 10.33% (res 0.68%) |
| 1533 | 8.89 / 9.58% (res 0.79%) | -0.50 / 0.96% (res 0.78%; signs differ) |
| 1534, a consumer | 11.95 / 11.74% (res 0.21%) | 1.30 / 1.98% (res 0.68%) |
| 1534, no consumer | 10.52 / 10.47% (res 0.16%) | -0.38 / 1.06% (res 0.77%; signs differ) |
| 1534: delivery (consumer vs none) | 1.60 / 1.41% (res 0.21%) | 1.68 / 0.93% (res 0.77%) |

1530-1533 agree with the four-map round two days earlier on 004216068 (m1, m2: 2.8 / 2.7, 4.8 /
4.3, 24.7 / 24.6, 8.9 / 9.0% on tg).

1534 in these runs (from its status words, `analysis-mo5.txt`): on tg every thread 15,711,207,424
attempts per run, 64.1 million kept and delivered (0.41%) with a consumer, 98,304 without (two
buffers queued, one counted at exit); 2,168-2,169 passes, about 1.38 million records a second
over the run. On pp 69,206,016 attempts, 3.66-3.80 million kept (5.3-5.5%).

## What this shows

1. The accounting is exact at llama.cpp's scale: 15.7 billion attempts in one run, each in
   exactly one status-word term, equal to the probe's own count; 105 million records delivered
   whole, none twice. Nothing was lost uncounted in any run of either part.
2. At every thread on tg nearly every attempt is refused (the writer's hint finds the open
   buffer full): the delivery moves at most one buffer (E = 32,768) per pass, and passes come
   no sooner than four times the last pass's CPU work (the guard; a pass copying about 30,000
   records takes milliseconds), so about 1.4 million records a second reach the queue.
3. 1534's cost at this rate is mostly the writer's refusal path: 10.5% on tg without a
   consumer, 11.7-12.0% with one; delivery (passes, the copy, the consumer) adds 1.4-1.6
   points. Every attempt calls `__bpftime_recstream_emit` (a call, a load of the word, a count
   on its (SM, lane) shard). The inline drop path, cut from stage one (STAGE1 section 9, SPEC
   11.2), is the candidate that removes the call for refused attempts.
4. On pp (an ordinary workload) 1534 costs 1.3-2.0% with a consumer; without one, like 1531
   and 1533, it shows no consistent drop (one pass a little faster, the other a little slower,
   each about at the resolution); 1530 0.5-1.3%, 1532 10.3%.

Not concluded here (as the rules say): a comparison with the override numbers of
`rec-cost-20261201` (another probe and no reader there); any lane-0 cost.

## Files

- `RULES-srec.md` (parts 1 and 2, the part 1 outcome written before part 2).
- Probes and tools: `pt_srec.bpf.c`, `pt_mo5.bpf.c`, `pt_loader_srec.c`, `build_srec.sh`;
  drivers `run_srec.sh` (part 1), `run_mo5.sh` (part 2; it reuses `../rec/run_rec1.sh`).
- Analyses: `analyze_srec.py` -> `analysis-e2e.txt`, `analyze_mo5.py` -> `analysis-mo5.txt`.
- `out/`: the drivers' logs (t1, t2, mo5-pre, mo5-s1, mo5-s2); `runs/`: each run's meta, logs,
  `rec.json` (with 1534's status words), `maps.json`, `chk.bin`.
