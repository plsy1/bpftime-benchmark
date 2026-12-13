# Why a large record stream costs more on tg128: the scan grid grows with the stream (2026-12-13)

User 12-13: "这个需要调查一下", about `gpu/gpuext-port-20261213`: kernelretsnoop on our record
stream (1534) cost 0.9% on tg128 at the default size and 6.8% sized for a whole pp run. Rules and
the hypothesis written before any run: `RULES-rsx.md`.

## Answer

Every scanned delivery launches `bpftime_rec_scan` with (E + 255) / 256 blocks of 256 threads,
E being the stream's records per buffer. The kernel loops only over the records actually written,
so with a large E nearly every block reads the job and exits, but launching and scheduling them
still takes GPU time at every delivery. tg128 delivers at every token's synchronize, so the cost
repeats per token. The work does not depend on how many records there are: the same 90,816 per
run (all delivered) in both cases below.

| N1: nsys, tg128 `-r 1`, R1b | E = 32,768 | E = 2,162,688 |
|---|---:|---:|
| `bpftime_rec_scan` launches per run | 469 | 411 |
| its grid (blocks of 256) | 128 | 8,448 |
| median per launch | 13.3 us | 401.8 us |
| summed per run | 5.5 ms | 156.9 ms |
| `bpftime_rec_switch` summed | 10.6 ms | 10.1 ms |
| tokens/s (one run, under nsys) | 65.7 | 61.2 |

The added scan time, about 151 ms over about 129 tokens (1.2 ms per token), covers the time per
token the large stream adds in the timed runs (1/63.3 - 1/67.4 s = 0.96 ms).

| N2: timed, tg128, two passes, every record delivered | overhead |
|---|---:|
| E = 32,768 (default) | 0.57 / 0.69% |
| E = 262,144 | 1.84 / 1.22% |
| E = 1,048,576 | 3.56 / 3.83% |
| E = 2,162,688 | 6.85 / 7.02% |

All 12 N2 items valid (rc, five samples, every attempt delivered: 451,264). Resolution 0.30 /
0.21%. Prediction (the hypothesis holds, overhead roughly in proportion to E): held.

## What it suggests (not built)

The scan already strides over its records by the grid's size, so the grid can be capped (a few
blocks per SM) or sized from the written count instead of E: the small-stream cost per delivery
at any capacity, and a stream sized to deliver everything would no longer cost more on tg.

## Files

- `RULES-rsx.md`; `scripts/`: `nsys_rsx.sh`, `read_n1.py`, `read_n2.py` (N2 ran through
  `gpuext-port-20261213`'s `run_gx.sh` with items `krs-port-e<E>`).
- `out/`: `n1.txt`, `n2.txt`, `out-n2a.log`, `out-n2b.log`, the nsys runs' logs.
