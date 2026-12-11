# fivf, 1532: why S10 is 6-7 ms per run slower than the plan-start build (2026-12-11)

Follow-up of `gpu/acc-20261211`, where FAISS IVF's per-thread array (1532) cost 0.7% on the
plan-start build (p0) and 1.4% on the current build (s10). User 12-11: "先查 FAISS IVF".
Rules written before any run: `RULES-fivf.md` (amendment A1 written before its runs, after the
results of steps 1-3, which it records).

## Answer

- **S1 did not make the probe dearer.** With each build's main body held fixed, the probe itself
  costs about 14 ms per run on both builds: 14.6 / 14.1 ms on p0 (`mo1532 - gateoff`) and
  14.7 / 14.7 ms on s10 (`mo1532 - empty`; s10's main body is the empty probe's), passes g1 / g2.
- **p0 looked cheaper because its probe changed how the whole FAISS kernel was compiled.** p0's
  probe calls a helper function; that call made ptxas compile the kernel `ivfInterleavedScan`
  with 57 registers instead of the empty probe's 64 and schedule its main body differently (145
  changed blocks in the SASS before the exit). That compile runs 8.4 / 5.9 ms per run faster than
  the empty probe's kernel, which hid about half of the probe's cost. Why it is faster (the
  register count, the schedule, or both) was not tested.
- **S1's inline lookup leaves the kernel's main body exactly as the empty probe has it** (64
  registers, same SASS apart from the stack pointer set-up and the call's two sync marks), so
  the probe's full cost shows.
- **So the program on s10 is still 6.1 / 6.5 ms per run slower than on p0, and that is real**,
  but it is the loss of a compile side effect in the application's kernel, not a dearer map.
- Occupancy plays no part: 16 blocks per SM in every version.

## The timed check (amendment A1)

`gateoff` = the build's `mo1532` PTX with only the probe's gate load pointed at a zero word: the
probe stays compiled in (same SASS as `mo1532`, checked) and returns at run time.

| ms per run, median of 5 (g1 / g2) | empty | gateoff (probe compiled in, not run) | mo1532 (probe runs) |
|---|---:|---:|---:|
| p0 | 1041.52 / 1039.22 | 1033.17 / 1033.29 | 1047.75 / 1047.39 |
| s10 | 1039.15 / 1039.18 | 1040.22 / 1040.07 | 1053.88 / 1053.89 |

| difference, ms per run (g1 / g2) | p0 | s10 |
|---|---:|---:|
| gateoff - empty: what the probe's code shape does to the kernel's own work | -8.35 / -5.93 (beyond resolution in both passes) | +1.06 / +0.90 (within) |
| mo1532 - gateoff: the probe itself | +14.59 / +14.09 | +13.66 / +13.82 (see below) |
| mo1532 - empty: the cost as `acc-20261211` measured it | +6.23 / +8.16 | +14.72 / +14.72 |

- Resolution per build and pass (largest of |empty - empty-aa| and empty's max-min): g1 3.07
  (p0) and 2.05 (s10), g2 0.57 and 0.98 ms. All 80 units valid, clocks fixed throughout.
- `acc-20261211`'s finding reproduces: s10's `mo1532` is 6.12 / 6.50 ms slower than p0's,
  beyond resolution in both passes.
- **s10's gate-off variant is not a perfect hold:** it reads the gate with `ld.global` where s10's
  `mo1532` uses `ld.const` (p0's gate is `ld.global` in both). Its main body is the empty probe's,
  so for s10 `mo1532 - empty` (14.72 / 14.72 ms) is the probe's own cost; `mo1532 - gateoff`
  differs from it by the gate's form (about 1 ms, within resolution). Either way the two builds'
  probes cost the same within about 1 ms; the rules set no test for that difference.
- Counts: every `mo1532` unit's 1532 sum is 54,525,952 and every `gateoff` unit's is 0 (the
  probe never ran), in `out/analysis-g.txt`.
- Predictions: (B) held. `gateoff-p0` was 5.9-8.4 ms faster than `empty-p0` (predicted 6-7);
  `gateoff-s10` equalled `empty-s10` within resolution; the probe's own cost is about 14 ms on both
  builds.

## Steps 1-3 (no timing): where the time is, registers, occupancy, SASS

- **nsys (`nsys-fivf.txt`, two untimed passes):** the probed kernel runs 26 times per run (grid
  32x1024, block 64: 2,097,152 threads, the map's thread count). Its summed time over the build's
  empty probe: p0 +4.0 / +7.9 ms, s10 +14.4 / +14.6 ms. All other kernels differ between the two
  builds' `mo1532` by 0.2 / 1.5 ms. As run, registers are 64 (both empties, s10's `mo1532`) and
  57 (p0's `mo1532`).
- **Occupancy (`occ-fivf.txt`, the driver's calculator on the offline cubins):** 16 blocks per
  SM for all four, the per-SM block limit.
- **SASS (`static-fivf.txt`):**

| probed kernel | registers | stack | SASS instructions | memory instructions | changed blocks against the empty probe (before the exit) |
|---|---:|---:|---:|---:|---:|
| empty (p0 = s10, identical) | 64 | 0 B | 5000 | 272 | - |
| mo1532, s10 | 64 | 592 B | 5048 | 275 | 3 (stack pointer set-up, the call's sync marks) |
| mo1532, p0 | 57 | 632 B | 5696 | 393 | 145 |

Changed blocks: `difflib` over SASS with addresses and register names normalised
(`sass_fivf.py`). RULES-fivf.md's "316 places" for p0 counted `diff` hunks of the same comparison.

## What this means beyond this cell

- **The empty probe is not always a clean zero.** A probe's code shape (here, a real call) can
  change the register allocation and schedule of the whole host kernel, which moves the kernel's
  own work, faster or slower. Comparing against the empty probe then mixes that effect into
  the map's cost. On fivf it made p0's 1532 look half as dear as it is. On kernels where the
  same change slows the kernel, it would make a map look dearer (fsel at p0: 49 registers, one
  block per SM fewer, K11).
- **The faster compile belongs to FAISS's kernel, not to the map.** p0's compile of this kernel
  (57 registers, a different schedule) runs faster than the empty-probe compile (64 registers);
  the unprobed kernel was not compiled or run here, and which of the two changes makes it faster
  was not tested.

## Files

- `RULES-fivf.md`.
- `scripts/`: `nsys_fivf.sh`, `nsys_target.sh`, `nsys_read_fivf.py`, `occ_fivf.py`,
  `sass_fivf.py`, `make_gateoff.py`, `run_fivf.sh` (run_acc.sh plus the gate-off items),
  `analyze_fivf.py`.
- `out/`: `analysis-g.txt` and `out-g.log` (the timed check), `out-gpre.log` (pre-check),
  `out-g-void-unsplit.log` (void first attempt, not read), `nsys-fivf.txt`, `out-nsys-n1.log`,
  `out-nsys-n2.log` and the nsys driver logs, `occ-fivf.txt`, `static-fivf.txt`, `ptxas/`
  (the six offline ptxas reports), `ovr-gateoff-p0.diff`, `ovr-gateoff-s10.diff`,
  `ptx-sha256.txt`, `out-dump-empty.log`. The PTX dumps, cubins and nsys traces (12-13 MB
  each) stay in `proto/fivf` and `proto/acc`.
