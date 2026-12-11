# Acceptance round: pp and seven application cells, plan-start build (p0) against S10 (2026-12-11)

PLAN §5 (`gpu/opt-plan-20261207`): after S1-S10, is any map dearer than at the plan's start on
the programs the steps did not time, and what is the gain on pp? Measurement only; no code changed.
Rules written before any run: `RULES-acc.md` (addendum 1 written after the timed passes, for an
untimed look at fivf).

## Scope (what this round does not cover)

- **lud and tg are not in this round.** They come from `gpu/cum-20261210` (same two builds).
- **pp: one llama-bench process per item per pass** (`-r 5`, median of samples 3-5). Its pass-to-pass
  spread is wider than the five-process cells'.
- **No read-back 1530 on these cells.** 1530 here is the never-read value only. srad1 has no 1532
  object.
- **Suites and mutation checks were not rerun.** `audit.md` reads each step's own record; its gaps
  are listed there, not filled.
- **Cost is measured against each build's own empty probe**, so it cannot see the empty probe
  itself moving between builds. That comparison is given separately below, outside the rule.
- **fivf's 1532 change (below) has no measured cause.** Only static facts were collected. (Explained afterwards: see the follow-up note in that section.)

## Outcome

- **Validity:** 1,276 of 1,276 timed units VALID (pre-check 142 of 142). cpu5 at 1728000 and the
  GPU at 1020000000 in every unit. All 46 count checks equal 12-03's counts (1531-1533 sums equal
  the cell's 1534 attempts; pp has no 12-03 reference and equals its own attempts).
- **By the rule, no map is dearer on s10 than on p0.** The one "dearer in both passes" (chc, 1534
  with a consumer) falls under the exception written in advance: s10 delivers 5.0 million records
  per run there against 32,768 on p0.
- **But fivf's per-thread array (1532) got dearer by about 7 ms per run in every look.** The rule
  calls it "within" in pass a2 only because one outlier among s10's empty-probe samples widened that
  pass's resolution to 0.54%. It was not predicted. Details below.
- **Gains beyond resolution in both passes:** 1532 on pp (10.4/9.6% → 0.6/0.6%), on fsel
  (3.4/3.5% → 0.09/0.06%) and on hot (0.95/0.83% → 0.30/0.19%).

## Cost per map: p0 → s10

Each value is throughput lost against the same build's empty probe (for 1530: `empty2`), in
percent, as pass a1/a2 → a1/a2. Bold = beyond the sum of both builds' resolutions in both passes;
"mixed" = beyond in one pass only. Resolutions per pass: `out/analysis.txt`.

| cell | 1530 (never read) | 1531 | 1532 | 1533 | 1534 consumer | 1534 no consumer |
|---|---|---|---|---|---|---|
| hot | 0.35/0.27 → -0.01/-0.02 (mixed: within, cheaper) | 0.15/0.14 → 0.17/0.08 | 0.95/0.83 → 0.30/0.19 **cheaper** | 0.21/0.22 → 0.22/0.17 | 0.37/0.29 → 0.26/0.17 | 0.34/0.35 → 0.31/0.22 |
| srad1 | 0.15/0.36 → 0.03/-0.03 | -0.47/-0.34 → -0.62/-0.22 | - | -0.11/-0.14 → -0.70/-0.82 (mixed: within, cheaper) | 0.17/0.35 → -0.15/0.07 | 0.25/0.01 → -0.10/-0.66 (mixed: within, cheaper) |
| fivf | 0.76/0.80 → 0.30/0.25 (mixed: cheaper, within) | 0.28/0.15 → 0.27/0.27 | 0.73/0.65 → 1.41/1.34 (mixed: dearer, within) | 0.30/0.24 → 0.31/0.26 | 0.56/0.49 → 0.57/0.51 | 0.54/0.46 → 0.52/0.48 |
| csg | 0.56/0.18 → 0.08/0.35 | 0.49/0.07 → -0.02/-0.02 | 0.35/0.31 → 0.29/0.07 | 0.13/0.26 → -0.09/0.07 | 0.34/0.24 → 0.24/0.43 | 0.50/0.26 → 0.29/0.05 |
| chg | -0.58/0.63 → 0.44/0.90 | 1.02/0.53 → 0.04/-0.38 | 1.30/0.02 → -1.24/-1.21 | 0.82/0.84 → 0.26/-0.12 | 0.86/1.16 → 2.97/3.27 | 0.95/0.84 → 0.46/0.75 |
| chc | 0.32/0.06 → -0.06/-0.02 | 0.26/0.19 → 0.10/0.17 | 0.67/0.80 → 0.54/0.37 | 0.22/0.34 → 0.29/0.20 | 0.17/0.24 → 1.07/1.04 **dearer** | 0.29/0.34 → 0.18/0.30 |
| fsel | 0.03/0.13 → 0.02/0.01 | 0.05/0.12 → 0.07/0.08 | 3.41/3.51 → 0.09/0.06 **cheaper** | 0.07/0.19 → 0.07/0.05 | 0.01/0.17 → 0.10/0.21 | 0.07/0.13 → 0.10/0.15 |
| pp | 0.95/0.28 → 0.01/1.16 (mixed: within, dearer) | 0.03/-0.03 → -0.07/0.07 | 10.42/9.61 → 0.59/0.65 **cheaper** | 0.38/0.14 → 0.18/0.15 | 1.31/1.17 → 1.14/1.17 | 0.40/0.15 → 0.24/0.25 |

Resolution (largest of A/A, empty max-min, and the shift of empty between passes), per build, a1/a2:
hot 0.11/0.14 and 0.28/0.13; srad1 0.90/0.27 and 0.17/0.18; fivf 0.16/0.22 and 0.07/0.54; csg
0.98/0.35 and 0.37/1.20; chg 0.72/3.87 and 2.65/1.51; chc 0.22/0.45 and 0.33/0.28; fsel 0.12/0.34
and 0.07/0.19; pp 0.26/0.17 and 0.78/0.07 (p0, then s10).

## fivf, 1532: about +7 ms per run on s10 (not a regression by the rule; consistent in every look)

**Follow-up (12-11, `gpu/fivf-1532-20261211`): explained.** S1 did not make the probe dearer: with
the kernel's main body held fixed, the probe costs about 14 ms per run on both builds. p0's
call-based probe made ptxas compile FAISS's kernel with 57 instead of the empty probe's 64
registers and a different schedule, and that compile runs 6-8 ms per run faster than the empty
probe's kernel (why was not tested), hiding about half of the probe's cost on p0. The inference below
(S1 as the source) is therefore only half right: S1 is where the change came from, but what it
removed was that side effect, not probe efficiency.

| | p0 | s10 |
|---|---:|---:|
| empty probe, ms per run (median of 5; a1 / a2) | 1040.08 / 1040.89 | 1040.05 / 1040.32 |
| 1532, ms per run (a1 / a2) | 1047.70 / 1047.74 | 1054.89 / 1054.41 |
| 1532, range of the 5 processes (a1 / a2) | 1047.62-1048.16 / 1047.16-1047.88 | 1054.13-1055.24 / 1053.83-1055.72 |
| 1532 cost, % (a1 / a2 / pre-check) | 0.73 / 0.65 / 0.48 | 1.41 / 1.34 / 1.34 |

- **What the rule says:** a1 dearer (+0.68 points against a resolution sum of 0.22); a2 within
  (+0.68 against 0.76, set by one s10 empty sample at 1045.44 ms). Per the rule, it is reported and
  no rerun is chosen after seeing the numbers.
- **Static facts (addendum 1; `out/fivf-mo1532-ptxas-*.txt`), for the probed kernel
  `ivfInterleavedScan<CodecFloat, L2Distance, 64, 32, 2>`:**
  - registers 57 → 64; stack frame 632 → 592 bytes; cmem[2] 24 → 8 bytes;
  - occupancy by registers is unchanged: 64 threads per block, 57×32 and 64×32 both round up to
    2,048 registers per warp, so 16 blocks per SM either way;
  - the slot each thread writes is the same: the kernel body reads only `tid.x` and `ntid.x`
    (one-dimensional blocks on a two-dimensional grid), and for such launches p0's helper
    `getGlobalThreadId` and S1's inline numbering give the same index;
  - the probe does the same memory operations on the slot on both builds (two 32-bit loads, an add,
    two 32-bit stores). p0 reaches the slot through the helper call, s10 through the inline lookup.
- **Inference, not measured:** S1 is the only step that changed 1532's code, and S1 timed fsel, tg
  and pp only, not fivf. So S1 is the likely source. Why the inline form is slower on this kernel
  is open.

## 1534 with a consumer on the three CUTLASS cells

| cell | ms per run, p0 → s10 (a1 / a2) | cost points, s10 - p0 (a1 / a2) | records per run, p0 → s10 | deliveries per run, p0 → s10 |
|---|---|---|---|---|
| csg | 1051.18 / 1052.50 → 1052.77 / 1055.44 | -0.11 / +0.18 (within) | 32,768 → 5.81-5.90 million | 6 → 200-203 |
| chg | 1006.07 / 1013.48 → 1041.91 / 1045.86 | +2.12 / +2.11 (within: chg's resolution 0.7-3.9%) | 32,768 → 5.80-5.93 million | 6 → 201-205 |
| chc | 960.50 / 961.26 → 968.65 / 969.07 | +0.90 / +0.80 (dearer, exception) | 32,768 → 5.01-5.08 million | 6 → 172-174 |

- S10 was predicted to help csg; it helps all three CUTLASS cells.
- The price per extra delivery differs a lot by cell: about 46-52 µs on chc and about 113 µs on chg
  (extra ms over the build's own empty probe, divided by the extra deliveries); on csg it is below
  resolution here (the S10 round measured 13-14 µs).

## The empty probe itself, p0 → s10 (descriptive, outside the rule)

| cell | p0, a1 / a2 | s10, a1 / a2 | s10 slower by |
|---|---|---|---|
| hot (ms) | 1723.77 / 1723.76 | 1723.65 / 1723.83 | -0.01% / +0.00% |
| srad1 (ms) | 1227.35 / 1227.50 | 1228.32 / 1227.95 | +0.08% / +0.04% |
| fivf (ms) | 1040.08 / 1040.89 | 1040.05 / 1040.32 | -0.00% / -0.05% |
| csg (ms) | 1047.55 / 1049.92 | 1050.28 / 1050.93 | +0.26% / +0.10% |
| chg (ms) | 997.44 / 1001.75 | 1010.93 / 1011.68 | +1.35% / +0.99% |
| chc (ms) | 958.92 / 958.94 | 958.31 / 959.00 | -0.06% / +0.01% |
| fsel (ms) | 986.19 / 984.97 | 986.11 / 985.69 | -0.01% / +0.07% |
| pp (tokens/s) | 2495.63 / 2491.30 | 2493.28 / 2494.58 | +0.09% / -0.13% |

- chg's empty probe is about 1% slower on s10 in both passes. That is inside chg's own spread
  (processes range up to 1037.6 ms on p0 and 1024.6 ms on s10), so it is not resolved. csg moves
  +0.1-0.3%, also inside its spread. The other cells do not move.

## Predictions against results

| prediction (`RULES-acc.md`) | result |
|---|---|
| pp: 1532 about 10% → about 0.7% | 10.42/9.61% → 0.59/0.65%: held |
| pp: 1530's never-read value within resolution | a1 0.01%; a2 1.16% (p0 0.95/0.28%): held in one pass only |
| pp: the rest within or slightly lower | held |
| fsel: 1532 about 3.4% → about 0.05% | 3.41/3.51% → 0.09/0.06%: held, slightly above 0.05% |
| csg: 1534 with a consumer, about 5.7 million records at about +0.25% | 5.81-5.90 million; cost within resolution: held |
| everything else within resolution | not held: fivf 1532 +0.68 points in both passes; hot 1532 cheaper; chg and chc 1534 with a consumer dearer with 5.0-5.9 million records; one-pass gains on hot and fivf 1530 and on srad1 1533 and 1534 without a consumer |

## How it ran

- Builds: p0 = `builds/p0-9cbfc34e1` (code 08ff7993f, agent d1e0aefc); s10 = `builds/s10-92d68ce8c`
  (agent f9a68152). Each with its own pass libraries.
- CUTLASS needs a PTX override on both builds: p0 uses `mbench-20261203/ovr`; s10's 21 overrides
  were made from s10's own dumps (`scripts/make_ovr_s10.sh`; one line differs each,
  `out/ovr-s10-check.txt`; sha256 in `out/ovr-s10-sha256.txt`; files not committed, 30 MB).
- Pre-check 12-11 01:09-02:11 (one process per item, read on its own). Timed: a1 02:12-06:50,
  a2 06:50-11:28; each pass chunk A (hot srad1 fivf csg chg chc pp) then chunk B (fsel).
  Within a chunk, all units are shuffled by the pass label.

## Files

- `RULES-acc.md`, `audit.md` (per-step suites, counts and controls; no runs).
- `scripts/`: `run_acc.sh` (as used for the timed passes), `run_acc-dump-any-cell.sh` (addendum 1),
  `passes_acc.sh`, `analyze_acc.py` (imports `mbench-20261203/analyze_mb.py`), `make_ovr_s10.sh`.
- `out/`: `analysis.txt` (all medians, resolutions, verdicts, counts), `out-p.log` (timed units),
  `out-pre.log`, `out-dump.log`, `out-dump-fivf.log`, `driver-pre.log`, `driver-timed.log`,
  `fivf-mo1532-ptxas-p0.txt`, `fivf-mo1532-ptxas-s10.txt`, `ovr-s10-check.txt`, `ovr-s10-sha256.txt`.
