# The plan's result in one run: plan-start build against the current build (2026-12-10)

## Scope cuts first

- **Two cells only.** The same table as the plan's section 1 (`gpu/opt-plan-20261207/PLAN.md`,
  from `gpu/ovr-20261206`): each map's minimal probe (one map operation on every thread) against
  the empty probe, on Rodinia lud and llama.cpp tg128. The real-program effects of the steps
  (FAISS k-selection, CUTLASS deliveries, the 262,144-entry hash map's deliveries) are not
  re-measured here; they stay as their steps measured them.
- **Record stream without a consumer.** 1534 is measured as in the plan's table (`mo1534-absent`,
  no drain), i.e. the refusal path.
- **No keep/revert decision.** Report only (`RULES-cum.md`).
- **A finding about every frozen-build comparison (addendum 2).** The agent dlopens its PTX pass
  libraries from `build-cuda` by absolute path unless `BPFTIME_PTXPASS_LIBRARIES` is set; frozen
  builds held only the agent and the server. The first pre-check therefore ran p0's agent with the
  head's passes and every p0 kernel ran unprobed (kept as `out/out-pre1-shared-passes.log`). Since
  08ff7993f only S2 changed the pass code, and every earlier frozen comparison had both builds at
  or after S2, the earlier steps' numbers are not affected. This round gives each build its own
  copies.
- **Two rows are not clean.** On lud, 1531 is not lower beyond resolution in both passes, and
  1530's dead value is within resolution only in p1 (0.42% in p2). Both are reported as
  measured, not as a gain or as zero.
- **Effort and review.** The round ran at the session's effort. The rules were reviewed once by
  the advisor before the first pre-check.

**Why.** The user's group meeting is on 12-11; each step was timed only against the step before,
so there was no single before/after table.

## Builds

| name | bpftime | agent md5 | what it is |
|---|---|---|---|
| p0 | 9cbfc34e1 (code of 08ff7993f) | d1e0aefc | record stream stage one: the build of the 12-04 meeting and of the plan's table |
| s10 | 92d68ce8c | f9a68152 | current: S1, S2, S3, S5 (in part), S6, S7, S10; S8 reverted |

Each build's three pass libraries are frozen beside it (`build_passes.sh`).

## Runs

- Pre-check (untimed, one process each): 36 of 36 valid after the fix.
- Timed passes p1 (12-10 22:09) and p2 (23:05): 396 of 396 units valid, every clock line fixed
  (cpu5 1728000, GPU 1020000000).
- lud: 10 processes per item, timed region in ms. tg: one process per item, `-r 5`, tokens/s =
  median of samples 3-5.

## Result

Cost = (time with the map probe - time with the same build's zero probe) / time with the map
probe. Zero = `empty`; for 1530 `empty2`. Per pass, p1 / p2.

**lud (ms added per run; throughput lost)**

| map | p0 | s10 | gain (ms/run) |
|---|---|---|---|
| 1530, live value (`mo1530l`) | 5.851 / 6.002 (9.88 / 10.12%) | 0.192 / 0.483 (0.36 / 0.90%) | 5.659 / 5.520 |
| 1530, dead value (`mo1530`) | 6.580 / 6.927 (10.97 / 11.50%) | -0.004 / 0.227 (-0.01 / 0.42%; p1 within resolution) | 6.584 / 6.700 |
| 1531 | 7.600 / 7.672 (12.54 / 12.64%) | 7.535 / 7.227 (12.45 / 12.00%) | 0.065 / 0.445 (p1 within resolution) |
| 1532 | 28.067 / 28.052 (34.63 / 34.60%) | 22.603 / 22.684 (29.90 / 29.98%) | 5.464 / 5.368 |
| 1533 | 10.443 / 10.442 (16.46 / 16.45%) | 7.194 / 7.132 (11.95 / 11.86%) | 3.248 / 3.310 |
| 1534, no consumer | 12.859 / 12.697 (19.53 / 19.32%) | 6.372 / 6.343 (10.73 / 10.69%) | 6.487 / 6.354 |

Resolution |empty - empty-aa|: p0 0.092 / 0.049, s10 0.067 / 0.039 ms per run. Framework
(empty s10 - p0): +0.005 / -0.044 ms; empty2: -0.062 / -0.215 ms.

**tg (µs added per token; throughput lost)**

| map | p0 | s10 | gain (µs/token) |
|---|---|---|---|
| 1530, live value (`mo1530l`) | 935 / 945 (5.80 / 5.85%) | 467 / 433 (2.98 / 2.76%) | 469 / 512 |
| 1530, dead value (`mo1530`) | 430 / 426 (2.75 / 2.72%) | within resolution | 432 / 427 |
| 1531 | 755 / 753 (4.79 / 4.77%) | 623 / 602 (3.99 / 3.85%) | 132 / 150 |
| 1532 | 4,979 / 4,982 (24.91 / 24.92%) | 3,065 / 3,073 (16.97 / 16.98%) | 1,914 / 1,910 |
| 1533 | 1,480 / 1,468 (8.98 / 8.91%) | 811 / 800 (5.13 / 5.05%) | 669 / 668 |
| 1534, no consumer | 1,730 / 1,754 (10.34 / 10.46%) | 1,316 / 1,303 (8.07 / 7.98%) | 413 / 452 |

Resolution: p0 3.0 / 2.3, s10 20.0 / 28.1 µs per token. Framework (empty s10 - p0): -4.6 /
+13.1 µs/token; empty2: -0.8 / +4.4 µs/token.

**Against the predictions** (`RULES-cum.md`):
- 1530: the dead value is within resolution on s10 in both passes on tg, as predicted; on lud
  only in p1 (p2: 0.227 ms, 0.42%, against a resolution of 0.039 ms), so on lud it is **not
  within resolution by the rule**. In p2 s10's `empty2` ran 0.21 ms faster than p1's while
  `mo1530` stayed put, which may explain it; not checked. The live value lost 92-97% of its cost
  on lud and 50-54% on tg (S3 measured 91% and 32-35%, without S2's gate).
- 1531: predicted lower by the gate (lud 0.49-0.78 ms, tg 136-165 µs/token). tg 132-150 µs,
  about as predicted; lud 0.07 / 0.45 ms, less than predicted and within resolution in p1, so
  on lud **1531 is not lower beyond resolution** (the rule's "reported as such").
- 1532: tg 24.9% to 17.0%, as predicted (about 16.5%); lud 34.6% to 29.9-30.0%.
- 1533: lud 3.25-3.31 ms lower (predicted 2.7-2.8 plus the gate); tg 668-669 µs (predicted
  510-525 plus the gate, 136-165): as predicted.
- 1534: lud 12.7-12.9 to 6.3-6.4 ms, as predicted; tg 1,730-1,754 to 1,303-1,316 µs/token
  (predicted 1,500 to 1,320 measured against S5's build; from p0 the drop is larger), as
  predicted for the end point.

## p0 against the plan's table (addendum 1, addendum 3)

A strict reading of addendum 1 flagged five p0 costs as 1-2% outside the plan's range (lud 1530
dead value, lud 1534, tg 1532, 1533, 1534; list in addendum 3). As prescribed, one untimed p0 run
per probe dumped its patched PTX (`out/out-dump.log`, 14 of 14 valid): all 14 (seven probes, both
cells) are byte-identical to the 12-06 round's dumps in `mbench/dumpv` (`out/ptx-compare.txt`).
p0 runs the plan table's device code, so the differences are run-to-run spread (lud 1530: one
pass below the range, one above; tg 1533: 1-2% above in both passes), and p0 is used as "before".
p0 also matches the 12-03 round (`gpu/mbench-20261203`): there 1534 without a consumer cost
10.47-10.52% on tg; the 12-04 meeting's 12% was the run with a consumer.

## Files

- `RULES-cum.md`: rules, written before any timed unit, with addenda 1-3.
- `scripts/`: `run_cum.sh`, `passes_cum.sh`, `analyze_cum.py`, `build_p0.sh`, `build_passes.sh`.
- `out/`: `out-pre1-shared-passes.log` (broken first pre-check), `out-pre.log`,
  `out-dump.log`, the two passes' driver logs (`driver-p1.log`, `driver-p2.log`), `analysis-*.txt`, `ptx-compare.txt`.
