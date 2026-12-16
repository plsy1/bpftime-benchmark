# Warp-combined adds into the sum array (2026-12-16)

User 12-16 ("先测合并"): before building anything, measure how much combining a warp's adds
into the sum array (1531) would save. PTX overrides on the current build
(`builds/x5f-5442de08b`); no code change. Rules: `RULES-wa.md` (written before any timed unit,
addendum 1 before the timed passes). Scripts in `scripts/`, unit logs in `logs/`, numbers in
`analysis.txt` (`python3 -I analyze_wa.py w1 w2`). Overrides (123 MB) are not kept; `make_wa.py`
regenerates them from the agent's dumps.

## Result

**Not worth building for the latency histogram** (rule: fails). It helps a lot when a warp's
lanes add to many different keys, which none of our real tools does.

### A. Latency histogram (four llama.cpp kernels; tokens/s, median of 5; overhead vs no tool)

| Pass | Cell | no tool | as built | same (A/A) | grouped | free add (ceiling) | resolution |
|---|---|---:|---:|---:|---:|---:|---:|
| w1 | tg128 | 67.04 | 56.15 (16.25%) | 56.12 (16.29%) | 54.71 (18.38%) | 57.03 (14.93%) | 0.59% |
| w2 | tg128 | 67.01 | 56.14 (16.22%) | 56.13 (16.24%) | 54.81 (18.20%) | 57.16 (14.69%) | 0.04% |
| w1 | pp512 | 2444.9 | 2413.6 (1.28%) | 2414.5 (1.24%) | 2409.4 (1.45%) | 2423.9 (0.86%) | 0.84% |
| w2 | pp512 | 2444.3 | 2405.9 (1.57%) | 2412.1 (1.32%) | 2416.4 (1.14%) | 2422.9 (0.87%) | 0.13% |

- The whole add is worth only 1.3-1.5 points on tg (ceiling = as built - free add): the lanes'
  shards are contiguous, so a warp whose threads fall in one or two buckets already writes two
  cache lines.
- Grouped is 1.96-2.09 points dearer than `same` on tg (`match.any` + leader election per
  call), in both passes beyond resolution. pp is within resolution.
- Histogram totals equal in every form (tg 15,740,416,512; pp 154,097,664 per run).
- The agent's register cap is not applied to overrides; `.maxnreg 60` was added by hand to
  every lat form (addendum 1); `same` matches as built within 0.04 points, so the comparison is
  on equal registers.
- The general-value form (`redux.sync` x3) was dropped after the pre-check (tg 51.6 vs 55.5 t/s).

### B. Lane-key minimal probe (16 keys per warp, two lanes each; reported, not ruled)

| Pass | Cell | no probe | as built | same | grouped | resolution |
|---|---|---:|---:|---:|---:|---:|
| w1 | lud -s 2048 (ms, mean of 10) | 56.51 | 153.84 (+97.3) | 153.89 (+97.4) | 128.05 (+71.5) | 0.085 |
| w2 | lud -s 2048 | 56.48 | 153.51 (+97.0) | 153.87 (+97.4) | 128.36 (+71.9) | 0.064 |
| w1 | tg128 (t/s) | 65.17 | 45.31 (30.47%) | 45.24 (30.58%) | 51.82 (20.49%) | 0.11% |
| w2 | tg128 | 65.60 | 45.30 (30.95%) | 45.51 (30.63%) | 51.78 (21.06%) | 0.06% |

Grouping saves 25.5-25.8 ms of 97 on lud (26%) and about 10 points of 30.6 on tg. Sums equal
(lud 176,865,280 per process).

## What this settles

- Combining pays only when a warp's lanes scatter over many keys. Constant keys are already
  merged by ptxas (12-08, `o1531-one`); same-bucket histograms are already two cache lines.
- The 41% of block_sched on mul_mat_vec_q is one record per warp already (770 K records per
  token vs 24.7 M thread executions); combining cannot change it.
- Not built. If a tool with scattered keys appears, the grouped form is the measured option
  (a patch-time choice, since it costs 2 points where keys agree).

## Decision

Pending (user).
