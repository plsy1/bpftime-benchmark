# The record stream's delivery pacing (2026-12-16)

User 12-16 ("先改交付节奏"). Written before any change to the code.

## What is known (untimed runs, llama.cpp tg128, mul_mat_vec_q, E = 8,947,848, trace on)

- Neutrino host, build x5f-5442de08b: drops in 4 of 4 runs (no load 3.2%, 2.8%; 3 busy loops
  2.6%; 6 busy loops 37%). On 12-15 (build p1-28652443f, the shim of then) 0 of 11. The p1
  libraries cannot run under today's shim (the probe fails), so layer vs shim is not separated;
  the delivery's scheduling code is the same in both builds (only moved, step X4).
- bpftime host: x5f 0 drops (792 passes, one excursion to 1.64 M records that recovered), p1 0.
- The failing trace (tr/tg-mmvq-L0.trace): steady passes of about 210 k records, 1.3 ms work,
  6.8-7.6 ms apart, mostly set by the guard (next pass no sooner than 4 x the last pass's work).
  At 33 M records/s and about 6 ns per record the delivery needs about 20% of a core, the guard's
  cap: the loop's gain (5 x cost x rate) is about 1. One pass at 2.04 ms started a doubling:
  317 k, 698 k, 1.4 M, 2.8 M, 5.5 M, 8.9 M records (the last a full buffer, 3.16 M dropped), with
  the cost per record at 12.4-12.9 ns in the growing passes.

## The trade (decided here, before the change)

At this record rate "no drops" and "at most a fifth of a core" cannot both hold with margin.
**Records come first**: the guard keeps the thread at a fifth of a core only while that drops
nothing; otherwise the thread delivers at the rate records arrive (bounded by one core), and
the timed check reports its CPU share instead of ruling on it.

## The change (candidate, one commit)

1. The guard measures the pass's work as the delivery thread's CPU time (launch and consume),
   not wall time (the documented meaning; preemption no longer lengthens the wait).
2. Fill bound: the guard never puts a pass later than the time at which, at the rate the last
   pass saw (records taken / time since the pass before), half of E would be waiting.
3. Trace-only test hook: `BPFTIME_GPU_REC_TRACE_KICK=<pass>:<ms>` spins the delivery thread for
   that long in that pass's consume (only with the trace on), to start the runaway on purpose.

## Checks

- Deterministic reproduction: x5f vs the change, Neutrino and bpftime hosts, kick at pass 40
  for 4 ms (trace on): x5f grows to a full buffer (drops); the change has no drops and its
  passes stay at or under E/2.
- Drops: Neutrino mul_mat_vec_q (trace off) 5 runs, E at the cap: 0 drops in every run; bpftime
  2 runs: 0; E = 262,144 on bpftime: drops not more than x5f's in the same pass.
- Patched PTX of the 71 reference objects unchanged (host-only change); suites as before
  (record stream 27/27, GPU 81/81 + 1/1, nv_attach 127 of 128 with the known failure).
- Timed, bpftime host, against x5f in the same pass, two passes (the B2 cells: rope_norm tg and
  pp, mul_mat_vec_q tg at the cap): no cell slower beyond resolution, except that mul_mat_vec_q
  may be slower by the price of extra records delivered (8.95 ns each, plus resolution). The
  delivery thread's CPU share reported per cell.

## Predictions

- bpftime cells unchanged within resolution (they were not at the fill bound).
- Neutrino: 0 drops; passes about 210 k records; when the fill bound binds, the thread above 20%.
