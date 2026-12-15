# P1: the record stream's delivery pacing, diagnosis (2026-12-15)

Step P of `gpu/extract-plan-20261214` (user 12-15: change the pacing rule before the three-way
timing). Rules: `RULES-p.md`, written before any change. bpftime 28652443f adds an opt-in per-pass
trace to the delivery (`BPFTIME_GPU_REC_TRACE=<file>`, written at exit; off: no change in
behaviour); frozen `builds/p1-28652443f` (with the two C libraries).

## Runs: mul_mat_vec_q, llama.cpp tg128, one repetition, E = 8,947,848

| Host | Runs | Passes | Dropped records |
|---|---|---:|---:|
| bpftime, trace on | 2 | 592, 590 | 0, 0 |
| Neutrino, trace on, reader every 10 ms | 3 | 455-464 | 0 in each |
| Neutrino, trace off | 3 | 479-497 | 0 in each |
| Neutrino, trace on, per-thread sampler running | 3 | 461-488 | 0 in each |
| (earlier, `gpu/x3-neutrino-20261215`) Neutrino, sync hooks, reader 10 ms | 3 | 82-83 | 0.7-2.1% |
| (earlier) Neutrino, reader 1 ms / 100 ms | 1 + 1 | 154 / 496 | 0 / 0 |

Per pass (`trace-summary.txt`; medians): records taken about 200 k (bpftime) and 213 k (Neutrino);
wall-clock work 1.2-1.3 ms, equal to the delivery thread's CPU time for the same span (no
inflation: the guard's wall-clock measure and the documented "CPU work" agree in these runs); time
between passes 6.8-7.0 ms. What set each pass's time: on bpftime the record timer 253-317, the
guard 127-162, an application synchronization 108-137; on Neutrino the record timer 157-191, the
guard 255-279, a synchronization 13-19 (Neutrino's shim sees fewer synchronizations than
bpftime's hooks; not investigated).

## Reading

The drops of the three earlier Neutrino runs (about 80 large passes) did not recur in eleven runs
since, under the same layer code (the trace aside) and the same shim; the record-stream suite
passes on the traced build (27/27). The earlier explanation (the guard's feedback pushing passes
to grow until a buffer fills) fits those three runs' pass counts but is not shown by a trace of a
failing run, and what made those runs differ is not known (nothing in the system log). There is
no reproducible failure for a pacing change to fix or be checked against.
