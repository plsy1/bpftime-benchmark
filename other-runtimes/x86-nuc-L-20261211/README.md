# Session L: LTTng-UST kernel-context ledger (2026-12-11, NUC, x86 i5-1240P, Linux 6.12)

Preregistered: PREREG-L.md (sha256 8bf6f632..., 01:05:52+09:00) and PREREG-L-exact.md (cef966eb..., 01:06:28),
both written before the pinned runs; a 3-6 s unpinned pilot only checked that each switch works (perf counts).
Throughput: run-pinned2.sh 10 10 rL10.csv (measure lock, CPUs 2,4,6 at 3.5 GHz; 12 configs rotated); e2e-run2.sh.
Analysis: analyze2.py rL10.csv -> analysis-L10.txt. Exactness: exact/run2.sh, as root, 3 runs x 4 configs -> exact-L.txt.

## Ledger (ns per probed call, 3 per request; paired, 10 rounds, 95% CI; tracing itself Lown-B = +292 +- 33)

| kind | option | contrast | ns/call | ratio | share of tracing (292) | prediction |
|---|---|---|---|---|---|---|
| K1 identity | (a) 4 system calls | Lsys-Lcache | +486 +- 36 | 0.889 | 167% | L1 holds (350..650) |
| K1 identity | (c) change notification | Lsec-Lcache | +69 +- 38 | 0.983 | 24% | L2 holds (30..140) |
| K2 CPU | (a) getcpu system call | Lgcpu-Lown | +114 +- 29 | 0.971 | 39% | L3 holds (60..180) |
| K3 reads | (a) process_vm_readv (2 of 3 calls) | Lpvr-Lown | +390 +- 20 | 0.908 | 134% | L5 holds (150..400) |
| K4 wakeup | read-timer polling vs per-sub-buffer wakeup | Lrt-Lown | +30 +- 44 | 0.992 | n.s. | L6 MISS: not shown equivalent (90% CI 0.983..1.001) |
| K5 clock | (a) clock_gettime system call | Lclk-Lown | +156 +- 23 | 0.961 | 53% | L4 holds (60..200) |
| closure | all (a) together | Lalla-Lcache | +1048 +- 43 | 0.789 | 359% | L7 holds: 0.914 of the sum 1146 |

Descriptive: P0-B +92 +- 30 (probe without session); Lown-P0 +200 +- 33; SEC-B +65 +- 38 (filter alone);
Lcache-Lown +69 +- 36 (libidc's cache costs more than LTTng's own here; 12-04 snapshot-mode session: +22 +- 29, n.s.).
perf (pilot): getcpu 1.0, clock_gettime 1.0, process_vm_readv 0.67, gettid 1.0 system calls per probed call.
Delivery audit: every run, events + discarded = 3 x requests within 0.0001; discarded 0. LTTng batches wakeups per
1 MiB sub-buffer, so a per-event wakeup is not its design; polling instead changes nothing measurable (L6 inconclusive).

## Exactness (PREREG-L-exact.md): all four predictions hold, identical in 3/3 runs
Lown and Lcache: 4:tid/pid 5:tid/pid 6:tid/pid 7:tid 9:comm 10:comm 11:comm 12:uid. Lsys and Lsec: none wrong.
Scenario 8 (cold raw-clone thread) was not recorded in 9 of 12 runs (Lown, Lcache, Lsys; recorded and right in all 3 Lsec
runs); babeltrace2 reports no discarded events in any of the 12 traces (checked 12-11 as root).
