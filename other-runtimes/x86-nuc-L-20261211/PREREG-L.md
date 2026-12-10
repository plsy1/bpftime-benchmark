# Preregistration: LTTng-UST kernel-context ledger (session L, 2026-12-11)

Written before any pinned measurement of these configurations. A 3-6 s unpinned pilot (one run per config, to
check that each switch works; perf syscall counts per event: getcpu 1.0, clock_gettime 1.0, process_vm_readv 0.67,
Lalla gettid 1.0) was run first; its throughputs informed the bands below and are not part of the results.

Setup: nginx 1.26.3, one worker on CPUs 2,6 at 3.5 GHz (pin-cpus.sh), wrk -t4 -c100 on 8-11, 16 B page, TLS.
LTTng-UST 2.13.10 (our getenv fix), probe libsslprobe.so (sha256 ef761dc5...), libidc.so (5a784c4f...),
plugins libgetcpu-syscall.so (511407d6...), libclock-syscall.so (c63a6fc4...). Session: discard mode, 16 x 1 MiB
sub-buffers, output to /dev/shm (consumer drains), contexts vtid vpid procname vuid. Three probed calls per request.

Configs (12): B, P0, Lown, Lcache, Lsys, Lsec, SEC, Lgcpu, Lclk, Lpvr, Lrt, Lalla (see e2e-run2.sh).
Design: 10 rounds x 10 s, config order rotated per round (run-pinned2.sh), under the measure lock.
Estimate: per contrast, the paired mean of (1/rps_a - 1/rps_b) / 3 per round, in ns per probed call, with a 95%
t-interval (n = 10); throughput ratios as paired GMR. A prediction holds if the paired mean lies inside its band.
L6 is an equivalence test: TOST at 90% with margin +-1.5% of throughput.

| id | contrast | kind, option | predicted band (ns per probed call) |
|---|---|---|---|
| L1 | Lsys - Lcache | K1 (a) vs (b): four identity queries by system call | +350 .. +650 |
| L2 | Lsec - Lcache | K1 (c) vs (b): change notification | +30 .. +140 |
| L3 | Lgcpu - Lown | K2 (a): getcpu by system call instead of rseq/vDSO | +60 .. +180 |
| L4 | Lclk - Lown | K5 (a): clock_gettime by system call instead of vDSO | +60 .. +200 |
| L5 | Lpvr - Lown | K3 (a): the probe's 16 B copy checked by process_vm_readv (2 of 3 calls) | +150 .. +400 |
| L6 | Lrt - Lown | K4: consumer polls (read timer 100 ms) instead of per-sub-buffer wakeup | equivalent, +-1.5% |
| L7 | Lalla - Lcache vs L1+L3+L4+L5 | closure: all (a) options together vs the sum of their prices | measured within +-20% of the sum |

Descriptive (no prediction): Lown - P0 (tracing with a session), P0 - B (probe without session), SEC - B (filter
alone), Lcache - Lown (our cache vs LTTng's own). Delivery audit per run: events recorded + discarded vs 3 x requests.
Exactness (separate, preregistered in PREREG-L-exact.md): the existing libc-bypassing test under Lown, Lcache, Lsys
and Lsec, three runs each.
