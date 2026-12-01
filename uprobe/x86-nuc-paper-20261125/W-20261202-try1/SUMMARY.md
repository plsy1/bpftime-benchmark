# W-20261202-try1: kernel consumer policies vs Tern, CPU per request (x86, exploratory)

Protocol: `harness/PREREG-W.md` (written before the run; sha256 in PREREG-W.sha256). Plan `plans/W.txt`:
12 legs x (1 warm-up + 20) reps x 10 s, 16 B, policy M (nginx CPUs 2/6, consumer CPU 4, wrk on E-cores 8-11),
rotated order. Session 2026-12-02 01:0x-02:19 JST, maintenance timers paused (restored afterwards), frequency
pinned and checked before and after (PASS). 252 rows, all audit-valid.

New loader `sslsniff-s4poll` (scripts/build-sslsniff-poll.sh, sslsniff-src/sslsniff-poll.c): sslsniff-s4's BPF object
(objdump identical apart from the path header) with two loader options: SSLSNIFF_PB_WATERMARK=B (perf wakeup_watermark,
raw perf buffer) and SSLSNIFF_POLL_US=N (napping consumer: epoll_pwait2 with an N us timeout, then drain all buffers).

Reported lost records occur in bursts in a few runs of every leg, kernel and Tern alike, as in C2-n1/C2-n2; all are
reported (audit-valid). Smokes: W-smoke, W-smoke2 (the napping legs first used nanosleep, then the epoll nap).

Result (analyze_w.py, analysis-w.md): every kernel consumer policy is within 0.6 % of Kb; the best (nap 100 us +
watermark) is 1.0057x Kb [1.0017, 1.0097]. Checked Tern / best kernel 1.2309 [1.2235, 1.2383] (/Kb 1.2379; C2 1.2405);
exact checked Tern / best kernel 0.9832 [0.9783, 0.9881] (/Kb 0.9888; C2 0.9868). CPU per request (all cores,
busy x wall / requests): B 29.16, Kb 39.03, checked Tern 35.03, exact Tern 38.46 us; consumer Kb 1.55, Tern 1.78 us.
Not measured: delivery latency of the new kernel legs.

## Throughput and losses (valid rows only)

| leg | n valid/all | req/s mean | reported lost / run (mean, max) | unreported ev / run (max) |
|---|---|---:|---:|---:|
| B (untraced) | 20/20 | 108,971 | 0.0, 0 | 0 |
| K (wakeup per sample) | 20/20 | 58,008 | 18.1, 175 | 2 |
| Kb (wakeup every 32) | 20/20 | 65,695 | 139.8, 889 | 2 |
| K wakeup every 64 | 20/20 | 65,622 | 104.5, 614 | 2 |
| K wakeup every 128 | 20/20 | 65,740 | 145.0, 512 | 2 |
| K wakeup every 256 | 20/20 | 65,790 | 112.5, 1063 | 2 |
| Kwm (watermark 32 KiB) | 20/20 | 65,865 | 216.5, 764 | 2 |
| Knap (nap 100 us, no wakeup) | 20/20 | 65,961 | 45.9, 275 | 2 |
| Knapwm (nap 100 us + watermark) | 20/20 | 66,069 | 69.2, 570 | 2 |
| Tern checked | 20/20 | 81,326 | 93.9, 523 | 0 |
| Tern unchecked | 20/20 | 89,248 | 162.3, 1254 | 0 |
| Tern exact, checked | 20/20 | 64,958 | 61.6, 844 | 0 |

## Paired GMRs (95 % CI), x = per-event difference in us

| contrast | n | GMR [95 % CI] | dx us/event [95 % CI] |
|---|---:|---|---|
| K (wakeup per sample) / Kb (wakeup every 32) | 20 | 0.8830 [0.8796, 0.8864] | +1.009 [+0.977, +1.040] |
| K wakeup every 64 / Kb (wakeup every 32) | 20 | 0.9989 [0.9961, 1.0017] | +0.009 [-0.013, +0.030] |
| K wakeup every 128 / Kb (wakeup every 32) | 20 | 1.0007 [0.9961, 1.0053] | -0.005 [-0.040, +0.030] |
| K wakeup every 256 / Kb (wakeup every 32) | 20 | 1.0015 [0.9983, 1.0047] | -0.011 [-0.035, +0.013] |
| Kwm (watermark 32 KiB) / Kb (wakeup every 32) | 20 | 1.0026 [0.9988, 1.0064] | -0.020 [-0.048, +0.009] |
| Knap (nap 100 us, no wakeup) / Kb (wakeup every 32) | 20 | 1.0040 [1.0001, 1.0080] | -0.031 [-0.061, -0.001] |
| Knapwm (nap 100 us + watermark) / Kb (wakeup every 32) | 20 | 1.0057 [1.0017, 1.0097] | -0.043 [-0.073, -0.012] |
| Tern checked / K (wakeup per sample) | 20 | 1.4019 [1.3962, 1.4077] | -2.471 [-2.499, -2.443] |
| Tern checked / Kb (wakeup every 32) | 20 | 1.2379 [1.2331, 1.2427] | -1.463 [-1.487, -1.438] |
| Tern checked / K wakeup every 64 | 20 | 1.2393 [1.2337, 1.2449] | -1.471 [-1.501, -1.441] |
| Tern checked / K wakeup every 128 | 20 | 1.2371 [1.2299, 1.2443] | -1.458 [-1.497, -1.418] |
| Tern checked / K wakeup every 256 | 20 | 1.2361 [1.2297, 1.2425] | -1.451 [-1.485, -1.418] |
| Tern checked / Kwm (watermark 32 KiB) | 20 | 1.2347 [1.2281, 1.2413] | -1.443 [-1.478, -1.408] |
| Tern checked / Knap (nap 100 us, no wakeup) | 20 | 1.2329 [1.2265, 1.2394] | -1.432 [-1.467, -1.397] |
| Tern checked / Knapwm (nap 100 us + watermark) | 20 | 1.2309 [1.2235, 1.2383] | -1.420 [-1.460, -1.379] |
| Tern unchecked / K (wakeup per sample) | 20 | 1.5385 [1.5330, 1.5441] | -3.017 [-3.044, -2.991] |
| Tern unchecked / Kb (wakeup every 32) | 20 | 1.3585 [1.3533, 1.3638] | -2.009 [-2.034, -1.983] |
| Tern unchecked / K wakeup every 64 | 20 | 1.3600 [1.3554, 1.3647] | -2.017 [-2.041, -1.994] |
| Tern unchecked / K wakeup every 128 | 20 | 1.3576 [1.3513, 1.3640] | -2.004 [-2.036, -1.971] |
| Tern unchecked / K wakeup every 256 | 20 | 1.3565 [1.3508, 1.3623] | -1.998 [-2.025, -1.970] |
| Tern unchecked / Kwm (watermark 32 KiB) | 20 | 1.3550 [1.3497, 1.3603] | -1.989 [-2.015, -1.963] |
| Tern unchecked / Knap (nap 100 us, no wakeup) | 20 | 1.3531 [1.3478, 1.3584] | -1.978 [-2.004, -1.952] |
| Tern unchecked / Knapwm (nap 100 us + watermark) | 20 | 1.3508 [1.3453, 1.3564] | -1.966 [-1.994, -1.937] |
| Tern exact, checked / K (wakeup per sample) | 20 | 1.1198 [1.1153, 1.1243] | -0.922 [-0.954, -0.890] |
| Tern exact, checked / Kb (wakeup every 32) | 20 | 0.9888 [0.9839, 0.9936] | +0.087 [+0.049, +0.124] |
| Tern exact, checked / K wakeup every 64 | 20 | 0.9899 [0.9852, 0.9945] | +0.078 [+0.042, +0.114] |
| Tern exact, checked / K wakeup every 128 | 20 | 0.9881 [0.9831, 0.9931] | +0.092 [+0.053, +0.130] |
| Tern exact, checked / K wakeup every 256 | 20 | 0.9873 [0.9831, 0.9915] | +0.098 [+0.065, +0.130] |
| Tern exact, checked / Kwm (watermark 32 KiB) | 20 | 0.9862 [0.9818, 0.9906] | +0.106 [+0.072, +0.141] |
| Tern exact, checked / Knap (nap 100 us, no wakeup) | 20 | 0.9848 [0.9795, 0.9901] | +0.117 [+0.076, +0.158] |
| Tern exact, checked / Knapwm (nap 100 us + watermark) | 20 | 0.9832 [0.9783, 0.9881] | +0.130 [+0.091, +0.168] |

Best kernel variant by mean throughput: Knapwm (nap 100 us + watermark) (66,069 req/s)

## CPU per request, us (mean [95 % CI] over runs)

| leg | nginx | consumer | all CPUs (busy x wall) | all CPUs minus B's |
|---|---|---|---|---|
| B (untraced) | 9.12 [9.10, 9.15] | - | 29.16 [29.07, 29.25] | 0.00 |
| K (wakeup per sample) | 17.16 [17.11, 17.20] | 4.35 [4.32, 4.38] | 44.07 [43.95, 44.18] | 14.91 |
| Kb (wakeup every 32) | 15.15 [15.12, 15.18] | 1.55 [1.54, 1.56] | 39.03 [38.92, 39.15] | 9.87 |
| K wakeup every 64 | 15.16 [15.13, 15.20] | 2.26 [2.25, 2.26] | 39.62 [39.49, 39.75] | 10.46 |
| K wakeup every 128 | 15.14 [15.09, 15.19] | 1.98 [1.98, 1.99] | 39.39 [39.25, 39.53] | 10.23 |
| K wakeup every 256 | 15.12 [15.09, 15.15] | 1.88 [1.87, 1.88] | 39.30 [39.19, 39.41] | 10.14 |
| Kwm (watermark 32 KiB) | 15.10 [15.07, 15.14] | 1.78 [1.78, 1.78] | 39.16 [39.02, 39.29] | 10.00 |
| Knap (nap 100 us, no wakeup) | 15.09 [15.05, 15.13] | 1.56 [1.55, 1.57] | 38.98 [38.82, 39.14] | 9.82 |
| Knapwm (nap 100 us + watermark) | 15.07 [15.02, 15.11] | 1.57 [1.56, 1.58] | 38.86 [38.79, 38.94] | 9.70 |
| Tern checked | 12.24 [12.19, 12.29] | 1.78 [1.77, 1.78] | 35.03 [34.85, 35.22] | 5.87 |
| Tern unchecked | 11.15 [11.12, 11.18] | 1.76 [1.74, 1.78] | 33.35 [33.08, 33.61] | 4.19 |
| Tern exact, checked | 15.34 [15.28, 15.40] | 1.84 [1.84, 1.85] | 38.46 [38.17, 38.75] | 9.30 |
