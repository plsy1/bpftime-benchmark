# Checks K8 and K9, and S2 (2026-12-08)

On 12-08 the user accepted three recommendations ("都按推荐做"):
- build S2, the probe switch word in constant memory;
- add a check for `o1531-one` under lane keys (**K8**);
- run P14's next check (**K9**).

Plan: `gpu/opt-plan-20261207/PLAN.md`. Checks K1-K7: `gpu/opt-checks-20261207`. Diagnoses G1 and
G2: `gpu/gdiag-20261207`.

K8 and K9 are PTX overrides of a probe's patched PTX, run on the measurement build
`bpftime-proto-70f7/build-cuda` at 9cbfc34e1. Its agent md5 is d1e0aefc... and its server md5
c747c3f8..., unchanged since K1-K7.

- **Rules:** `RULES-ok2.md` was written before any timed run and is kept unchanged here, apart
  from three sections it marks as added later:
  - the pre-check outcome, added before l1;
  - S2's checks, added before S2 was built;
  - S2's build record, added after the build and before S2's checks ran.
- **Scripts** (`scripts/`):
  - `make_ok2.py`: the rungs;
  - `compile_ok2.sh` and `forms_ok2.py`: ptxas and the SASS comparison;
  - `run_ok2.sh` (ludi and tg), `run_k9.sh` (fsel) and `passes_ok2.sh`: the drivers;
  - `analyze_ok2.py`: the analysis, written to `analysis-k8-ludi.txt`, `analysis-k8-tg.txt` and
    `analysis-k9.txt`;
  - `detach_k.sh`: the end-to-end switch-off test.
- **Logs:** `out/` holds the fsel dump run (`k9-dump-*`), the pre-check (`ok2-pre-*`, `k9-pre-*`)
  and the timed passes (`ok2-l1`, `ok2-t1`, `k9-f1`, `ok2-l2`, `ok2-t2`, `k9-f2`). Each run's
  link points into `runs/`, which holds the client and server logs, without the map dumps.
- **Dumps:** `dumpv/` holds the fsel dumps (gzipped) and kernel_trace's dump for S2's pre-test.
  The ludi and tg dumps are 12-07's (`../opt-checks-20261207/dumpv`, and the larger ones in the
  harness).

**Terms.**
- **ludi**, **tg**: as in K1-K7.
  - ludi: Rodinia `lud -s 2048`, probe on `lud_internal`, lud's own timer.
  - tg: llama-bench 128-token generation, probe on `mul_mat_vec_q`, µs per token.
- **fsel**: FAISS flat search (200,000 vectors, 1,024 queries), probe on
  `l2SelectMinK<int, float, 32, 2, 128>`, the region time from FAISS's own timer. The kernel runs
  68 launches of 65,536 threads per run (4,456,448 executions of the probe).
- **ns per thread**: a difference divided by the executions. It is an average over the GPU's
  parallel threads, not one thread's latency.
- **Resolution** per cell and pass: the largest of the empty A/A pair, empty's pass shift, the
  loaded A/A pair (K8: `mo1531k` against `mo1531k-aa`), and the two compared items' pass
  shifts.
- **Beyond resolution**: larger than the resolution in both passes, with the same sign.

The map names are 求和数组(1531) and 每线程数组(1532).

## Validity

- **Pre-check:** 18 units, all valid.
- **Timed runs:** ludi 2 x 70, tg 2 x 7 and fsel 2 x 20, 194 runs in all, all read.
- **Semantics:**
  - every 1531 sum equals the executions;
  - every `mo1532` run sums to 4,456,448 with no failed lookup;
  - every `o1532-nolk` run sums to 0, and its map was still delivered 38 times, as `mo1532`'s.
- **Clocks:** all 388 checks before and after units read cpu5 1,728,000 kHz, GPU 1,020 MHz and
  EMC 3,199 MHz.

## K8: one word for all threads, with a key that differs between lanes

`one` sends every count of a key to one word (shard 0 of that key). The CPU still sums every
shard.
- With the constant key, ptxas combines a warp's adds into one RED, as on 12-06.
- With the lane key (`threadIdx.x & 15`), nothing is combined, because a warp's lanes hold 16
  keys. The SASS loses only the SM and lane reads (8 instructions).

| item | ludi ms, pass 1 / 2 | tg µs per token, pass 1 / 2 |
|---|---:|---:|
| `empty` | 52.971 / 52.889 | 14999.5 / 15013.5 |
| `empty-aa` | 52.919 / 52.918 | 15106.6 / 15061.6 |
| `mo1531` | 60.618 / 60.514 | 15884.1 / 15769.8 |
| `o1531-one` | 54.944 / 54.944 | 15644.3 / 15640.7 |
| `mo1531k` | 102.957 / 102.902 | 17442.1 / 17395.1 |
| `mo1531k-aa` | 102.928 / 103.040 | 17452.4 / 17402.9 |
| `o1531k-one` | 104.095 / 104.150 | 17671.8 / 17600.5 |

| difference | ludi | tg | resolution ludi / tg (pass 1, pass 2) |
|---|---|---|---|
| K8a `mo1531 - o1531-one` (constant key) | +5.675 / +5.571 ms, 0.032 ns; 73-74% of 1531 | +239.8 / +129.1 µs, 0.005-0.010 ns; 17-27% | 0.104, 0.138 ms / 114.3, 114.3 µs |
| K8b `o1531k-one - mo1531k` (lane key) | **+1.138 / +1.248 ms**, 0.006-0.007 ns | **+229.8 / +205.4 µs**, 0.008-0.009 ns | 0.082, 0.138 ms / 107.1, 71.4 µs |

**Verdict:** the one-word layout is **not proposed**. K8a passes in both cells, but K8b is
dearer beyond resolution in both. 1531 keeps its (SM, lane) shards.

The constant-key gain of `one` (lud 73-74%, tg 17-27% of 1531) holds only for a key that is
the same in every lane of a warp. With lane keys, `one` costs about what one word per SM cost
on 12-07 (`o1531k-sm - mo1531k`: lud +1.09 / +1.23 ms, tg +232 / +243 µs).

**Resolution on tg is coarse this time.** The empty pair differed by 107 µs per token in pass 1
(on 12-07 it differed by 3-6 µs), and `mo1531` moved 114 µs between passes. The tg verdicts
still hold, because each tg difference above exceeds the resolution of its pass.

## K9: where 1532's cost on fsel is

| item | pass 1 ms | pass 2 ms |
|---|---:|---:|
| `empty` | 985.374 | 985.564 |
| `empty-aa` | 985.659 | 985.249 |
| `mo1532` | 1019.716 | 1019.956 |
| `o1532-nolk` | 986.130 | 985.379 |

Resolution:
- for added, 0.29 / 0.32 ms (the empty A/A);
- for the two rows with `o1532-nolk`, 0.75 ms in both passes (that item's pass shift).

| part | pass 1 / pass 2 | per probe execution | per launch | share of added |
|---|---|---|---|---|
| added (`mo1532 - empty`) | +34.34 / +34.39 ms | 7.71-7.72 ns | 505-506 µs | |
| kernel (`mo1532 - o1532-nolk`) | +33.59 / +34.58 ms, beyond resolution | 7.54-7.76 ns | 494-509 µs | 98% / 101% |
| host (`o1532-nolk - empty`) | +0.76 / -0.19 ms, within resolution | | | 2% / -1% |

**Outcome: "kernel side".** 每线程数组(1532)'s 3.4% on fsel is the probe's code as compiled into
the kernel. Everything the agent does for the map on the host is within resolution: creating
it, its delivery set-up, and the same 38 deliveries. This also covers what G2 left unsettled.

**What "kernel side" contains, from ptxas and the SASS** (static; not timed apart):
- (12-09 correction, K10 in `gpu/opt-checks3-20261208`: helper 1 is not inlined; it is a
  subroutine of the kernel's code called once from the probe function. Read "inlines" below as
  "compiles into the same kernel".)
- As built, ptxas inlines the lookup (helper 1, with its map-type dispatch) into
  `l2SelectMinK`. That adds 664 instructions, raises the kernel from 48 to 49 registers, and
  adds a 632 B stack frame.
- `o1532-nolk`'s kernel is identical to `empty`'s in SASS.
- The probe runs once per thread, at the kernel's exit. Yet each launch takes about 0.5 ms
  longer, so the cost is in how the whole kernel runs, not in the exit's few instructions.
- **One candidate, from ptxas's numbers only (not measured), and at most part of the cost:**
  - sm_87 allocates registers per warp in units of 256, so a thread with 49 registers holds 56;
  - with the kernel's 128-thread blocks and 65,536 registers per SM, that allows 9 resident
    blocks per SM instead of 10;
  - but the kernel takes about 12% of the region (`mbench-20261203`), about 1.7 ms per launch,
    so +0.5 ms is about +30%. Losing one of ten resident blocks is unlikely to cost that much
    alone.
- **The check that would separate it** (not run; it needs the user's go-ahead):
  - rec-cost's `faithful` rung (helper 1 without the dispatch, today's index) compiles on fsel
    to 48 registers and keeps a 592 B frame;
  - `mo1532 - faithful` would time the dispatch with its 49th register;
  - `faithful - o1532-nolk` would time the frame and the lookup's own work.

## S2's pre-test

This ran before the rules were written; its outcome is in `RULES-ok2.md`. `detach_k.sh` runs
kernel_trace with a victim that launches once a second, detaches at 5 s and runs 5 s more. It
PASSes if at most 2 events follow the detach.

| run | override | events at the detach, at the end | verdict |
|---|---|---|---|
| `s2pre-asbuilt` | none | 5, 6 | PASS |
| `s2pre-cgate` | the gate word in `.const` | 6, 7 | PASS |
| `s2pre-nogate` | no gate (control) | 6, 12 | FAIL, as it must |

## S2 built

The commit is bpftime `proto/map-model-70f7bc1f` c4982a786, "nv_attach: probe switch word in
constant memory (plan step S2)".

**What changed:**
- the declaration beside the trampoline becomes `.visible .const .align 4 .u32
  __bpftime_probes_enabled = 1;`;
- every probe function's gate reads the word with `ld.const.u32`;
- the agent's switch-off is unchanged: `cuLibraryGetGlobal` and then `cuMemcpyHtoD`, the same
  path as for the trampoline's `.const` globals;
- the tests that spell the gate, the component README and the CLAUDE.md rule follow.

**Build.** `build-cuda` is now S2's build. Its agent md5 is 011ee02a... and its server md5
52e2a7d6.... The build is deterministic: the same md5s after rebuilding from the restored
source.

A full `cmake --build` stops in two benchmark diagnostics that S2 does not touch
(`per_cpu_hash_path_layers.cpp` and `per_cpu_hash_delete_layers.cpp`: an ambiguous
`per_cpu_hash_map_impl` constructor; log in `out/s2-build-full.log`). The agent, the server, the
passes and the tests were built as targets.

The checks, as `RULES-ok2.md` set them before the build:

| step | outcome |
|---|---|
| 2. `bpftime_nv_attach_tests` (`out/s2-nv-attach-tests.log`) | 99 of 100 test cases pass. `[load-substitution]` passes, including the new requirement that the gate's load is `ld.const.u32`, and so do the by-value tests. The one failure, `[ptx-failure]` ("A PTX compile error reaches the caller instead of ending the process": no exception is thrown for a PTX with an invalid instruction), fails the same way with S2's two source files reverted and the tests rebuilt, so it predates S2. It is not looked into here. |
| 3. end to end, `detach_k.sh` with the S2 build | `s2b-built`: 5 events at the detach, 6 at the end: PASS. Control `s2b-nogate` (the same module with its gate removed, `scripts/make_nogate_s2.py`): 6, then 12: FAIL, as it must. |
| 4. the built form against the measured rung | The S2 build's patched PTX of `mo1531` is **byte for byte** K2's `o1531-cgate` rung, on ludi and on tg (`dumpv-s2/`, `out/ok2-s2dump`). |
| 5. exact counts (the plan's section 4 asks this of every built step; not among the rules' four steps, added after them) | One untimed run of every as-built map probe on ludi and tg with the S2 build (`out/ok2-s2cnt-*`, 16 runs, all rc 0). The sums of 1531, 1531 with lane keys, 1532 and 1533 equal the executions (ludi 176,865,280; tg 3,161,849,856), with no failed lookup. 1530l's check sum is 0. For 1534, ATTEMPTS equal the executions, both identities hold, and FAULTS and UNACCOUNTED_MAX are 0. |

By step 4, K2's numbers are the built form's cost, and no timed run was made for S2 alone:
- tg: the gate cost 232-237 µs per token, and the `.const` word removes 136-165 µs of it
  (0.006-0.007 ns per thread);
- lud: 0.2-0.4 ms of 60.6 ms, near that cell's resolution.

The final round of the plan times all built steps together.

## Not concluded here

From the rules:
- other kernels and keys;
- why `one` costs what it costs;
- which piece of the kernel part carries P14;
- any built form's cost beyond what S2's checks below say.
