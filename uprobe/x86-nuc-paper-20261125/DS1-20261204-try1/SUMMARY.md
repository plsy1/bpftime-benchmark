# DS1-20261204-try1: kernel change notification through seccomp in Tern (x86 NUC, nginx 16 B, policy M)

Build: ladder/dsec-6b6b247e @ e03e088f (Dnext 6b6b247e + BPFTIME_SECCOMP_NOTIFY; local, not pushed); builds/dsec, dsecpc.
Plan: plans/DS1.txt (exploratory). n = 20 (rounds 0 + 1), all 160 rows valid, no noisy core. Maintenance timers paused
for the session and restored (timers-paused-20261204/). Correctness of the mode: e5/results/I8s-20261204.SUMMARY.md (every
cell as predicted; only /proc comm writes remain wrong). Mode confirmed on in nginx during the run: master and worker
Seccomp 2, NoNewPrivs 1, helper running as root.

| leg | vs batched kernel (GMR, 95% CI) | exact identity? |
|---|---|---|
| Dsecpc + CAREFUL (inexact for raw syscalls) | 1.2414 [1.2335, 1.2493] | no (raw clone/setresuid wrong) |
| Dsecpc + CAREFUL + SECCOMP_NOTIFY | 1.2153 [1.2074, 1.2232] | yes, except /proc comm writes |
| Dxn + BPFTIME_DIAG_EXACT (exact Tern: system calls) | 0.9842 [0.9794, 0.9890] | yes |
| Dnpc (paper's checked Tern) | 1.2338 [1.2249, 1.2427] | no |
| Dsec + CAREFUL (unchecked) | 1.3602 [1.3532, 1.3672] | no |
| Dsec + CAREFUL + SECCOMP_NOTIFY (unchecked) | 1.3374 [1.3290, 1.3458] | yes, except /proc comm writes |

Paired differences:
- notification, checked: +0.132 us/event (95% CI 0.094-0.169), throughput 0.9790 [0.9731, 0.9849]; not equivalent at
  +-0.084 us/event (TOST), i.e. measurable, about 2%.
- notification, unchecked: +0.095 us/event (0.062-0.129), 0.9833 [0.9774, 0.9891].
- exactness by system calls (Dxn vs Dsecpc+CAREFUL): +1.602 us/event (1.558-1.646).
- exact by notification vs exact by system calls: 1.2348 [1.2284, 1.2413] the throughput.
System calls per request (round 2, perf, 3 reps each): 10.02 with and without the mode (no notified call per request);
the cost is the filter on each of the ~10 system calls per request (~18 ns each in isolation, c1-hidden-tax/seccomp).
