# Delivery without kernel launches, measured with the overflow channel (2026-12-18)

User 12-18 ("先测一下"): measure before choosing the fix for `gpu/dq-20261218` (a blocking
legacy-stream cudaMemcpy holds the delivery's kernel launches). Rules `RULES-dr.md`, written
before the runs. bpftime build ck-wip, block_sched (one 16-B record per warp at exit),
probes identical but for the wait flag (`pt_bs.bpf.c`, `pt_bs_wait.bpf.c`). Two passes.

| Item | Pass 1 | Pass 2 | Records |
|---|---:|---:|---:|
| llama.cpp tg128, no tool | 61.58 t/s | 61.66 t/s | - |
| mul_mat_vec_q, scan delivery (E 67 M) | 39.04 (36.6% lost) | 38.56 (37.5%) | 490,975,232 |
| mul_mat_vec_q, overflow channel (E 32,768) | **9.80 (84.1%)** | **9.77 (84.2%)** | 490,975,232 |
| the same, 64 MB rounds | 9.68 (84.3%) | 9.76 (84.2%) | 490,975,232 |
| rope_norm, scan | 61.22 (0.58%) | 61.11 (0.89%) | 451,264 |
| rope_norm, overflow | 61.11 (0.75%) | 61.19 (0.76%) | 451,264 |
| hotspot, no tool | 1,716.7 ms | 1,711.7 ms | - |
| hotspot, scan (E 4,194,304) | 1,971.0 | 1,885.6 | 4,194,304 of 29,584,000 |
| hotspot, scan (E asked 33,554,432) | 1,992.6 | 1,928.1 | 8,947,848 of 29,584,000 |
| hotspot, overflow | **15,502.4** | **15,226.3** | 29,584,000 (0 dropped) |

On mul_mat_vec_q about 105 M of the 491 M records went through the overflow (the rest through
the stream between passes); on hotspot 29.55 M of 29.58 M, with writers waiting 62,774 times.
The "hold every record" hotspot item got E 8,947,848, not 33.5 M: the 1 GB cap of the stream
(`BPFTIME_GPU_REC_MAX_MB`) limits it, so it dropped too.

## Against the rules

- hotspot, overflow: 0 dropped. Held.
- mul_mat_vec_q: overflow 84.1-84.2% lost against scan 36.6-37.5%, 2.3 times: **above 2x**. By
  the rule: do not build a delivery on this channel; the 12-17 microbenchmark (pinned writes
  6-18% slower) did not carry over to this path.
- rope_norm: within 1 point. Held.

## What the number covers

The cost is the overflow channel as built, not pinned writes alone: rounds 16 times larger did
not change it (9.68-9.76 against 9.77-9.80 t/s), so it is not the per-round handover; where the
time goes (the writers' waits for the host's drain, the drain's per-record copy into the
overflow queue, or the consumer) was not split. A delivery designed for reading in place (two
buffers as the stream has, the consumer's bulk path) is a different design and is not measured
by this. Decision left to the user.
