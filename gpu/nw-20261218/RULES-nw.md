# The record stream's write under NVBit: inline, register forms (rules, 2026-12-18)

Plan `gpu/rs-plan-20261218` steps 3-4 (problem P1). Written before the variants are built.

Known (gpu/mw-20261218, single runs, mul_mat_vec_q tg 16): channel 8.0-8.2 t/s, gpu-maps
(`record_output` + the non-inlined emit, record through a local struct) 6.08, an inlined emit
without the second word read 6.97 (diagnostic only: refusals uncounted).

## Variants (bsx exit functions; same protocol W1-W4 as recstream.cu, every attempt counted once)

- `gm`: as today (`gpu_maps_dev::record_output`, emit not inlined, record by pointer).
- `gmr`: the whole write inline, the record's two words passed in registers: W1 hint (closed:
  count F2; full: count F1), W2 atom.acq_rel add, closed/over-cap from W2's old value (counted by
  the word), W3 two weak 8-byte stores, W4 st.release of the commit.
- `gmr0`: as `gmr` without W1 (every attempt reaches W2; the word counts closed and full itself).
- References: `ch` (NVBit's channel), `ns` (no storage), `base`.

## Checks before timing

- SASS of each exit function in the tool (cuobjdump -sass): local-memory instructions (LDL/STL)
  and registers. Expectation: gmr and gmr0 have far fewer LDL/STL than gm.
- One run each: records equal to the channel's (13,021,184 for 16 tokens, -r 1), 0 dropped.

## Timed

llama-bench tg 16 (-r 3), graphs off, two passes, order reversed in the second; t/s per variant.

## Read (not rules for keeping; the keep decision is the user's after the whole plan)

- How much of the gap gm - ch each variant closes. A form that is correct and closes most of it
  is the candidate for gpu-maps' device header (`device/gpu_maps.cuh`), used by NVBit-like hosts.
- The PTX-emitting hosts (bpftime, Neutrino) emit W1-W4 inline already; checked for the same
  second read (record_output's hint plus emit's own W1) in their patched PTX.
