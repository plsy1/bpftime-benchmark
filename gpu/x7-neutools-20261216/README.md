# X7: Neutrino's own tools on the map model's maps, against stock Neutrino (2026-12-16)

Rules: `RULES-x7.md` (the forms fixed by untimed runs are listed there before the timed passes).
Tools: `tools/` (stock and port TOML, same probe bodies, only the map differs). Layer libraries
`builds/x5f-5442de08b`; Neutrino: stock copy `proto/neut-stock`, ours `proto/neut` (the keyed sum
array of X6; no new Neutrino code in this round). llama.cpp TinyLlama Q4_K_M, CUDA graphs off.

## Same output (C1, -r 1, `out/counts/`)

| Tool, cell | stock | port |
|---|---|---|
| tensorop, mul_mat_q (Q6_K) pp512 | 1,929,379,840 mma.sync, 16,384 threads nonzero | same |
| gmem_bytes, rope_norm tg128 | 7,265,280 B | same |
| gmem_bytes, mul_mat_q pp512 | 2,219,704,320 B | same |
| program_progress, rope_norm tg128 | 3,269,376 samples, per-thread counts digest de1398ea | same |
| dmat, rope_norm tg128 | 1,816,320 records, per-thread digest b7d77b29, address multiset digest e7be294b | same |

## Cost (C2, C3; `timing.txt`; llama-bench tokens/s, median of 5, overhead against no tool)

| Tool, cell | stock y1 / y2 | port y1 / y2 | resolution |
|---|---|---|---|
| tensorop, mul_mat_q pp512 | 2.89 / 2.57% | 0.49 / 0.31% | 0.35 / 0.08% |
| gmem_bytes, rope_norm tg128 | 26.17 / 25.88% | -0.06 / 0.06% | 0.06 / 0.07% |
| gmem_bytes, mul_mat_q pp512 | 3.16 / 2.88% | 0.69 / 0.31% | 0.35 / 0.08% |
| program_progress, rope_norm tg128 | 61.65 / 62.52% | 1.16 / 1.36% | 0.06 / 0.07% |
| dmat, rope_norm tg128 | 32.17 / 32.03% | 1.96 / 2.02% | 0.06 / 0.07% |

Every port run delivered everything (record stream: 16,245,504 and 9,025,280 attempts = consumed,
no drops; arrays: exit delivery done). Stock's trace per run: program_progress about 9 GB at -r 5
(2.9 GB at -r 1: 1 KiB per thread per launch, mostly zeros), dmat 306 MB at -r 1; the port's
record stream is 64 MiB (E 4,194,304 x 16 B) and the arrays a few KB.

## Found in stock Neutrino on the way

- `tensorop.py` and `gmem_bytes.py` do not compile as shipped (the compiler's snippet merge fails);
  `gmem_bytes` read wrong numbers in the 12-14 smoke test for the related reason (a dropped
  constant assignment).
- `program_progress.py` records nothing on this kernel: an after-snippet of a predicated branch is
  placed under the branch's predicate, so it runs only when the branch was taken and never
  executes. Both sides sample before the branch here.
- `dmat`'s dynamic mode counts 0 from a kernel's second launch on, allocates 0 bytes and ends the
  application; stock runs with a fixed 5 records per thread (its first count; the port confirms at
  most 5).

## Decision

Kept (user 12-16: "推送").
