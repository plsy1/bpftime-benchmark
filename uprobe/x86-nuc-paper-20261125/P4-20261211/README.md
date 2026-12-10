# P4 (12-11): kernel sslsniff probed past endbr64 on the unchanged kernel

Bare metal, Linux 6.12 (unpatched, no module), 16 B nginx, policy M, 10 s runs, n = 20 paired randomized rounds.
Legs: B, Kb0 (stock loader, wakeup 32), Kb4 (sslsniff-s4off loader, SSLSNIFF_FUNC_OFFSET=4), Kb0off (same loader, offset 0), L3port, Dallpc.
Predictions (plan/P4-PREDICTIONS.md) and the plan and analysis script were hashed before the run (plan/P4.sha256, 02:00:48 +09:00).

Result (plan/analysis-P4.txt): Q1-Q5 all held.
- Kb0 - Kb4 = 1.084 [1.039, 1.129] us/event; / H = 0.566 Fieller [0.547, 0.585] (H 1.915).
- Kb0off / Kb0 = 0.9983, 90% [0.9945, 1.0021]: equivalent within +-1.5%.
- Dallpc / Kb4 = 1.0586 [1.0527, 1.0645]. All 120 rows valid; maintenance timers paused and restored (plan/chain-events.txt).
libssl (Ubuntu 24.04, sha256 a40e7b67...): SSL_read 0x365d0 and SSL_write 0x36b40 start with endbr64, then push %rbp at +4.
loader/: sslsniff-s4off.c (func_offset from SSLSNIFF_FUNC_OFFSET), harness diff adding stage S4off, loader sha256.
