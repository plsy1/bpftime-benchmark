# Is a delivery without kernel launches worth building? Measured with the overflow channel (rules, 2026-12-18)

User 12-18 ("先测一下"): measure before choosing the fix for gpu/dq-20261218 (a blocking
legacy-stream cudaMemcpy holds the delivery's kernel launches). Written before any run.

The wait mode's overflow channel already delivers without a launch: writers put records in
pinned memory (words the host touches at .sys scope, reviewed 12-17/12-18), the host's drainer
reads them and makes no CUDA call. With the stream at 32,768 entries almost every record takes
that path. This measures what such a path costs end to end, as built; a purpose-built direct
read could be cheaper (fewer rounds and rings), not dearer in its write (same pinned stores).

## Items (bpftime, build ck-wip, block_sched: one 16-B record per warp at kernel exit)

- llama.cpp tg128, graphs off, -r 5: `base`; `scan-mmvq` (E 67,108,864, every record through
  the scan); `ovf-mmvq` (wait flag, E 32,768, round 4 MB); `ovfbig-mmvq` (wait flag, E 32,768,
  round 64 MB: fewer rings and waits, the write cost alone as far as it can be had);
  `scan-ropek` (E 4,194,304) and `ovf-ropek` (wait flag, E 32,768).
- hotspot 1024 x 1000 steps (500 launches, one blocking cudaMemcpy at the end): `base`;
  `scan` (E 4,194,304, as the coverage round: drops expected); `scanall` (E 33,554,432, holds
  every record: lossless without any pass during the copy); `ovf` (wait flag, E 32,768).
- Two passes, order shuffled per pass. Records and drops from each run's `rec.json`.

## Decision (stated before the runs)

- hotspot `ovf` must drop nothing; otherwise the no-launch path does not solve the problem.
- On `mul_mat_vec_q` (the high record rate), compare the throughput lost:
  - `ovf` within 1.15x of `scan`: the existing channel is good enough; the fix is to make the
    no-launch path the default delivery on integrated GPUs (small change, no new protocol).
  - between 1.15x and 2x: a purpose-built direct read may pay; `ovfbig` shows how much of the gap
    is rings and waits (removable) against the pinned writes (not removable).
  - above 2x: the 12-17 microbenchmark (pinned writes 6-18% slower) did not carry over; do not
    build; report and look at the other fix (the host turns the application's blocking copy
    into an asynchronous one).
- rope_norm (low rate): `ovf` within 1 point of `scan`.
