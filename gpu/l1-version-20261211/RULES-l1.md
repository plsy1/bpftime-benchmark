# L1: a patched module keeps the highest `.version` of its parts (2026-12-11)

Written before any build or run of this step. User 12-11: "开始 L1". PLAN (`gpu/opt-plan-20261207`)
P15 / L1: a patched module is the trampoline (`.version 8.1`), the probe switch and the module's
own PTX; `filter_out_version_headers_ptx` keeps the first `.version`, so every patched module
says 8.1. CUTLASS's PTX needs 9.2, ptxas refuses it and every kernel in it runs unprobed unless
a hand-made override changes the line (`acc-20261211` used 21 such overrides).

All our workloads are built with CUDA 13.2: hotspot, srad, lud, CUTLASS, llama.cpp (149
modules) and libfaiss.so (182 modules) all carry `.version 9.2`. So the fix moves **every**
patched module we measure from 8.1 to 9.2, not only CUTLASS's.

## The change (bpftime, on S10 = 92d68ce8c / 0a53a5912)

1. `ptxpass::filter_out_version_headers_ptx` keeps one `.version` line, at the first one's place,
   carrying the highest version among all of them, compared as (major, minor) integers.
   `.target`, `.address_size` and comments as before (first kept).
2. `rewrite_ptx_target` (sm_100 and newer: 8.5 / 8.8 / 8.7) only raises the version to the
   architecture's minimum, never lowers it. Not reachable on Orin (sm_87); unit test only.
3. Tests: the filter picks the highest of several, orders 8.10 above 8.9, keeps exactly one
   line; `rewrite_ptx_target` raises 8.1 to 8.5 for sm_100 and keeps 9.2.

## Checks

- **G1 (suites):** the new unit tests pass; the GPU suites as at S10: record stream 25/25, the
  other GPU suites 81/81 plus `[cuda-no-device]` 1/1, `bpftime_nv_attach_tests` with only the
  pre-existing `[ptx-failure]` failing.
- **G2 (static, decides whether timing is needed):** untimed dumps of the patched PTX on S10 and
  on L1 for every probe object of `cum-20261210` (lud, tg) and `acc-20261211` (hot, srad1, fsel,
  fivf, pp, csg, chg, chc).
  - G2a: each L1 dump equals the S10 dump with only the `.version` line changed (8.1 -> 9.2).
    For CUTLASS, the S10 dumps are the ones `acc-20261211` made its overrides from, so L1's
    dump must equal that override byte for byte (sha256 in `acc-20261211/out/ovr-s10-sha256.txt`).
  - G2b: each pair compiled offline (ptxas sm_87 -O3, the agent's options); SASS of every
    function compared. Identical SASS means the same machine code runs, so no timing is needed
    for that object.
  - Any object whose SASS differs gets a timed check (cost per map, S10 against L1, as
    `acc-20261211`'s rule) on its cell. Nothing else is timed.
- **G3 (untimed runs):** csg, chg and chc with no override on L1: no "could not be patched", the
  patched image loaded, the 1531-1533 sums equal 12-03's counts, the 1534 identities hold.

## Predictions (for honesty, not a rule)

- G2a holds for every object.
- G2b: identical SASS for every object (the version line does not change code generation for
  PTX that compiles under both). Low confidence: not checked before.
- G3: all three CUTLASS cells patch and count as with the overrides.
