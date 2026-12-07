# End-to-end tax in nginx: DynamoRIO, uftrace, gVisor (2026-12-07, x86 NUC)
Predictions PREDICTIONS-e2e2.md (written before the pinned run; 3 s unpinned smokes only checked that each serves).
Setup as lttng-e2e: nginx 1.26.3, one worker, TLS on 4043, 16 B; nginx on CPUs 2+6, wrk -t4 -c100 on 8-11; CPUs 2/4/6
at 3.5 GHz; measure lock; maintenance timers paused and restored (timers-restore.txt); 10 rotated rounds of 10 s
(chain-e2e2.sh, run-pinned.sh, e2e2-run.sh); analysis analyze.py -> analysis-r10.txt. 3 probed SSL calls per request.
Tools in ../tools (DynamoRIO 11.3.0-1, runsc release-20261130.0 + gvisor-bin sidecars). DR client dr/c1e2e.c.

| comparison | paired ratio [95% CI] | added |
|---|---|---|
| D0 drrun, no client / B native | 0.640 [0.635, 0.646] | +2.0 us per call |
| Dn wrap SSL_read/SSL_write / D0 | 0.923 [0.915, 0.932] | +462 ns per call |
| Dd + DR's cached thread ID (exact) / Dn | 0.999 [0.993, 1.005] | +6 ± 34 ns |
| Ds + raw gettid per call / Dd | 0.982 [0.975, 0.988] | +113 ± 41 ns |
| U0 uftrace PLT tracing / B | 0.700 [0.695, 0.706] | +1.52 us per call |
| U1 + string argument (cached maps check) / U0 | 0.991 [0.986, 0.995] | +49 ± 22 ns per call |
| G nginx + wrk in gVisor (systrap, --network=none) / Bn same natively | 0.182 [0.180, 0.184] | +48 us per request |
Against predictions: within range except Dn/D0 (0.923, predicted 0.95-1.00) and U0/B (0.700, predicted 0.75-0.95).
Reading: DynamoRIO's exactness (observing every system call from its code cache) costs nginx 36% before any
instrumentation, after which its exact cached ID is free and a system call per query costs 1.9%; uftrace's cached
argument check costs 1% (its unit price, 42 ns, as measured in isolation); in gVisor every system call of the server and
client goes to the Sentry.
Incident: an earlier gVisor attempt with `runsc --network=host do`, stopped by a timeout, left a netns, veth, route and
NAT rule on the host (removed with the user's OK, 12-07). Only --network=none is used; host network unchanged after the run.
