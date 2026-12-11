# L2: a fatbin with no probed kernel is loaded as it is, before any extraction (2026-12-11)

Written before the build and every run of this step, after the census and one measured start
(both below; no other runs). User 12-11: "开始 L2". PLAN (`gpu/opt-plan-20261207`) P16 / L2.

## What was found before writing this

- **Census (`census.txt`, no runs):** FAISS loads libfaiss.so (182 fatbins, all with PTX),
  libcublas.so.13 (193, 188 with PTX) and libcublasLt.so.13 (2,617, 290 with PTX): 2,992
  fatbins, 660 with PTX, as mbench counted. Every PTX and ELF payload is zstd-compressed
  (`28 b5 2f fd`), so a probed kernel's name cannot be found in the raw bytes.
- **One eager start on L1 (`out-eager0.log`, fivf `mo1532`, untimed):** 130.0 s client time;
  2,992 cuobjdump calls over about 126 s; 687 PTX pass runs; the patched module's compile 2 s;
  MemAvailable down to 1,610 MiB from 5,831 before the run.
- The load hook (`load_library_with_probes`, on `cuLibraryLoadData`) gives every fatbin to
  `patched_image_for_fatbin`, which runs cuobjdump and the passes on all of its PTX before it
  can tell whether a probed kernel is there.

## The change (bpftime, on L1 = b6e9ded98 / 80f1fca7a)

In `load_library_with_probes`, before `patched_image_for_fatbin`: load the original image; ask
the driver (`cuLibraryGetKernel`) for each probed kernel; if none is in it, return the original
library (no cuobjdump, no passes: the load the application asked for). If one is, unload it and
continue exactly as before (extract, patch, compile, load the patched image). The driver reads
every format (compressed, PTX-only, no PTX), so nothing is guessed from the bytes.

What it costs: a fatbin that holds a probed kernel is loaded once more (and unloaded) before it
is patched. A failing original load returns its error, as before.

## Checks

- **G1 (suites):** as L1: record stream 25/25, other GPU suites 81/81 plus `[cuda-no-device]`
  1/1, `bpftime_nv_attach_tests` 114/115 (only `[ptx-failure]`).
- **G2 (static):** dumps of all 71 probe objects on L2 (`dumps.sh`, as in L1, each cell in its
  harness's loading mode) equal L1's byte for byte: the patching is unchanged, only which
  fatbins reach it.
- **G3 (the target, untimed, one process each):** fivf and fsel with `mo1532` under
  `CUDA_MODULE_LOADING=EAGER`, on L1 and on L2: client time, cuobjdump calls, pass runs, the
  lowest MemAvailable, the 1532 count. Then fivf and fsel on L2 in the harness's lazy mode:
  valid, counts as 12-03, cuobjdump calls.
- **Timing:** none of the timed regions, if G2 holds (same machine code, and loading happens
  before the region).

## Predictions (for honesty, not a rule)

- G2 holds for all 71 objects.
- G3, fivf eager: client time from about 130 s to under 10 s; cuobjdump calls 2,992 -> 1 (the
  fatbin holding the probed kernel); pass runs 687 -> 1; lowest MemAvailable much closer to
  the start value.
- G3, fsel eager: on L1 it may run out of memory (mbench); on L2 about 70-75 s, of which about
  68 s is the patched module's compile (L3's target).
- Lazy mode: cuobjdump calls 7 -> 1.

## Addendum 1 (12-12, after G1-G3; untimed)

Two checks added after the results, neither changes a verdict:
- **Fail-open:** the new branch unloads the original before patching; if patching then fails,
  the original must load again. One fivf start on L2 with a PTX override the compiler refuses
  (the L2 dump with `.version 9.9`, `ovr-refused/`, through `EXTRAVX` in `run_l2.sh`): expected
  client rc 0, the metric printed, one "could not be patched", a 1532 sum of 0.
- **The extra load where nothing is gained:** client time per probe object in the untimed dump
  passes of L1 and L2 (`startup_cmp.py`), descriptive only.
