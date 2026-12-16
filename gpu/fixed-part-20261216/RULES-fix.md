# Where the fixed 4.27 ms per token goes (2026-12-16)

User 12-16 ("查那 4.27 ms 花在哪"). Written before any run. Measurement only; no code change.

## The number

`gpu/b1-bulk-20261214`: block_sched on the record stream, llama.cpp tg128, mul_mat_vec_q, graphs
off: across 15 runs of three builds the extra time per token fits 4.27 ms + 8.95 ns x records
delivered (766k attempts per token, one per warp; 24.7M thread executions per token). 4.27 ms is
what the probe costs per token when nothing is delivered.

## Ladder (one probe object per step, all with the same two maps declared, so the record stream
and its delivery thread exist in every step)

1. `empty`: entry and exit probes return at once (the cost of entering two probes per thread).
2. `lane`: + `bpf_get_lane_id()` and the lane check (31 of 32 lanes leave here).
3. `nowrite` (gate's control): + the thread-local start time, two global-timer reads, the SM id;
   no record written.
4. `full`: + the record write (one reservation and store per warp) and its delivery.

Items in one pass (shuffled per pass), build `pace-fix-wip` (= 3d79fc533), llama-bench `-r 5`,
graphs off, E as for port-mmvq: `tg:base`, `tg:base-aa`, `tg:port-mmvq-empty`,
`tg:port-mmvq-lane`, `tg:port-mmvq-nowrite`, `tg:port-mmvq`. Two passes f1, f2.

## Reported

Added microseconds per token against `tg:base` per step and the difference between steps (the
step's own price), per pass; resolution = |base - base-aa|. Step 4 minus step 3 against
8.95 ns x 766k (6.86 ms): what remains is the write's fixed part. The agent's register-cap lines
per item (a step that changes the kernel's registers changes the whole kernel's speed).

## Predictions

- empty: about 2 ms of the 4.27 (gate measured the no-write probe at 13.7-14% of the token,
  about 2.2-2.3 ms).
- lane: within resolution of empty.
- nowrite: 2.2-2.5 ms.
- full: 11.1 ms (as the pace round); full - nowrite - 6.86 ms = the rest of the 4.27, about 2 ms:
  the reservations and the delivery's scan kernels.
