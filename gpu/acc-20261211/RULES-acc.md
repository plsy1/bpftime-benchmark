# The plan's acceptance: pp and the other applications, plan-start build against S10 (2026-12-11)

Written before any run of this round. User 12-11 01:00: "继续往下推进". The cumulative round
(`gpu/cum-20261210`) measured the gain on lud and tg only. PLAN §5 (`gpu/opt-plan-20261207`) also
asks for:
- the gain on **pp**, before and after in the same passes;
- the **regression check** on the eight `mbench` cells and llama tg/pp: no map dearer beyond
  resolution;
- exact counts as on 12-03, the suites, and mutation checks.

lud and tg are covered by `cum-20261210`, so this round runs pp and the seven other `mbench` cells.

## Builds

- **p0** = `builds/p0-9cbfc34e1` (code of 08ff7993f, the 12-03 build).
- **s10** = `builds/s10-92d68ce8c` (the current build).

Each build loads its own frozen pass libraries (`BPFTIME_PTXPASS_LIBRARIES`, `cum-20261210`
addendum 2).

## Cells, items, samples

- **mbench cells:** hot, srad1, fsel, fivf, csg, chg, chc, exactly as 12-03's `run_mb.sh` in its
  final configuration (fsel: 1 GiB FAISS scratch, lazy loading; FAISS lazy, the rest eager;
  objects `mbench/bpf/<var>_<cell>.bpf.o`). One sample is one process; 5 per item per pass.
- **pp:** llama-bench `-p 512 -n 0 -r 5`, one process per item per pass, probed kernel RoPE-K,
  objects `srec/bpf/<var>_ropek.bpf.o` (as `rec-e2e-20261203`). Tokens/s = median of samples 3-5.
  There is no read-back 1530 object for RoPE-K, so pp reports only 1530's never-read value.
- **Items**, each on both builds: `empty`, `empty-aa`, `empty2`, `mo1530`, `mo1531`, `mo1532`,
  `mo1533` (`PT_PREFILL=m:1`), `mo1534` (consumer polling every 10 ms), `mo1534-absent`.
  - No `base` (the framework against no agent is not part of the acceptance).
  - srad1 has no `mo1532`: on 12-03 its sum was 0 in all 10 runs ("not measurable").

## CUTLASS overrides

The patched module takes the trampoline's `.version 8.1`, so ptxas refuses CUTLASS's PTX (9.2).
Without the version line changed, the CUTLASS kernels would run unprobed (P15; fixed by L1, not
yet built). As on 12-03, the CUTLASS cells are therefore measured through the override aid,
keyed by the generated PTX's sha256:
- **p0** uses 12-03's files (`mbench/ovr/<obj>`): its code and passes are the 12-03 build's.
- **s10** uses new files (`acc/ovr-s10/<obj>`), from one untimed s10 dump per object with only
  the `.version` line changed to 9.2. The diff against the dump must be that one line.

## Validity of a unit

All of the following must hold:
- loader and victim rc 0;
- the timer is printed;
- "loaded the patched image" appears;
- no `[error]` line;
- no thread outside the map;
- no "could not be patched";
- the client log names the unit's own build's pass libraries;
- CUTLASS: a "PTX override" line; elsewhere: none;
- FAISS: both phase marks, and no fatbin loaded inside the timed region;
- 1534: the routing and identity checks of `analyze_mb.py`.

**Counts.** For 1531-1533, the sum in the loader's dump must equal the cell's 1534 attempts. Both
must equal 12-03's `check_sums.txt`: hot 946,688,000; srad1 419,430,400; fsel 4,456,448; fivf
54,525,952; csg 5,963,776; chg 10,616,832; chc 45,208,576. A cell whose counts differ on either
build is reported and its costs are not read.

## Order

1. s10 CUTLASS dumps (untimed).
2. Pre-check: one process per item, pp `-r 1`. It is read alone before any timed unit.
3. Timed passes a1 and a2. Each pass runs as two chunks under their own timeouts:
   - A: hot, srad1, fivf, csg, chg, chc, pp;
   - B: fsel (about 72 s a process).

   All (item, sample) units of a chunk are shuffled by the pass label, so the two builds
   interleave (FAISS drifted over hours on 12-03). GPU lock held; no build or other GPU work
   during the passes; clocks checked before every unit.

About 8.5 h for both passes.

## Reading (report only, no keep/revert)

- **Cost** of a map on a build: 12-03's drop, (map item - same build's zero) / map item, in % of
  the item's time. Zero: `empty`; for 1530 `empty2`. pp: throughput lost, as in `cum-20261210`.
- **Resolution** per build and pass: 12-03's definition, the largest of |A/A|, empty's
  max-min, and the shift of empty between passes.
- **Regression:** s10's cost minus p0's cost greater than the sum of both builds' resolutions,
  in both passes. A regression is reported, with no rerun chosen after seeing the numbers.
  - **Exception, written in advance** (as S10's rule): `mo1534` with a consumer, in a cell
    where s10 delivered more records per run than p0. There the extra cost is the price of the
    extra deliveries and is reported with both record counts, not as a regression.
- **Gain** (pp): p0's cost minus s10's, counted only if it exceeds the sum of resolutions in both
  passes, as in `cum-20261210`.

## Predictions (from the steps' own runs; for honesty, not a rule)

- **pp:** 1532 from about 10% to about 0.7% (S1: RoPE-K 9.8% -> 0.7%); 1530's never-read value
  within resolution (S3); the rest within resolution or slightly lower (S2's gate).
- **fsel:** 1532 from about 3.4% to about 0.05% (S1).
- **csg:** `mo1534` with a consumer delivers about 5.7 million records per run on s10 against
  32,768 on p0, at about +0.25% (S10).
- **Everything else:** within resolution.

## Audit (no runs)

For each step S1-S10, read its README for:
- which suites ran;
- whether exact counts were checked;
- whether mutation checks with failing controls ran for the new protocol pieces (S5, S6, S8).

Gaps are reported, not filled in this round.

## Addendum 1 (12-11 11:30, after the timed passes; no timed run follows)

fivf's `mo1532` moved by about +7 ms per run in both passes, which no prediction covered. To look
at it without timing anything:
- `run_acc.sh` dump mode now sets the dump directory on every cell (it was CUTLASS only, so a
  first try dumped nothing). The timed passes used the script before this change, kept as
  `scripts/run_acc.sh`; the changed one is `scripts/run_acc-dump-any-cell.sh`.
- One untimed process per build (`PRE=1 DUMP=1 ... fivf:mo1532-p0 fivf:mo1532-s10`), then the two
  patched modules compiled offline with `ptxas -arch=sm_87 -v`.
This changes no verdict. The verdicts come from the timed passes and the rule above.
