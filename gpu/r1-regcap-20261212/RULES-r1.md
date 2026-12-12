# R1: a probed kernel keeps the original kernel's register budget (2026-12-12)

Written before the build and every run of this step. User 12-12: "做寄存器上限". From
`gpu/real-tools-20261212` (A3): under S3, `lat`'s Q4_K mul_mat_vec_q compiles with 64 registers
against the unpatched kernel's 56 (9 -> 8 blocks of 128 per SM); held at 56 by `.maxnreg 60` it
costs 16.5-16.7% on tg128 against 19.2-20.1% as built.

## The change (bpftime, on L3 = 284a6c96b)

- **Original registers:** when `load_library_with_probes` has the original library loaded (the L2
  check), it records, for each probed kernel it finds, the original's register count
  (`cuKernelGetAttribute(CU_FUNC_ATTRIBUTE_NUM_REGS)`). Paths without that check (late attach,
  registration) record nothing and get no cap.
- **Patched registers:** from the compiler's info log (`--verbose`, already passed): per entry,
  registers and spill-store bytes.
- **Decision, per probed kernel with a recorded original:** registers are allocated in groups of 8
  per thread on this GPU. If the patched kernel needs more groups than the original
  (roundup8(patched) > roundup8(original)), it is capped; otherwise nothing changes.
- **Cap:** the module is compiled again with `.maxnreg` on each such kernel: first
  original + 4 (in A3's scan, 59-61 gave exactly 56), and if a kernel then still needs more groups
  than the original, once more with `.maxnreg` = original (ptxas may then go lower, e.g. 48). A
  result is kept only if no capped kernel spills more than uncapped (a kernel that still needs
  more groups than the original after the second try is kept as compiled: no worse than
  uncapped); if the first try spills more, the uncapped compile is used, if the second does, the
  first try's. A failing capped compile also keeps the previous program. At most two extra compiles of a
  module, only for modules with a kernel to cap.
- **Off:** `BPFTIME_CUDA_REG_CAP=0`. The module cache key gains the cap's inputs (the policy and
  each probed kernel's original register count), so capped and uncapped modules never share an
  entry. The PTX override path is not capped (the override is compiled as given).
- Every capped kernel is logged: name, original, uncapped, capped registers, the `.maxnreg` used.

## Checks

- **G1 (tests):** new unit tests: the info-log parser; the `.maxnreg` insertion (with and without
  `.maxntid`/`.minnctapersm`, an existing `.maxnreg` lowered, not raised); the decision (groups of 8).
  Suites as L3: record stream 25/25, other GPU suites 81/81 + `[cuda-no-device]` 1/1,
  `bpftime_nv_attach_tests` with only `[ptx-failure]` failing.
- **G2 (where the cap applies, untimed):** every probe object of `cum-20261210` and
  `acc-20261211` (dumps.sh) and the five real tools on pp512 and tg128, on R1: the log's cap lines.
  The patched PTX before the cap is unchanged from L3 (dumps byte-identical; the dump is written
  before compiling). Objects with no cap line run the same machine code as L3: not timed.
- **G3 (timed):** `lat` on tg128, R1 against L3 and p0, two passes, as `real-tools-20261212`
  (base, base-aa); plus every other (cell, object) where G2 shows a cap, timed against L3 by its
  round's rule (`acc-20261211` cells: cost per map, two passes; tools: overhead, two passes).
- **G4 (off switch, untimed):** `lat` tg128 with `BPFTIME_CUDA_REG_CAP=0` logs no cap and its
  compiled kernel has L3's 64 registers.

## Predictions (for honesty, not a rule)

- G2: `lat`'s Q4_K kernel capped to 56 (first try); few other caps (the minimal probes mostly keep
  the original's group: A1 found 56 for the minimal live-value probe).
- G3: `lat` tg128 about 16.5-17% (A3's r60), cheaper than L3 and than p0 beyond resolution.

## G2 result and the G3 items (12-12, written before G3's runs)

- G2 (`g2-r1.txt`): all 71 dumps byte-identical to L3's. Caps in 9 runs: of the 71 objects only
  `pp:mo1533` (rope_norm 25 -> 24 registers, original 17) and `srad1:mo1533` (srad_cuda_1
  25 -> 24, original 23); of the tools `lat` (pp: mul_mat_vec_q 64 -> 56; tg: that and rms_norm
  33 -> 32), `latmix` and `latold` (rms_norm 38 -> 32, rope_norm 34 -> 24), `histold` (rope_norm
  32 -> 24). Every capped kernel within the original's register groups; no "previous program" kept.
- G3 items, two passes each after an untimed pre-check that also fills each build's cache:
  - tools (`run_rt.sh`, the real-tools rule): pp `base`, `base-aa`, `lat`, `latmix`, `latold`,
    `histold`; tg `base`, `base-aa`, `lat`, `latmix`, `histold`; each tool on l3 and r1, plus
    tg `lat-p0`.
  - cells (`run_r1.sh`, `acc-20261211`'s rule, cost against the build's own empty probe): pp and
    srad1, items `empty`, `empty-aa`, `mo1533` on l3 and r1, five processes each.
