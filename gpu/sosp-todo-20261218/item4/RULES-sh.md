# SOSP to-do item 4: lane shards vs one counter vs one counter per SM (rules, 2026-12-18)

Paper draft design section (pending box): spreading a key's adds over lanes costs when every
thread adds to one constant key (ptxas merges a warp's adds to one address, not to 32); on 8 SMs
one counter was cheaper by 74% (lud) and 20% (llama.cpp tg). The question: what the choice costs
when keys vary within a warp. Written before any run of this round.

## Forms (PTX overrides of the agent's dumps, build x5f-5442de08b as RULES-wa; `make_sh.py`)

The sum array's lookup computes the shard (SM mod slots) x 32 + lane.
- `same`: unchanged (lane shards; the override path's A/A).
- `persm`: lane 0 of the SM's group: one counter per (key, SM group).
- `one`: shard 0: one counter per key for the GPU.
Totals are unchanged in every form (the CPU side sums a row's shards).

## Probes and cells

- Constant key: `mo1531` (add 1 to key 0) on lud -s 2048 (lud_internal) and llama.cpp tg128
  (mul_mat_vec_q).
- Keys varying within a warp: `mo1531k` (key threadIdx.x & 15: 16 keys, two lanes each) on the
  same cells.
- A real tool: the latency histogram (`lat`, four llama.cpp kernels, log2 buckets) on pp512 and
  tg128.
Items: lud and tg: empty, o1531-{same,persm,one}, o1531k-{same,persm,one} (lud 10 processes per
item, tg one process of -r 5, `run_wa.sh`); lat: base, lat~{same,persm,one} (`run_wl.sh`). Two
passes s1, s2.

## Read

Cost over empty (lud: ms; tg: percent of throughput) per form; the forms against `same`.
Expectation (not a rule): constant key `one` cheapest (as measured before); with 16 keys per warp
lane shards cheapest or close, `one` dearest (adds of 32 lanes to 16 addresses contend across the
GPU); the latency histogram in between.
