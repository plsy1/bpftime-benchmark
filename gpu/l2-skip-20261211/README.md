# L2: a fatbin with no probed kernel is loaded as it is (2026-12-11/12)

PLAN step L2 (`gpu/opt-plan-20261207`, problem P16). User 12-11: "开始 L2". Rules written before
the build and every run except the census and one measured start, which they record:
`RULES-l2.md`.

## Outcome

| one start each (untimed) | before (L1) | after (L2) |
|---|---:|---:|
| FAISS IVF, eager loading: client time | 127.7 s (130.0 s in an earlier run) | 5.8 s |
| FAISS k-selection, eager loading: client time | 194.8 s | 74.0 s, of which 68 s is the patched module's compile (L3) |
| cuobjdump calls per start (eager) | 2,992 | 1 |
| PTX pass runs per start (eager) | 687 | 1 |
| lowest MemAvailable during the start (IVF / k-selection, eager; indicative) | 1,082 / 861 MiB (IVF 1,610 MiB in the earlier run) | 2,572 / 2,365 MiB |
| lazy loading: cuobjdump calls (IVF / k-selection) | 10 / 7 (S10, `acc-20261211`) | 1 / 1 |
| lazy loading: client time (IVF / k-selection) | 6.9 / 72.2 s (S10) | 3.8 / 71.4 s |

- Every run valid, every 1532 count as 12-03 (IVF 54,525,952, k-selection 4,456,448).
- MemAvailable is indicative: the same L1 configuration gave 1,610 and 1,082 MiB in two runs, and
  the runner does not record the value at the start of a unit; the gain is larger than that
  spread.
- **Elsewhere the extra load costs little and many-fatbin programs gain** (addendum 1, untimed
  dump passes, one process per object, median change per cell): Rodinia hot, srad, lud and the
  three CUTLASS cells +0.02 to +0.11 s per start; llama.cpp pp 16.4 -> 3.3 s, tg 38.4 -> 34.6 s;
  FAISS IVF (lazy) 6.9 -> 3.8 s, k-selection (lazy) 72.2 -> 71.7 s (`out/startup-cmp.txt`).
- The patched modules are unchanged: all 71 probe objects of `cum-20261210` and `acc-20261211`
  dump byte for byte as on L1 (G2), so no timed region was run.
- bpftime 4651aa0b3 (+ 13dcf3b61: rule wording, README) on `proto/map-model-70f7bc1f`; frozen build `builds/l2-4651aa0b3` (agent
  dd02f227, server dc1906a5; pass libraries the same files as L1's).

## What was found first (`out/census.txt`, `out/out-eager0.log`)

- FAISS loads libfaiss.so (182 fatbins, all with PTX), libcublas.so.13 (193, 188 with PTX) and
  libcublasLt.so.13 (2,617, 290 with PTX): 2,992 fatbins, 660 with PTX. Every PTX and ELF
  payload is zstd-compressed, so a kernel name cannot be searched in the raw bytes.
- The load hook gave every fatbin to cuobjdump (about 42 ms each inside FAISS's process) and
  every PTX module to the passes, before it could tell whether a probed kernel was there:
  about 126 s of a 130 s eager start of FAISS IVF.

## The change (4651aa0b3)

`load_library_with_probes` (the `cuLibraryLoadData` hook) now loads the original image first
and asks the driver (`cuLibraryGetKernel`) for each probed kernel. Without one, the original
library is returned as the application asked for it (no cuobjdump, no passes; the answer is
remembered for the fatbin). With one, it is unloaded and patched exactly as before. The driver
reads every format (compressed, PTX-only, no PTX), so nothing is guessed from the bytes. Cost:
the fatbin that holds a probed kernel is loaded once more before it is patched.

## Checks

| check | result |
|---|---|
| G1: record stream suites | 25 of 25 |
| G1: other GPU suites, then `[cuda-no-device]` | 81 of 81, 1 of 1 |
| G1: `bpftime_nv_attach_tests` | 114 of 115; the failure is `[ptx-failure]`, failing since before S2 |
| G2: 71 probe objects dumped on L2 (each cell in its harness's loading mode) | 71 of 71 byte-identical to L1's, no patch failure |
| G3: IVF and k-selection, eager on L1 and L2, lazy on L2 | table above, every run valid |
| Addendum: fail-open after the new unload (IVF on L2, a patch the compiler refuses) | the compile refused ("Unsupported .version 9.9"), "could not be patched … run unpatched", the original loaded again; FAISS finished (1,040.6 ms, the unprobed time), client rc 0, 1532 sum 0 (`out/out-failopen.log`) |

No suite drives `load_library_with_probes` (its only test recognizes fatbins), so G1 shows only
that nothing else broke; the evidence for the new branch is G2, G3 and the fail-open check.

## Predictions against results

| prediction (`RULES-l2.md`) | result |
|---|---|
| G2 holds for all 71 objects | held |
| IVF eager: under 10 s, cuobjdump 2,992 -> 1, pass runs 687 -> 1, MemAvailable closer to the start | held: 5.8 s, 1, 1, 2,572 MiB lowest |
| k-selection eager: L1 may run out of memory; L2 about 70-75 s, about 68 s compiling | L1 did not run out of memory (194.8 s, 861 MiB lowest); L2 74.0 s with a 68 s compile |
| lazy: cuobjdump 7 -> 1 | held for k-selection (7 -> 1); IVF had 10 on S10, 1 on L2 |

## What this does not cover

- The late-attach path (`bootstrap_existing_fatbins`) still sends every fatbin with PTX through
  cuobjdump and the passes.
- Every probe object here probes one kernel; no tool probing kernels in several fatbins ran on L2.
- The 68 s compile of k-selection's 5.4 MB patched module at every start: PLAN step L3.
- The extra load of a probed fatbin was not timed separately (it is inside the 5.8 s).
- Start-up times are single untimed runs; the timed regions were not rerun (G2).

## Files

- `RULES-l2.md`.
- `scripts/`: `census.py`, `run_l2.sh` (run_acc with builds l1/l2, a loading-mode override,
  `EXTRAVX` and the lowest MemAvailable per unit), `run_cum_l2.sh`, `dumps.sh`, `g2_l2.py`,
  `g3_read.py`, `startup_cmp.py`.
- `out/`: `census.txt`, `g2-l2.txt`, `g3.txt`, `startup-cmp.txt`, `out-failopen.log`,
  `out-eager0.log`, `out-g3-eager.log`, `out-g3-lazy.log`, `out-dumps-l2.log`, `g1/`.
