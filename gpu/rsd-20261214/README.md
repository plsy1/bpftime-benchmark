# Where the record stream drops at high volume (2026-12-14)

Rules: `RULES-rsd.md` (hypotheses before the runs; A1 on the profiling method). Diagnosis only:
no code changed. Case from `gpu/neutrino-baseline-20261214`: our block_sched port on
mul_mat_vec_q, tg128, about 766k records per token, dropped about half its records as
stream-full. Build R2, llama-bench tg128 `-r 2`, graphs off, one run per configuration (untimed).

## Answer

The delivery thread copies every record by itself into the CPU queue (`consume` →
`write_entry`, one `memcpy` per record), and the pass scheduler never starts a pass sooner than
4 x the last pass's CPU work. Together they cap the delivery thread at about a fifth of a core, so
delivery has a throughput ceiling of roughly 17M records per second here. The kernel produces
about 33M per second, so about half is dropped at reservation, whatever the stream size. Neither
the consumer (the loader's queue room) nor the CPU as a whole is the limit, and the GPU side is not needed to
explain the drops (H3 not run).

## Evidence

Stream-size ladder (each run: 196,849,664 attempts = 3 llama-bench runs of mmvq records):

| E | Queue | Passes | Enqueued | Dropped (full) | t/s |
|---:|---:|---:|---:|---:|---|
| 32,768 | 65,536 | 1,324 | 32.0M | 83.8% | 46.7 |
| 262,144 | 524,288 | 694 | 89.9M | 54.3% | 42.9, 43.0 |
| 1,048,576 | 2,097,152 | 438 | 90.9M | 53.8% | 42.9, 43.0 |
| 4,194,304 | 8,388,608 | 107 | 95.9M | 51.3% | 42.1, 42.7 |
| 8,947,848 (cap) | 17,895,696 | 96 | 100.8M | 48.8% | 41.6, 42.8 |

- Above 262,144 the drop fraction barely moves (54 → 49%) while E grows 34 times: a ceiling in
  records per second, not in buffer size. At 32,768 the buffer itself is the limit (one buffer per
  5 ms period is at most 6.5M records per second).
- HELD_PASSES 0 in every run (a held pass = the other buffer free but no grant for lack of queue
  room): the queue never held a seal back, so the consumer is not the limit (H2 rejected). The
  loader itself was not profiled (the sampler's `pgrep` matched the shell, not the loader).

CPU during generation (cap, per-thread time series every 0.5 s, `out/prof2-ecap.series.csv`):

- The delivery thread: 20.3% of a core over the 5.5 s of generation. The application's main
  thread about 17%. No thread near a full core, so H1 as written ("delivery near one core") is
  wrong in its prediction, but its mechanism holds: the 4x guard holds the delivery thread to at
  most about 20% (one unit of work, then four units of wait).
- User-space profile of llama-bench over the same span (`out/perf-gen-ecap.txt`): the delivery
  thread's samples are `write_entry` 24.9%, `consume` 15.1%, `memcpy` 8.6% and `memset` 2.8% of the
  process; the application's own threads are a few percent each.
- Per record: about 1.1 s of delivery CPU for about 100M records, about 11 ns each. A fifth of a
  core / 11 ns ≈ 18M per second, against about 33M per second produced: about half dropped,
  as measured (48.8%).

## What would change it (not done; a later round, to decide)

- Bulk delivery: move records in runs (one copy per contiguous block of slots, or let the
  consumer read the sealed buffer's staging directly) instead of one `write_entry` per record.
- The guard: 4x CPU work is what keeps delivery at a fifth of a core; a different bound (or a
  second delivery thread) raises the ceiling at the price of more CPU.
- Not settled here: where the 31.7% slowdown of this cell comes from. The delivery thread's 20%
  of a core is not obviously the cause (the GPU is the bottleneck of tg); the producers' 766k
  reservations per token and the scan's memory traffic are the other candidates.

## Profiling notes

`perf record -a` is refused (`perf_event_paranoid` 2); user-space `perf -p` works. The first
profiled runs (`out/prof-e*.threads.txt`) caught llama-bench's start-up (the PTX passes'
regex, one thread at a full core for 7 s), not the generation; the second used a whole-run time
series and `perf report --time 62%-98%`.
