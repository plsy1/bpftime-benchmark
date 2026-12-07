# Predictions, end-to-end tax for DynamoRIO, uftrace and gVisor in nginx (2026-12-07, before any pinned run)
Smoke runs (3 s, unpinned, one each) were made only to check that each configuration serves; their numbers are not used.
Setup as lttng-e2e: nginx 1.26.3, one worker, TLS on 4043, 16 B, nginx on CPUs 2+6, wrk -t4 -c100 on CPUs 8-11,
CPUs 2/4/6 at 3.5 GHz, measure lock, 10 rotated rounds of 10 s (e2e2-run.sh, run-pinned.sh).

## DynamoRIO 11.3.0-1 (client dr/c1e2e.c wrapping SSL_read and SSL_write; 3 calls per request)
- D0 (drrun, no client) / B: 0.45-0.80 (DR observes every system call, ~250 ns each, and runs nginx and OpenSSL from
  its code cache).
- Dn (wrap, no query) / D0: 0.95-1.00.
- Dd (wrap + DR's cached thread ID, exact) / Dn: within 1% (a cached load).
- Ds (wrap + a raw gettid per call, option a) / Dd: 0.97-1.00 (3 x ~85 ns per request of ~15 us).

## uftrace 0.17 (PLT tracing of SSL_read/SSL_write, record to tmpfs)
- U0 / B: 0.75-0.95 (two traced calls' records per call through the PLT hook and the record pipe).
- U1 (+ string argument of SSL_write, checked against its cached map) / U0: 0.98-1.00 (one 42 ns check + copy).

## gVisor release-20261130.0 (systrap), host network not used: --network=none, nginx and wrk both inside the sandbox
- G / B (same arrangement natively, nginx and wrk on the same CPUs): 0.15-0.45 (every system call of both, ~10 per
  request on the server side, served by the Sentry at ~31x a native call).
