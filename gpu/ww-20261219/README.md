# Wait mode, records by value (2026-12-19)

User 12-19 "修等待写法", after `gpu/fin-20261219`: NVBit block_sched's wait mode passed the record
by pointer to `gpu_maps_dev::record_output_wait` and cost +18-21% over drop mode with no record
overflowing. Rules `RULES-ww.md` (written before the change; addendum on C3 before timing).

## Change

- gpu-maps (`gpu-maps.diff`): `record_output_wait_words<N>(base, geom, ctl, const uint64_t (&w)[N])`
  in `device/gpu_maps.cuh`, the protocol of `record_output_wait` with the words stored from
  registers; only the overflow branches (full hint, or no room at the reserve) copy the words to a
  local array for `__gpu_maps_recwait_put`. The reserve-and-store part is one helper
  (`emit_words`) shared with `record_output_words`. Test case `wwords` added.
- NVBit block_sched (`bsx-inject_funcs.diff`): `bsx_exit_gmw` builds the two words as
  `bsx_exit_gm` does and calls the new function.

## Checks

| check | result |
|---|---|
| C1 recwait suite, 4-word records (`c1/c1-4w`) | overflow, slow, stall, gone, partial, drop, words, wwords, ptx, unpub PASS; control CAUGHT |
| C1 new case `wwords` | 1,048,576 records delivered once, 688,128 through the overflow (649,024 from the full hint, 39,104 refused at the reserve: both branches), 0 dropped |
| C1 36-word records (`c1/c1-36w`) | overflow, slow, unpub PASS |
| C2 `record_output_words` unchanged | `bsx_exit_gm` SASS identical (184 instructions, 8 STL / 8 LDL, as before); every other exit function identical |
| C3 bpftime | not built: bpftime does not compile `device/gpu_maps.cuh` (addendum) |
| C4 `bsx_exit_gmw` SASS (`sass-bsx_exit-*.txt`) | 296 -> 208 instructions; local stores 17 -> 13, loads 28 -> 12; the record goes to local memory (one `STL.128`) only in the overflow branch, before the call; the stream path stores the words from registers |

## Timed (two passes of 3, the second reversed; E 8,947,848; every record delivered, 0 overflow)

| cell | drop mode | wait mode before (`gpu/fin-20261219`) | wait mode now | now vs drop |
|---|---:|---:|---:|---:|
| hotspot (ms) | 6,156 | 7,466 (+21%) | 6,511 | +5.8% |
| lud (ms) | 1,249 | 1,498 (+18%) | 1,275 | +2.1% |
| FAISS IVF (ms) | 1,360 | 1,382 (+1.2%) | 1,374 | +1.1% |
| llama.cpp generation (t/s) | 8.30 | 6.55 (-21%) | 7.99 | -3.7% |

Per pass (drop / wait): hotspot 6,123 / 6,488 and 6,157 / 6,534 ms; lud 1,250 / 1,280 and
1,248 / 1,272 ms; generation 8.30 / 8.00 and 8.30 / 7.98 t/s. Backprop 1.6 s both (0.1 s
resolution). Counts equal to drop mode in every run.

## Against the rules

- Prediction "wait within 3% of drop on every cell": met on lud and FAISS IVF, not on hotspot
  (+5.8%) and generation (-3.7%).
- Keep rule "within 5% on hotspot, lud and generation": lud and generation met; hotspot +5.8%
  misses by 0.8 points. **Not kept by the rule as written.** Decision: pending (user).
- What is left (from the SASS, not measured apart): the function still contains the overflow
  call, so its prologue saves 12 registers to local memory (drop mode: 8) and the stream path
  reloads one of them; the closed check, the reserve and the store are otherwise as in drop mode.
