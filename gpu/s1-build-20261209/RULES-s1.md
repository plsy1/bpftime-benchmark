# Rules: step S1, 1532's lookup inlined with a warp-adjacent index (2026-12-09)

Written before any code of this step. The user decided 12-09 ("按推荐来", after K11) to build the
plan's next step, S1 (`gpu/opt-plan-20261207/PLAN.md`, section 4; decision 2 (a): the index
changes). The register cap on patched kernels, K11's further candidate, is not built.

## What is built (on `proto/map-model-70f7bc1f`, from c4982a786 = S2)

1. **The index, for 1532 only.**
   - The trampoline gets `warp_adjacent_thread_id()`. It is the block's linear number times the
     block size, plus the thread's linear number in its block, with x fastest (the order warps
     are formed in). It is computed in unsigned 64-bit:

     ```
     block   = ctaid.x + nctaid.x * (ctaid.y + nctaid.y * ctaid.z)
     size    = ntid.x * ntid.y * ntid.z
     in_blk  = tid.x + ntid.x * (tid.y + ntid.y * tid.z)
     id      = block * size + in_blk
     ```

     For one-dimensional launches this equals today's `getGlobalThreadId()`.
   - Helper 1's 1532 branch uses it, through a new `device_array_offset`.
   - `array_map_offset` (the two upstream per-thread array maps, in lookup and update) and the
     1527 ring keep `getGlobalThreadId()`. Decision 2 names 1532 only.
2. **The inline lookup.**
   - The routing pass gets 1532 descriptors (fd, device copy, value size, entries, thread count)
     from the agent, as it does for 1531.
   - A helper-1 call with a constant fd on a 1532 map with a device copy becomes inline code:
     - the key (forwarded from its store when the pass can, as for 1531);
     - the same index as the trampoline, in the same arithmetic;
     - both bounds (key < entries, id < thread count);
     - address = copy + (key × thread count + id) × value size, or NULL (`selp`);
     - the geometry and the copy as immediates.
   - Its result register joins the sum-map set, so 64-bit adds on it take the `.global` form.
   - A 1532 map without a device copy keeps the trampoline's call, and so does a non-constant fd.
   - A new counter, `device_array_lookups`, is logged with the other routing counters.
3. **The warning.**
   - Today helper 1 prints once per module when a thread or key falls outside a 1532 map; the
     inline path has no such print.
   - The agent therefore warns once per map, on the CPU, at a launch of a patched kernel whose
     grid × block exceeds an enabled 1532 map's thread count. Every launch path that substitutes
     a patched kernel gets the check, or the commit says which one does not.
   - The trampoline path keeps its device warning.
4. **Documentation.** The comments and READMEs that describe 1532's slot numbering are updated.

## Gates, in order, before any timed run

- **G0 (toolchain).** Before any change, `trampoline_ptx.h` regenerated from the unchanged source
  must equal the committed one byte for byte. If it does not, stop and report: every patched
  module would change, not only 1532's.
- **G1 (tests).**
  - **PTX-text routing tests**, in the style of `test_sum_map_routing.cpp`:
    - the constant-fd lookup becomes inline;
    - without a copy, or with a non-constant fd, the call stays;
    - a large map takes the 64-bit index;
    - adds on the result take the `.global` form;
    - a register written elsewhere keeps the guarded atomic;
    - forwarded keys.
  - **A GPU same-slot test.**
    - One kernel looks up the same 1532 map with a constant fd (routed inline) and with a
      non-constant fd (the trampoline's helper 1). For every thread it writes both pointers.
    - Launches: one-dimensional, 1 × 256 × 1 blocks on a two-dimensional grid, and a
      three-dimensional launch.
    - Every thread's two pointers must be equal and non-null, and the slots must cover every
      thread exactly once.
    - On the one-dimensional launch the slot must equal today's index.
  - **The control.** The same test, run once on a deliberately wrong inline index (y and x
    swapped), must fail. This is checked once and not committed in the wrong form.
  - **Existing suites.**
    - nv_attach tests pass, except `[ptx-failure]`, which fails today already (12-08).
    - The GPU suites `[gpu-devhash-device]` and the recstream GPU tests pass.
- **G2 (registers on fsel; this decides P14).**
  - The S1 build's patched fsel module is dumped and compiled by ptxas (sm_87 -O3 -v), and the
    occupancy calculator is run on it, as in K11.
  - Required: `l2SelectMinK<int, float, 32, 2, 128>` at 48 registers or fewer with 0 spills, and
    10 blocks per SM.
  - If it is at 49 or more, stop and report. Adding a cap is the user's decision.
  - The registers of the tg and pp kernels (both builds) are reported, not gated.
- **G3 (exact counts).** In every run of the S1 build:
  - fsel: 1532 sums 4,456,448, with 65,536 nonzero words and 0 failed lookups;
  - tg and pp: the counts rec-cost checked (every thread execution counted once).

## Builds

- **The S2 baseline is frozen first.** `build-cuda`'s agent and server (md5 011ee02a… and
  52e2a7d6…, c4982a786) are copied to `bpftime-gpu-work/builds/s2-c4982a786/runtime/{agent,
  syscall-server}/`. Those two files are all `run.sh` uses.
- **The S1 build.** S1 is built in `build-cuda`, with only the needed targets: agent, server,
  nv_attach tests, the runtime GPU unit tests. The full build stops in two benchmark files today.
  Its agent and server are frozen the same way, to `builds/s1-<sha>/`.
- **Both frozen copies are timed**, and their md5s are logged by the runner before every unit.

## Timed passes (after G0-G3)

- **Cells:**
  - **fsel:** as K10 and K11, with `MB_TEMP_MB=1024`, lazy loading and the exit probe on
    `l2SelectMinK`. The time is FAISS's region timer, ms per run.
  - **tg:** `mul_mat_vec_q`, `llama-bench -p 0 -n 128`. The value is tokens/s.
  - **pp:** RoPE-K, `llama-bench -p 512 -n 0`. The value is tokens/s.

  tg and pp run as rec-cost's `run_mo.sh` does.
- **Items per cell:**
  - `e2`: the empty probe on S2;
  - `ea2`: the empty probe on S2, a second time (the A/A pair);
  - `m2`: the 1532 minimal probe on S2;
  - `e1`: the empty probe on S1;
  - `m1`: the 1532 minimal probe on S1.
- **Passes.** Two passes, `p1` and `p2`. Each item runs 5 times (fsel: 5 processes; tg and pp: one
  process with `-r 5`, as rec-cost). The order is shuffled by the pass label. Clocks are checked
  before every unit (cpu5 1,728,000 kHz, GPU 1,020 MHz, EMC as at the start), under the GPU lock
  and `timeout`, with no CPU-heavy work alongside.
- **Validity:**
  - rc 0 for client and server;
  - the exact counts of G3 for `m1` and `m2`;
  - the right build's md5s;
  - no override and no dump lines.

## Reading (committed now)

- **Per cell, the cost of 1532 on each build:**
  - fsel: `m - e` in ms per run;
  - tg and pp: the drop `1 - m / e` in % of tokens/s.
- **Resolution, per cell, as the K checks and rec-cost:** the largest of
  - the A/A `|e2 - ea2|` in each pass;
  - `e2`'s pass shift;
  - the pass shifts of the two items compared;
  - for tg and pp also the spread of samples 3-5, as rec-cost.

  A difference is "beyond" only if it exceeds the resolution in both passes, with the same sign.
- **Statements:**
  1. **The empty probe unchanged:** `e1 - e2` within resolution. Otherwise it is reported, and
     the gain is read as the difference of the two costs, not as `m2 - m1`.
  2. **S1 gains on the cell:** `m1` better than `m2`, beyond resolution.
  3. **P14 removed (fsel only):** `m1 - e1` within resolution.
  4. **No regression:** on no cell is `m1` worse than `m2` beyond resolution. A regression
     anywhere stops the step: S1 is not kept as built, and the user is told.
- **The plan's bounds, set beside the results:**
  - fsel: about all of P14 (3.4-3.6% in K10);
  - tg: about 8-9 points of 24.8% (rec-cost: dispatch, index and bounds, call);
  - pp: about 9 of 9.7-9.9% (the warp-adjacent index).

  A gain below its bound is reported. It is not a reason to revert.
- **The two levels.** If fsel's runs again fall on two levels about 10 ms apart, the
  medians inside each level are reported beside the rule's reading, labelled "after the runs,
  not by the rules".

## Not concluded here

- The acceptance of section 5 of the plan, after all steps.
- Other kernels' register counts with S1.
- Whether 1532's footprint (P9) changes. It does not by design: one slot per thread, as today.

## G0 outcome and the S2 freeze (written 12-09, before any change)

- **G0 passes.** `trampoline_ptx.h` and `default_trampoline-device-sm_61.ptx`, regenerated from
  the unchanged source with clang++-16 (the B6 commit's compiler; the Makefile names clang++-17,
  which this board does not have), equal the committed files byte for byte. clang++-15 differs.
  S1's header is regenerated with clang++-16.
- **The S2 freeze.** `builds/s2-c4982a786/runtime/agent/libbpftime-agent.so` (md5
  011ee02ab8b88f23613a838703102026) and `.../syscall-server/libbpftime-syscall-server.so`
  (52e2a7d6825095b3bd949b02d27075fe) were copied from `build-cuda`. Their md5s are the same as K10's
  and K11's.

## Amendment B1 (written 12-09, before any test of S1 ran)

The G1 control is committed as a test of its own, not as a one-time edit of the pass:
"A wrong inline thread number is caught" (`[gpu-device-array]`).
- It swaps `%tid.x` and `%tid.y` in the routed text of the inline lookup only.
- It requires the 2-D and 3-D launches to show differing pointers and wrong slots.
- The one-dimensional launches have `tid.y` = 0 and cannot show the swap.

The 3-D launch here is grid 3 × 2 × 2 with blocks of 8 × 4 × 2. A fourth launch (20 × 256
threads, more than the map's 4,096) checks that both paths give NULL past the map.

## G1 first run (written 12-09, after the first run of the GPU tests)

- **The same-slot test passes.** On every launch, every thread's inline and called pointers are
  equal; no slot is wrong or repeated; the one-dimensional launch gives the old number; threads
  past the map get NULL from both paths.
- **The control's expectation was wrong; the mutation was not.**
  - B1 expected the swap of `tid.x` and `tid.y` to show on the 2-D and 3-D launches. It shows on
    the one-dimensional launch (1,020 of 1,024 threads differ) and on the 3-D launch (672 of 768).
  - It cannot show on 1 × 256 × 1 blocks: there `ntid.x` = 1 and `tid.x` = 0, so the swapped
    number is the same.
  - The expectation is corrected to: the 1-D and 3-D launches must differ, and the 2-D launch
    must not. The mutation is unchanged.
- **The 20 × 256 launch.** The trampoline's device warning printed once ("GPU thread 5024 …
  outside map 14"), as expected for the called path.

## G1 outcome and the S1 freeze (written 12-09, before G2)

- **G1 passes.**
  - `[device-array-routing]`: 7 cases, 51 assertions.
  - `[gpu-device-array]`: both cases.
  - nv_attach tests: 106 of 107 pass. The failure is `[ptx-failure]`, which failed before.
  - Runtime GPU suites pass: `[cuda-host-call]`, `[cuda-ringbuf]`, `[gpu-map-host]`,
    `[gpu-recstream-device]`, `[gpu-recstream-cpu]`, `[gpu-devhash-cpu]` and
    `[gpu-devhash-device]`.
- **S1 is committed** on `proto/map-model-70f7bc1f` as efbc0cad3.
- **The S1 freeze.** It is in `builds/s1-efbc0cad3`: agent md5 9476c9357871ff7dea364486857f6532,
  server d342d2b70b077e9086e1742187ac41a5.

## G2 outcome (written 12-09 20:05, before `pre`)

`g2-s1.txt`. These are the dumps of the S1 and S2 builds, taken by the untimed `dump` items.
The S1 dumps each made one lookup inline.

| kernel | S2 | S1 |
|---|---|---|
| fsel `l2SelectMinK` | 49 registers, 632 B frame, 9 blocks per SM | **48 registers, 592 B frame, 0 spills, 10 blocks per SM: G2 passes** |
| tg `mul_mat_vec_q` (probed) | 56 registers | 56 registers |
| pp `rope_norm` | 32 registers | 17 registers |

No other entry in the three modules changed.

Next: `pre`, then `p1` and `p2`.

## Pre-check outcome (written 12-09 20:20, before `p1`)

`s1f-pre-*` and `s1l-pre-*` were VALID: all 15 items rc 0, the right builds, no override.
- fsel's 1532 items counted 4,456,448, with 65,536 words and 0 failed lookups.
- With `-r 1`, tg's and pp's 1532 items counted the same on both builds: tg 3,161,849,856 with
  720,896 words; pp 23,068,672 with 524,288 words; 0 failed lookups.
- The full-pass counts of G3 apply to `p1` and `p2`.
- No rule changes. Next: `p1`, `p2`.
