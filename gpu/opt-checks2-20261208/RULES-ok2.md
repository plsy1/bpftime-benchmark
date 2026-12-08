# Rules: checks K8 and K9, and S2's pre-test (2026-12-08)

Written before any timed run of this round. The user accepted all three recommendations on
12-08 ("都按推荐做"): build S2, add a check for `o1531-one` under lane keys, and run P14's next
check. Plan: results `gpu/opt-plan-20261207/PLAN.md`. Checks K1-K7: `gpu/opt-checks-20261207`.
Both checks are PTX overrides of a probe's patched PTX, as K1-K7; nothing in bpftime changes
for them.

- **K8** asks whether 求和数组(1531) could use one word per key for all threads (`one`). On
  12-07 `o1531-one` was cheaper than as built in both cells (lud 73-75%, tg 20% of 1531), but
  K3's rule did not ask about it, and its form under a key that differs between lanes was not
  measured.
- **K9** asks where 每线程数组(1532)'s cost on FAISS k-selection (fsel, P14: 34-35 ms per run,
  3.4%) is: in the kernel (the probe's code) or on the host (the agent having a 1532 map).

## Setup

- **Board:** Jetson Orin Nano, sm_87, CUDA 13.2. cpu5 runs at 1,728,000 kHz (min = cur) and the
  GPU at 1,020 MHz. EMC is taken as it is at the pass start. The clocks are checked before every
  unit, and the driver stops on a change. The GPU lock is held with `flock -o`, and every run is
  bounded by `timeout`.
- **bpftime:** the measurement build `bpftime-proto-70f7/build-cuda` at 9cbfc34e1, unchanged
  since K1-K7 and G1/G2. Checked 12-08 10:55: agent md5 d1e0aefca5fe815827a10c5cd3533b6a,
  server md5 c747c3f84b83d338c843edd1cffa03ba. S2 is built only after K8 and K9 are analyzed,
  reruns included (S2 changes every patched PTX, so these rungs would no longer apply).
- **K8 cells and driver:** ludi and tg as K1-K7 (`run_ok2.sh`, a copy of `../optck/run_ok.sh`;
  probe objects and dumps from `../optck`, rungs here). ludi: 10 processes per item per pass,
  lud's own timer (ms). tg: one process per item per pass, llama-bench `-r 5`, µs per token
  from the median tokens/s of samples 3-5.
- **K9 cell and driver:** fsel as G2 (`run_k9.sh`, a copy of `../gdiag/run_gd.sh`):
  `mb_faiss flat 200000 1024 16 16`, `MB_TEMP_MB=1024`, lazy loading, probe on
  `faiss::gpu::l2SelectMinK<int, float, 32, 2, 128>`. 5 processes per item per pass; the value
  is the region time in ms from FAISS's own timer (`MB-METRIC`).
- **Rungs:** `make_ok2.py` on the agent's dumps, compiled by `compile_ok2.sh` (ptxas sm_87 -O3),
  SASS compared by `forms_ok2.py`. The fsel dumps were made 12-08 10:42 (`dumpv/`, pass `dump`).

## The rungs and their SASS (checked before writing these rules)

- **K8 `one`** (index key x 256 + shard becomes key x 256: every count of a key goes to its
  shard 0; the CPU still sums every shard):
  - on `mo1531` it is 12-07's `o1531-one`, byte for byte (`cmp`), and its SASS again shows the
    warp's adds combined (VOTEU.ANY, UFLO, UPOPC: one RED per warp);
  - on `mo1531k` (key `threadIdx.x & 15`) the SM and lane reads go (S2R -2, 8 instructions
    fewer), and nothing is combined, because a warp's lanes hold 16 keys. Against `o1531k-sm`
    (12-07) only the SM term differs.
  - Registers and stack unchanged (ludi 34 registers; tg 168).
- **K9 `nolk`** (the 1532 probe function keeps its gate and returns; the stack frame, the key's
  store, the lookup call and the value's load, add and store are removed; the map stays in the
  object, so the agent creates, routes and delivers it as built):
  - the module differs from `empty`'s module only in blank lines (also on ludi);
  - the probed kernel's SASS is **identical** to `empty`'s (48 registers, no stack). So
    `o1532-nolk - empty` contains no kernel code difference;
  - as built (`mo1532`), ptxas inlines the lookup (helper 1 with its map-type dispatch) into
    the kernel: 664 instructions more, 49 registers instead of 48, a 632 B stack frame.
- **Not timed:** rec-cost's S1-form rungs (`faithful`, `warpmajor`, helper 1 without the
  dispatch) applied to fsel's dump keep a 592 B stack frame (the probe still passes the key's
  stack address), also with the key made constant. They do not model S1 on fsel.

## S2's pre-test (done before these rules)

K2 left open whether a launch after the agent's switch-off reads the new value of a `.const`
gate word. Test: `detach_k.sh` (`../../detach-switch.sh` with the measurement build):
kernel_trace with its victim launching once a second, a detach at 5 s, 5 s more; PASS if at
most 2 events follow the detach.

| run | override | events at detach, at the end | verdict |
|---|---|---|---|
| `s2pre-asbuilt` | none (PTX dumped) | 5, 6 | PASS |
| `s2pre-cgate` | the gate word in `.const` (`make_ok.py cgate`) | 6, 7 | PASS |
| `s2pre-nogate` | no gate (control) | 6, 12 | FAIL, as it must |

So the agent's write reaches the `.const` word and later launches read it, and the test
detects a gate that does not switch off. S2 goes ahead. Its own rules (tests, timed runs) are
written before its runs.

## Items

| cell | items |
|---|---|
| ludi, tg (K8) | `empty`, `empty-aa`, `mo1531`, `o1531-one`, `mo1531k`, `mo1531k-aa`, `o1531k-one` |
| fsel (K9) | `empty`, `empty-aa`, `mo1532`, `o1532-nolk` |

`mo1531k-aa` is `mo1531k` again: a loaded A/A pair (on 12-07 loaded items moved 31-103 µs per
token between tg passes, while the empty pair moved 3-6 µs).

## Passes

Pre-check `pre` (PRE=1: one process per item, tg with `-r 1`, untimed): every item runs with
rc 0, the override count right and the semantics below. Then the timed passes `l1`, `t1`, `f1`,
`l2`, `t2`, `f2` in this order. A pass that is invalid as a whole (clocks, a crash of the board)
is run again under a new label, and the reason is written here first. No CPU-heavy work runs
during the timed passes.

## Validity (per run)

- rc 0 for client and server; the metric present (lud's timer, the tg samples, `MB-METRIC`).
- As-built items have no "PTX override" line; `o` items exactly one.
- K8: the sums of 1531 and of 1531 with lane keys equal the executions (ludi 176,865,280 per
  run; tg the same pass's `mo1531` sum), `one` forms included.
- K9: `mo1532`: 1532's sum 4,456,448 (the probe's executions), failed lookups 0. `o1532-nolk`:
  1532's sum 0 with 0 nonzero words, and the map's exit summary present with at least 2
  deliveries (the map is still delivered). A run that fails these is not read.

## Reading

- Medians per item per pass (ms for ludi and fsel, µs per token for tg). ns per thread =
  difference / executions (ludi 176,865,280; tg 24,510,464 per token; fsel 4,456,448 per run).
  fsel's executions are 68 launches of 65,536 threads (4,456,448 / 65,536, the map's nonzero
  words); per launch = difference / 68.
- **Resolution** per cell and pass is the largest of: the empty A/A (`empty - empty-aa`),
  empty's pass shift, the loaded A/A (K8: `mo1531k - mo1531k-aa`), and the pass shifts of the
  two items being compared. **Beyond resolution** = the difference exceeds it in both passes,
  with the same sign.

### K8

1531's one-word layout is **proposed to the user as a step** (it changes the layout the CPU
side sums, so nothing is built without their decision) only if both hold:
- `mo1531 - o1531-one` is beyond resolution (cheaper) in both cells;
- `o1531k-one - mo1531k` is not dearer beyond resolution in either cell.

Otherwise 1531 keeps its (SM, lane) shards, and `one`'s gain is recorded as holding for a key
that is the same in every lane only.

### K9

added = `mo1532 - empty`; kernel part = `mo1532 - o1532-nolk`; host part = `o1532-nolk - empty`.

- **"Kernel side":** the kernel part is beyond resolution and at least 2/3 of added, in both
  passes. "Kernel side" means the probe's code as compiled into the kernel and what it does at
  run time (the inlined lookup and dispatch, the 49th register, the 632 B frame), not the
  lookup's instructions alone; the next check splits it.
- **"Host side":** the host part is beyond resolution and at least 2/3 of added, in both passes.
- **Otherwise:** both parts are reported with their resolution, and P14 is "split".

## Pre-check outcome (written before l1)

`ok2-pre-20261208-110015` and `k9-pre-20261208-110726`: 18 units (ludi 7, tg 7, fsel 4), all rc 0
and VALID (override counts right). 1531's sums equal the executions in every K8 run (ludi
176,865,280; tg with `-r 1` 3,161,849,856), `one` forms included (one nonzero key in the
constant-key forms, 16 in the lane-key forms). fsel: `mo1532` sum 4,456,448, 65,536 nonzero
words, 0 failed lookups; `o1532-nolk` sum 0, 0 nonzero words, and the map delivered 38 times
(as `mo1532`). Next: l1, t1, f1, l2, t2, f2.

## Not concluded here

Other kernels and keys; why `one` costs what it costs; any built form's cost (S2's own runs and
the final round measure that); which piece of the kernel part carries P14.

## Order

1. `pre` (all items of all three cells).
2. `l1`, `t1`, `f1`, `l2`, `t2`, `f2`.
3. Analysis (`analyze_ok2.py`), write-up; then S2.

## S2: how the built form is checked (written 12-08, before S2 is built)

The source change (7 files on `proto/map-model-70f7bc1f`, not built until K8 and K9 are
analyzed): the declaration beside the trampoline becomes `.visible .const .align 4 .u32
__bpftime_probes_enabled = 1;` (`nv_attach_utils.cpp`), the gate reads it with `ld.const.u32`
(`gate_probe_function`, `core.cpp`); the agent's switch-off is unchanged (`cuLibraryGetGlobal`
plus `cuMemcpyHtoD`, as for the trampoline's `.const` globals); the two tests that spell the
gate, the README and the CLAUDE.md rule follow.

1. **Build** `build-cuda` (the measurement build is then S2's commit); record both md5s here.
2. **Tests:** `bpftime_nv_attach_tests` in full (the `[load-substitution]` case now also requires
   the load to be `ld.const.u32`), and the routing and by-value tests in it.
3. **End to end:** `detach_k.sh` with the S2 build: PASS (at most 2 events after the detach). The
   control: the same with an override whose probe functions have no gate (`make_ok.py nogate`
   on that run's dump): FAIL. If the control passes, the test shows nothing and S2 is not
   accepted.
4. **The built form against the measured rung:** dump `mo1531`'s patched PTX on ludi and tg with
   the S2 build and compare it with K2's `o1531-cgate` rung (`../optck/ovrv/mo1531_*/cgate`).
   - Identical text (or identical SASS of the probed kernel and its functions): K2's numbers
     are the built form's cost, and no new timed run is made for S2 alone (the final round
     times all built steps together).
   - Otherwise: a timed check `mo1531` (9cbfc34e1 build) against `mo1531` (S2 build) on ludi
     and tg, two passes, with K2's first condition as the rule; its items and passes are
     written here before it runs.

### S2 build record (added after the build, before steps 2-4 ran)

`proto/map-model-70f7bc1f` working tree with the 7 files changed (committed afterwards as
c4982a786, the same content), built 12-08 12:49 in `build-cuda`: agent md5
011ee02ab8b88f23613a838703102026, server md5 52e2a7d6825095b3bd949b02d27075fe (the server
changed too: the runtime was rebuilt for the header's comment). A full `cmake --build` stops in
two benchmark diagnostics (`per_cpu_hash_path_layers.cpp`, `per_cpu_hash_delete_layers.cpp`: an
ambiguous `per_cpu_hash_map_impl` constructor), files S2 does not touch; the agent, the server,
the passes and `bpftime_nv_attach_tests` were built as targets. The 9cbfc34e1 libraries are kept
in the session scratchpad only.
