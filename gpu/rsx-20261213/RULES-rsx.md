# Why a large record stream costs more on tg128 (2026-12-13)

Written before any run of this round. User 12-13: "这个需要调查一下". `gpu/gpuext-port-20261213`:
kernelretsnoop on our record stream (1534) costs 0.88 / 0.89% on tg128 at the default size
(E = 32,768 records) and 6.91 / 6.74% when sized for a whole pp run (E = 2,162,688), every record
delivered in both; on pp512 the large stream is cheaper than gpu_ext's rings.

## Hypothesis (from the code, before measuring)

Each scanned delivery ("pass") launches `bpftime_rec_switch` (1 x 96 threads) and then
`bpftime_rec_scan` with (E + 255) / 256 blocks of 256 threads
(`nv_gpu_record_stream_agent.cpp`, `launch`). The scan loops over the n records written, so with
a large E almost every block reads the job and exits; but the grid, and its launch and scheduling
cost, grows with E: 128 blocks at the default size, 8,448 at 2,162,688. tg128 delivers often (its
synchronizes), so the per-pass cost repeats.

## Runs (untimed unless said)

- N1: nsys (`-t cuda`) of llama-bench tg128 `-r 1` with kernelretsnoop-port at both sizes (as
  `gpuext-port-20261213`, R1b), one process each: per run the launches, grid and summed duration
  of `bpftime_rec_scan` and `bpftime_rec_switch`; the passes from the stream's status words.
- N2 (timed, tg128): krs-port with E = 32,768, 262,144, 1,048,576 and 2,162,688
  (`BPFTIME_GPU_REC_MIN_ENTRIES`, `BPFTIME_GPU_REC_MAX_MB=1024`), with `base`, `base-aa`, two passes,
  one process each; every record delivered in each.

## Reading

- The hypothesis holds if (a) the scan's per-launch duration grows with E while its launch count
  stays about the same, (b) the summed scan time accounts for most of the time per token the large
  stream adds (tg128 at 67.4 against 63.3 t/s: about 0.96 ms per token), and (c) in N2 the
  overhead rises with E.
- If the scan's summed time is far below the added time, the cause is elsewhere and is reported
  as open.

## Prediction (for honesty)

The hypothesis holds; the overhead in N2 rises roughly in proportion to E.
