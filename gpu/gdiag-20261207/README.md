# Diagnoses G1 and G2 (2026-12-07)

These are the two diagnoses of the optimization plan (`gpu/opt-plan-20261207/PLAN.md`, section 3).
They ran after the checks K1-K7 (`gpu/opt-checks-20261207`). They are diagnoses, not checks: they
name a mechanism, and S8 decides what to build.

- **G1 (P11):** 记录流(1534) delivers nothing mid-run on hot and CUTLASS.
- **G2 (P14):** 每线程数组(1532) costs fsel 3.3-3.4%.

**Rules.** `RULES-gd.md` was written before any run.

**Builds.**
- Timed runs use the measurement build, `bpftime-proto-70f7/build-cuda` at 9cbfc34e1.
- Untimed runs use a diagnostic agent: the same source plus `diag.patch`.
  - It only adds logging, switched on by `BPFTIME_GPU_DIAG_TRACE=1`: one line per 1534 pass,
    written after the pass's consume, and one line per 1531/1532 delivery.
  - It also adds a switch, `BPFTIME_GPU_REC_PLAIN_PRIORITY`, that gives 1534's pass stream
    plain priority.
  - It was built in `build-cuda` and copied out. The source was then restored and rebuilt;
    both libraries' md5s equal the originals, and git is clean.

**Driver.** `run_gd.sh` is a copy of `mbench/run_mb.sh` with the same cells, inputs, probes and
CUTLASS overrides. `passes_gd.sh` runs the passes, and `analyze_gd.py` gives `analysis-g1.txt`
and `analysis-g2.txt`.

**Logs.** `out/` holds the driver logs. `runs/` holds each run's client and server logs, meta
and `rec.json` (gzipped).

## G1: the pass's launch call is held, and the schedule's guard then skips the rest of the run

**Runs.** 12 runs, all VALID:
- cells hot and csg (CUTLASS SIMT sgemm);
- 2 processes each of `mo1534` with a consumer, the same at plain priority (`mo1534-pp`), and
  `mo1531`;
- every run: rc 0, csg's override applied, ATTEMPTS = the probe's executions, identities held.

**The symptom is reproduced.** Every `mo1534` run delivered 32,768 records in all, the same
count as 12-03:

| cell | runs | DELIVERIES | 12-03 |
|---|---:|---:|---:|
| hot | 2 | 10 | 10 |
| csg | 2 | 6 | 6 |

**Each pass split into its parts.** From the pass lines, a pass is the launch call
(`cuLaunchKernel` of the switch and scan kernels), the wait until the query found it done,
consume, and the idle time until the next launch. Each row below is one run's mid-run pass that
holds the run's time:

| cell, item | that pass | launch call | wait | idle after it | next pass due (guard = 4 x work) | call's share of the span (first launch to the exit passes) |
|---|---|---:|---:|---:|---:|---:|
| csg `mo1534` #1 / #2 | the first | 3.501 / 3.501 s | 11 µs | 1.07 s, until the exit passes | +14.0 s | 77% / 77% (span 4.57 s) |
| csg `mo1534-pp` #1 / #2 | the first | 3.510 / 3.503 s | 9-10 µs | 1.07 s | +14.0 s | 77% / 77% |
| hot `mo1534` #1 / #2 | the fifth (passes 1-4 every 200 ms, before the region) | 1.628 / 1.626 s | 116-120 µs | 0.52 s, until the exit passes | +6.5 s | 55% / 55% (span 2.95 s) |
| hot `mo1534-pp` #1 / #2 | the fifth | 1.632 / 1.628 s | 118-119 µs | 0.52 s | +6.5 s | 55% / 55% |

The rule's outcome is mechanism **(a) in both cells: the pass's launch call is held**. In every
run the call holds more than half of the time from the first launch to the exit passes (csg 77%,
hot 55%; the rest is idle), while the wait, the GPU running the pass, is 9-120 µs.

**Where inside the call is not measured.** bpftime replaces `cuLaunchKernel`, and the agent's own
launch goes through that replacement too. The replacement takes bpftime's symbol-map lock only
briefly; none of bpftime's locks is held across the load hook's patching. It also calls two
driver functions: `cuFuncGetName` for the kernel's name, then the original `cuLaunchKernel`.
Which of the two held the 3.5 s and 1.6 s, and what it waited for, these runs do not show. A
stack of the drain thread during csg's hold would settle it; S8's design needs that, but this
report does not.

When the call was held, from the client logs' order of events:
- **csg:** the first pass's launch started when the stream's block was set up (21:17:39). It
  returned only when the application's module load ended (21:17:42). That load was CUTLASS's
  fatbin, and bpftime's patching and compiling of the patched PTX took about 3 s of it. The
  launch was not held by the application's kernels: the region had not started.
- **hot:** the fifth pass's launch started after the patched module loaded, while hotspot had
  its kernels queued back to back (the region is 1.73 s). It returned 1.63 s later, near the
  region's end. That a full launch queue held it is an inference: the probed-launch counter
  read 0, so these runs do not count the queue. 1531's snapshot launch on hot was held the same way (one launch of 1.60 s per
  run; 12-03 saw 1.6 s too).

**Why one held call silences the rest of the run.** This is reported from the pass lines; the
rule names only the term above. The next pass is due no earlier than the guard,
`last pass + 4 x work`, and `work` includes the launch call. After the held call the guard put
the next pass 14.0 s (csg) and 6.5 s (hot) away, beyond the run's end. The record timer
(`rec_timer`) and the 20 ms busy cadence were earlier, but the guard is a floor. So the run's
next passes were its exit passes.

**1531 has no such guard.** On csg, its delivery set-up was held 3.68 s in the same way: the
exit summary shows 3,680,290 µs of set-up. It then delivered 47 times over the next 1.07 s, which is
the region, at a median gap of 23 ms. The deliveries' waits had a median of 3.0 ms (10-90%:
3.0-3.3 ms, at most 11.6 ms), against an sgemm launch of about 11.6 ms. None was held in the
launch call: the longest call took 44 µs.

**Priority (second stage).** Mechanism (b) did not hold, so priority is not named. The
plain-priority stream gave the same calls, waits and guards.

**Not counted.** The probed-launch counter in the pass lines stayed 0 in every run, so these
runs do not count the application's queued launches. The sync counts were 0 (hot) and 2 (csg).

## G2: holding 1532's deliveries off leaves fsel's 3.4% where it was

**Runs.** Timed passes `t1` and `t2`, 5 processes per item per pass: 40 runs, all VALID.
- Every 1532 run's value sum is 4,456,448 with no failed lookup.
- Every `mo1532-hold` run made one delivery (the exit one).
- The clocks did not change (80 checks).

**fsel region time** (FAISS's own timer), median of 5:

| item | pass 1 ms | pass 2 ms | 1532 deliveries per run (exit summary) |
|---|---:|---:|---|
| `empty` | 985.68 | 985.48 | - |
| `empty-aa` | 985.15 | 985.60 | - |
| `mo1532` | 1020.18 | 1019.53 | 38, 34-64 ms in all, longest 8.8-38.6 ms |
| `mo1532-hold` | 1019.82 | 1020.56 | 1 (exit), 0.47-0.61 ms |

**Resolution.** A/A 0.53 / 0.12 ms; empty's pass shift 0.20 ms. Within an item the samples
spread up to 2 ms, apart from one `empty` sample of pass 1 at 993.3 ms; the medians are used as
they are.

**Differences (pass 1 / pass 2):**

| | ms | share |
|---|---:|---:|
| added (`mo1532 - empty`) | +34.49 / +34.05 | 3.38% / 3.34% of `mo1532` |
| held (`mo1532-hold - empty`) | +34.14 / +35.08 | 3.35% / 3.44% of `mo1532-hold` |
| delivery part (`mo1532 - mo1532-hold`) | +0.35 / -1.03 | 1% / -3% of added |

**By the rule the outcome is "passes disagree: unsettled".** Pass 1's delivery part is within its
resolution (+0.35 against 0.53 ms). Pass 2's is -1.03 ms, beyond its 0.20 ms but negative:
holding the deliveries off was the dearer item.

What both passes do show is that the held item costs as much as the added one. So:
- "the deliveries explain P14" and "the deliveries are part of P14" are excluded in both
  passes;
- what the rule leaves open is only whether the deliveries cost anything at all (0 ± 1 ms);
- the 3.4% (34-35 ms per run, about 7.7 ns per probe call) is not in the deliveries.

**Where 1532's deliveries actually ran.** This is from one `g2` run with the trace; it was not
timed.
- Of the run's 38 deliveries, 35 ran during the roughly 70 s start-up, before FAISS's first
  synchronization. The per-thread cadence is one delivery every 2 s while the map is
  unchanged, each 0.6-0.7 ms.
- Only 2 ran in the region, plus the exit delivery. One of those 2 had its launch call held
  19.6 ms, the same kind of hold as G1's.
- So the 12-03 reading of P14, "48 ms over 38 deliveries at the application's syncs", counted
  start-up deliveries. The exit summary's "syncs covered 38" means the last deliveries covered
  all 38 syncs, not that each sync had its own delivery.

The rule ties a next step to the outcome "not the deliveries": a PTX-override check of the
probe's side in the kernel, not S8. Since the 3.4% stays with the deliveries held off, that
step stands either way. It is not started here.

## What this means for S8 (nothing built here)

**P11, per cell.**
- **csg:** the hold ended before the region started, and the whole region (1.07 s) fell inside
  the guard's idle, 14 s long. The guard alone explains csg's silence. Not counting a held call
  as work would give passes during the region, as 1531's snapshots had.
- **hot:** the hold itself covers 1.63 s of the 1.73 s region. Fixing the guard buys about
  0.1 s; the hold is the problem.
- **Both:** S8's design needs to know where inside the launch call the time goes (see above).
  1531's snapshots meet the same held launches but have no guard, so they resume after one.

**P14.** Its cost is not in 1532's deliveries, so S8's part for 1532's delivery has no basis
from G2. Where the 34-35 ms go is open, and the next step is a check with its own rules.

## Files

| file | what |
|---|---|
| `RULES-gd.md` | rules, written before the runs |
| `diag.patch` | the diagnostic agent's change (logging and one switch, each marked "DIAGNOSIS ONLY") |
| `run_gd.sh`, `passes_gd.sh` | driver and passes |
| `analyze_gd.py` | analysis |
| `analysis-g1.txt`, `analysis-g2.txt` | analysis output |
| `out/` | driver logs: `gd-pre-*`, `gd-g1-*`, `gd-g2-*`, `gd-t1-*`, `gd-t2-*` |
| `runs/` | per run: client and server logs, meta, `rec.json` (gzipped) |
