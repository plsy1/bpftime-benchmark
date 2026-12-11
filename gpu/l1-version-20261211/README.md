# L1: a patched module keeps the highest `.version` of its parts (2026-12-11)

PLAN step L1 (`gpu/opt-plan-20261207`, problem P15). User 12-11: "开始 L1". Rules written before
the build and every run: `RULES-l1.md`.

## Outcome

- **CUTLASS's kernels are now probed without any hand-made PTX override.** On csg, chg and chc,
  27 of 27 untimed runs patch the module (no "could not be patched"), load the patched image and
  count exactly as on 12-03 (1531-1533 sums and 1534 attempts: 5,963,776 / 10,616,832 /
  45,208,576 per run).
- **No timing was needed.** For every probe object of `cum-20261210` and `acc-20261211`, L1's
  patched PTX is S10's with only the `.version` line changed (8.1 -> 9.2), and the two compile
  to identical SASS in every function. For CUTLASS, L1's patched PTX is byte for byte the
  override `acc-20261211` ran. So the machine code of every measured cell is unchanged.
- bpftime commit b6e9ded98 on `proto/map-model-70f7bc1f`; frozen build `builds/l1-b6e9ded98`
  (agent b79233f0, server 04f2161a, its own pass libraries).

## Why every module changes, not only CUTLASS's

A patched module is the trampoline (`.version 8.1`), the probe switch and the module's PTX, and
`filter_out_version_headers_ptx` kept the first `.version`. All our workloads are built by CUDA
13.2 and carry `.version 9.2` (hotspot, srad, lud, CUTLASS, 149 llama.cpp modules, 182
libfaiss.so modules). Their PTX compiled under the 8.1 header only because it uses nothing newer;
CUTLASS's does, so ptxas refused it and all its kernels ran unprobed. With L1 every patched
module says 9.2.

## The change (b6e9ded98)

- `ptxpass::filter_out_version_headers_ptx`: one `.version` line kept, at the first one's place,
  carrying the highest version of all parts, compared as (major, minor) integers (8.10 above 8.9).
- `rewrite_ptx_target` (sm_100 and newer, 8.5 / 8.8 / 8.7): only raises the version to the
  architecture's minimum, never lowers it (a 9.2 module on sm_100 used to become 8.5). Not
  reachable on Orin; covered by a unit test only.
- `CLAUDE.md` one rule line; detail in `attach/nv_attach_impl/README.md`.

## Checks

| check | what | result |
|---|---|---|
| G1 | new tests (filter: highest of several, 8.10 > 8.9, one line; `rewrite_ptx_target`: raises 8.1, keeps 9.2) | pass |
| G1 | record stream suites | 25 of 25 |
| G1 | other GPU suites, then `[cuda-no-device]` alone | 81 of 81, 1 of 1 |
| G1 | `bpftime_nv_attach_tests` | 114 of 115; the failure is `[ptx-failure]`, failing since before S2 (S10: 112 of 113; the two new cases pass) |
| G2a | 71 objects (16 lud/tg, 34 hot/srad1/fsel/fivf/pp, 21 CUTLASS): L1 = S10 with 8.1 -> 9.2; CUTLASS: L1 = acc's override | 71 of 71 |
| G2b | 50 S10/L1 pairs compiled (ptxas sm_87 -O3), SASS per function | identical in every function (lud 3, tg 317, pp 52, fsel 16, fivf 2, srad1 2, hot 1 per object) |
| G2b control | the comparator on two different lud probes (empty, 1531) | flags `lud_internal` (the probed kernel), the other two equal |
| G3 | csg, chg, chc on L1, 9 items each, no override | 27 of 27 valid, counts as 12-03 |
| G3 | 1534 identities (`analyze_mb.check_1534`) on the six record-stream units | 6 of 6 (`out/g3-1534.txt`) |

- **CPU contention note (G3, untimed):** chg ran at about 1,142 ms per run during G3, while G2's
  offline compiles occupied the CPU. Rerun with an idle CPU (`out-chg-sanity.log`, one process
  each): L1 1,024.8 ms, S10 with acc's override 1,012.1 ms, both inside chg's usual spread
  (997-1,037 ms per process in `acc-20261211`). The machine code is identical (G2a), so no
  timing follows.

## Predictions against results

| prediction | result |
|---|---|
| G2a holds for every object | held (71 of 71) |
| G2b identical SASS for every object (low confidence) | held (50 of 50 pairs, every function) |
| G3: all three CUTLASS cells patch and count as with the overrides | held (27 of 27) |

## Consequences

- **Every PTX override made before L1 is dead on L1 and later builds.** An override is keyed by
  the sha256 of the generated PTX, and L1 changes that text (the `.version` line) for every
  module. This covers `mbench/ovr`, `acc/ovr-s10`, the K-check ladders and the fivf gate-off
  variants. They still apply on the frozen builds they were made for (p0, S7, S10). A harness
  that requires an override reports INVALID on L1; one that does not silently runs the built
  form. New overrides must be made from L1 dumps.
- **A module newer than the agent's compiler is now refused.** The agent's compiler (CUDA 13.2)
  accepts up to `.version 9.2`; ptxas on an L1 dump with the line set to 9.3 or 9.9 stops with
  "Unsupported .version" (`out/g2-newer-version.txt`). Before L1 such a module was compiled under
  the trampoline's 8.1 and worked if it used nothing newer. It fails open (the original image
  loads, the module runs unprobed), so this is a coverage trade-off, not a safety problem.
  Retrying at the trampoline's version was not built.

## What this does not cover

- No timed run: by G2 the measured cells run the same machine code as before.
- Modules whose PTX is newer than 9.2 or older than 8.1 were not seen here.
- `rewrite_ptx_target`'s sm_100+ path is unit-tested only.
- `[ptx-failure]` (a PTX compile error does not reach the caller as an exception) is still open.

## Files

- `RULES-l1.md`.
- `scripts/`: `dumps.sh` (all dumps for one build), `run_cum_l1.sh` and `run_acc_l1.sh` (the
  cum and acc runners with a third build `l1`; CUTLASS on l1 without override), `g2.py`.
- `out/`: `g2-l1.txt`, `g2-control.txt`, `g2-newer-version.txt`, `g3-1534.txt`,
  `dumps-sha256.txt` (every S10 and L1 dump),
  `out-dumps-s10.log`, `out-dumps-l1.log`, `out-g3.log`, `out-chg-sanity.log`, `g1/` (suites).
