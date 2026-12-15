# P: the record stream's delivery pacing (2026-12-15)

Plan gpu/extract-plan-20261214, step P (decision D4: its own step). Written before any change.
Layer at 05091245a. User 12-15: "先改节奏规则" (before Gate G).

## Problem (from gpu/x3-neutrino-20261215)

The delivery never starts a pass sooner than 4 x the last pass's work (`due_ns`: guard =
last_pass_ns + 4 * work_ns, work_ns = wall-clock time of the launch call plus the consume step).
On mul_mat_vec_q (llama.cpp tg128, about 30 M records/s while generating, E = 8,947,848) bpftime
runs about 570 passes of about 1 ms and drops nothing; Neutrino hosting the same layer ran about
80 passes of about 14 ms in three of five runs and dropped 0.7-2.1%. The CLAUDE.md/README wording
says "CPU work"; the code measures wall-clock time.

## P1 diagnosis (before any design)

An opt-in per-pass trace in the delivery (`BPFTIME_GPU_REC_TRACE=<file>`; off: one predictable
branch per pass, nothing else changes): per pass the launch time, flags, the job row and kind,
took/enqueued, the queue's used entries and reserve, the wall-clock work_ns, the delivery thread's
CPU time for the same span (CLOCK_THREAD_CPUTIME_ID), and the due time with the term that set
it. Written at exit. Runs: mul_mat_vec_q tg128, one repetition, on bpftime (2 runs) and Neutrino
(3 runs, reader 10 ms). Question: where the dropped records are counted (DROP_FULL, DROP_CLOSED,
NO_ROOM, ...) and what the passes before the first drop looked like on each host.
P1 changes no behaviour: check that the 71 objects' PTX and the mul_mat_vec_q record counts
with the trace off equal X0's.

## P2 the change

Designed after P1, with its own predictions, written here as an addendum before it is built.
Checks: suites as X2; records on bpftime as X0 (all three cells); mul_mat_vec_q on Neutrino in
five runs with 0 drops; timed on bpftime against the frozen X2 fixed build in the same pass (three
cells, two passes, the X2 rule with its third-pass tie-break): no cell slower beyond resolution.
