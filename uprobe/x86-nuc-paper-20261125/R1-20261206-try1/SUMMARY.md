# R1-20261206 — kernel sslsniff on a BPF ring buffer (reviewer A W1b), x86, 16 B, n = 20
Plan plans/R1.txt; expectations plans/R1-EXPECT.md (first sha 39907fe0, fixed before any run; one line appended at
23:0x noting the switch to S4rb2 before any main run). Loader sslsniff-s4rb2 (scripts/build-sslsniff-rb2.sh): 1 MiB ring
buffer (= 16 pages x 16 CPUs of perf buffer), losses counted per CPU in the program. S4rb (first build) never drained
the ring under BPF_RB_NO_WAKEUP (libbpf's ring_buffer__poll drains only rings epoll reported): its smoke run delivered
0.35% (all losses counted) and is kept as raw/R1smoke-20261206-s4rb-superseded; s4rb2 calls ring_buffer__consume after
each poll. Timers paused and restored. 180 rows, 0 invalid; every kernel run delivers >= 99.965% (the usual pre-attach
events).
| leg | / batched perf kernel |
|---|---|
| K (stock perf) | 0.880 [0.875, 0.884] |
| K@S4rb2 (ring buffer, adaptive wakeup) | 0.892 [0.889, 0.896] |
| K@S4rb2 nowakeup, 1 ms poll | 1.014 [1.011, 1.017] |
| Dall / Dallpc | 1.354 / 1.238 |
| Dallpc + CAREFUL + SECCOMP | 1.211 |
| Olpc | 1.100 |
Against the best kernel (ring buffer, no wakeup): Dallpc 1.221 [1.217, 1.225]; Dallpc+CS 1.195 [1.190, 1.199];
Dall 1.335; Olpc 1.084. Expectations met except K@S4rb2 adaptive (0.892, predicted 0.90-0.99: close to the stock
perf kernel, as the consumer on its own CPU catches up and is woken for most records).
