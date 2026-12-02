# The record stream end to end (rules, 2026-12-03, build step B7)

User 12-03 ("继续 B7"). PLAN.md step B7: the record probe of `rec-current-20261128`, its map
declared as 1534, on llama.cpp; every attempt in exactly one status-word term, records
delivered; then the five-map cost round with the real record stream (its rules are an addendum
written before those runs). Build: `bpftime-proto-70f7/build-cuda` at 08ff7993f (B1-B6 and both
reviews). Written before any run.

## Part 1: correctness on llama.cpp (untimed)

Probe `pt_srec.bpf.c` = `../rec/pt_rec.bpf.c` with the map's type a parameter: one exit probe on
one kernel, a 32-B record (word 0 = tid | SM | warp slot | lane | kernel, word 1 = globaltimer,
word 2 = 0, word 3 = check), `bpf_perf_event_output(NULL, &rb, 0, rec, 32)` on a 1534 map of
value size 32 (E = 32,768, the floor). Independent counts in a 1531 sum array `chk`: per kernel
k, `k*8 + 0` probe runs (attempts), `k*8 + 1` returns of 0 (OK), `k*8 + 5` any other return.

Items (llama-bench, TinyLlama 1.1B Q4_K_M, `-r 5`, graphs on; loader `pt_loader_srec`, batch
poll waiting up to 10 ms for the producer's wake-up, final drain after the victim's exit):

| item | kernel, workload | rate |
|---|---|---|
| `tg:chk-t` | `mul_mat_vec_q`, `-p 0 -n 128` | every thread |
| `tg:chk-w` | the same | lane 0 |
| `pp:chk-t` | RoPE-K, `-p 512 -n 0` | every thread |
| `pp:chk-w` | the same | lane 0 |

What each must show (from `rec.json`, `chk.bin`, the client and server logs):
1. The routing pass made the call an emit call (client log "Record streams in ...: 1 output
   calls made emit calls, 0 made count calls, 0 left to the trampoline"), in every patched
   module that has the kernel.
2. ATTEMPTS = chk attempts (every attempt in exactly one term), and ATTEMPTS = RESERVED + OPEN +
   DROP_FULL + DROP_CLOSED + DROP_SIZE + DROP_ALIGN + DROP_UNROUTED with OPEN = 0 after the exit.
3. RESERVED = chk OK = ENQUEUED + PENDING + DROP_NO_ROOM + DROP_EXIT_QUEUE_FULL +
   LOST_PENDING_AT_EXIT, with DROP_NO_ROOM = 0, PENDING = 0.
4. ENQUEUED = CONSUMED = records the loader received; every record whole (check word, size 32),
   no tid out of range, no record twice (identical words 0-1).
5. FAULTS = 0, UNACCOUNTED_MAX = 0, READER_STATE = 0, EXIT_DELIVERY = 1, STATE = 2 (exited),
   OWNER_PID = 0, PRODUCERS_REFUSED = 0; chk's other returns = DROP_FULL + DROP_CLOSED + ...
   (= ATTEMPTS - RESERVED).
6. The application's own result unchanged in kind: llama-bench exits 0 and prints tokens/s.

Not concluded here: how many records a probe at this rate can deliver (that is a rate and a
consumer's speed, reported as observed: records, DROP_FULL, passes), or any cost (part 2).

Board as `rec-current`: cpu5 at 1,728,000 kHz, GPU 1,020 MHz, EMC unchanged, apt idle,
MemAvailable minus the segment at least 1,024 MiB, the GPU lock held, every run bounded.

## Part 1 outcome (before part 2 was written)

Passes t1, t2 (4 items): every check of part 1 held in every item (`analyze_srec.py`). tg every
thread made 15,711,207,424 attempts (the probe's count and ATTEMPTS equal), 105,054,208 kept and
delivered (0.67%); tg lane 0 19.4%; pp every thread 5.7%, lane 0 72.7%.

## Part 2 (written before passes s1, s2): the five maps with the real record stream

The four-map round (`../rcost`, addendum 3, passes m1, m2 on 004216068) put 1534 into the table
as a hand-written writer override without a reader. Here all five run as built on 08ff7993f, in
the same passes, by the same method (empty-probe zero point, one operation, every thread,
throughput drop, real kernels first).

- Probes `pt_mo5.bpf.c` = `../rcost/pt_mo.bpf.c` plus `MO_MAP=1534`: the exit probe writes one
  8-B record, `bpf_perf_event_output(NULL, &m, 0, &v, 8)`, on a 1534 map of value size 8 (E =
  32,768). 1530-1533 as before (built again here, same source and flags).
- Items per cell: `base`, `empty`, `empty-aa`, `empty2`, `mo1530`, `mo1531`, `mo1532`, `mo1533`,
  `mo1534` (the loader `pt_loader_srec` consuming with the batch poll during the run), and
  `mo1534-absent` (no consumer during the run: the queue fills, the shard is held, attempts are
  refused at the hint; drained at exit). Cells tg (`mul_mat_vec_q`, 720,896 threads) and pp
  (RoPE-K, 524,288). 20 items per pass, two passes s1, s2, shuffled; the other items with
  `../tools/pt_loader` as in m1, m2 (`mo1533` with `PT_PREFILL=m:1`).
- Read: every map item against `empty` (1530 against `empty2`); the framework (`empty`, `empty2`
  against `base`); A/A `empty` against `empty-aa`; resolution as addendum 1 of rcost (pass shifts,
  samples 3-5 max-min, A/A). For 1534 also: attempts, kept fraction, records delivered per
  second, passes, held passes (from its status words); and the difference `mo1534` against
  `mo1534-absent` (what delivery adds to the writer's own path).
- Validity: rc 0 and tokens/s printed; 1531-1533 dumps as addendum 3; 1534: the routing line
  (one emit call, nothing left), the identities of part 1 (2, 3, 5), with a consumer ENQUEUED =
  CONSUMED = records received, without one HELD_PASSES above 0.
- Pre-check: `mo1534` and `mo1534-absent` once each per cell, untimed (`-r 1`).
- Not concluded: a comparison with the override numbers of rcost (the writer there kept every
  record it could reserve and nothing read it; here a reader runs and the queue bounds what is
  kept); any lane-0 rate (not in this table).
