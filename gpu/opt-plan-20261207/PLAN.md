# One optimization plan for the five maps and the probe framework (2026-12-07)

User 12-07 ("开始做统一的优化方案吧"). Every problem found in the measurement rounds since 12-01,
each with its data, one candidate fix, the check that decides it, and the order to build. Nothing
here is built or timed yet: the plan is for the user to accept or change first.

Sources (all on `benchmark-results/jetson`):
- `gpu/ovr-20261206` (where each map's cost goes, PTX-override ladders on lud and tg, with addendum 1);
- `gpu/rec-cost-20261201` (each map against its empty probe; 1532's parts; 1534's kept path; the reader);
- `gpu/rec-e2e-20261203` (record stream end to end, five maps on tg and pp);
- `gpu/mbench-20261203` (the five maps on Rodinia, FAISS, CUTLASS);
- `gpu/hash-build-20261127` (1533 stage one, S8) and `gpu/hash-round1-20261126` (C2).

Names: thread-local map (1530), sum array (1531), per-thread array (1532), device hash map (1533),
record stream (1534). Cells: **lud** = Rodinia `lud_internal` (176,865,280 thread executions per
run), **tg** = llama.cpp `mul_mat_vec_q` in 128-token generation (24,510,464 per token), **pp** =
RoPE-K in 512-token prefill. ns per thread = added time / thread executions (an average over
parallel threads, not one thread's latency). Every figure is the two passes of its round.

## 1. What a map costs today (minimal probe, every thread, against the empty probe)

| map | lud | tg | pp |
|---|---|---|---|
| 1530 | 6.70-6.79 ms, 0.038 ns; 11.2-11.3% | 425-444 µs/token, 0.017-0.018 ns; 2.1-2.8% | 0.5-1.3% |
| 1531 | 7.47-7.83 ms, 0.042-0.044 ns; 12.3-12.9% | 736-760 µs, 0.030-0.031 ns; 4.3-5.0% | within resolution |
| 1532 | 28.03-28.06 ms, 0.159 ns; 34.6% | 0.200-0.204 ns; 24.6-24.9% | 1.9-2.1 ns; 9.7-10.6% |
| 1533 | 10.46-10.50 ms, 0.059 ns; 16.5% | 1445-1455 µs, 0.059 ns; 8.8-9.6% | within resolution |
| 1534, nearly all refused | 12.75-12.79 ms, 0.072 ns; 19.4% | 1716-1733 µs, 0.070-0.071 ns; 10.3-10.5% | 1.3-2.0% with a consumer |

The framework itself (empty exit probe against no agent): tg 1.8-2.4%, lud and pp within
resolution. Where threads do much work (hotspot, the IVF scan, CUTLASS GEMM and convolution) every
map costs under 1% (`mbench-20261203`); the plan aims at short threads (lud, tg) and at pp's 1532.

## 2. The problems

Each row: the measured piece (absolute first, share of that map last), the rung that measured it.
"Bound" is the most a fix can gain, from the rung named; pieces do not add, so bounds are never
summed.

| # | problem | measured | source |
|---|---|---|---|
| P1 | **The gate**: every probe function first loads `__bpftime_probes_enabled` (a plain cached global load) and returns if 0. It is in every map's cost (ptxas deletes it from the empty probe). | lud 0.49-0.78 ms, 0.003-0.004 ns; 4-10% of each map. tg 201-321 µs/token, 0.008-0.013 ns; 71-72% of 1530, 27-33% of 1531 | ovr `mo1531 - o1531-nogate`, `mo1530 - o1530-nogate` |
| P2 | **1530 keeps the thread's value in local memory**: an 8-byte `.local` variable in the kernel, stored at kernel start and after the entry probe. With the exit probe not reading it, both stores are dead, yet ptxas keeps them. | lud 6.00-6.07 ms, 0.034 ns; 90%. tg 123 µs, 0.005 ns; 28-29% | ovr `o1530-nogate - empty2`; `o1530-notv` compiles to the empty pair. **S3 (12-09):** the word is a register; with a dead value 1530 now costs within resolution of the empty pair on lud and tg (tg by the two-pass rule; pass 1 alone beyond); with a live value lud 0.30-0.33 ms and tg 433-461 µs per token remain (`gpu/s3-build-20261209`) |
| P3 | **Per-lane shard atomics**: 1531's add, 1533's row add and 1534's drop counter each go to an (SM, lane) shard, so one warp instruction carries 32 addresses and ptxas cannot combine them. | 1531: the atomic over a plain store, lud 3.73-4.09 ms (50-52%), tg 64 / 3 µs (within resolution in pass 2 only). Bound from a single counter for all threads (a different layout): lud -74%, tg -20% of 1531. 1534's drop counter: lud 6.77-6.84 ms (53%), tg 264-335 µs (15-20%) | ovr `mo1531 - o1531-ldst`, `o1531-one`, `mo1534-absent - o1534-nored` |
| P4 | **1533's directory word**: a strong `.gpu` load (`LDG.E.64.STRONG.GPU`) and its tests on every hit. The hash itself is cheap. | lud 3.87-3.94 ms, 0.022 ns; 37%. tg 694-706 µs, 0.028-0.029 ns; 45-47%. Hash 1-13% | ovr addendum 1 `o1533-dirfix`. **S5 (12-10):** a constant key live at patch time reads its header from a `.const` word instead (lud -2.7 to -2.8 ms, tg -509 to -525 µs per token); other keys keep the directory load |
| P5 | **1534's refusal path**: every refused attempt calls `__bpftime_recstream_emit` (not inlined), loads the state word (strong), tests it, counts on its shard. At every thread on tg 99.3-99.6% of attempts are refused. **S6 (12-10):** the refusal is inline before the call and its count warp-combined on the SM group's word; 1534's cost without a consumer fell from 12.4-12.6 to 6.4-6.6 ms on lud and from 1,484-1,581 to 1,319-1,324 µs per token on tg (`gpu/s6-build-20261210`) | call lud 0.32-0.46 ms (3-4%); state word + tests lud 3.83-3.86 ms (30%), tg 836-912 µs (49-53%); counter as P3 | ovr 1534 ladder |
| P6 | **1534's kept path**: two orderings (acquire-release reservation, release commit) are half of a kept record's cost. | kept every thread tg 0.335 ns, 34%; the orderings 0.18 ns, 18-19 points. Lane 0: 7.6-7.7 ns, divergent call 3.8-3.9% | rec-cost sections 2-3 |
| P7 | **1532 is not inlined**: a lookup is a call of the trampoline's helper 1 with its map-type dispatch, `getGlobalThreadId()` and two bounds checks. | tg: dispatch 0.045 ns (5.4-5.6 points), call 0.015-0.021 ns (2.4-3.3 points); lud: call + key + gate 5%, dispatch 7% | rec-cost 5b; ovr 1532 ladder |
| P8 | **1532 scatters a warp** when blocks are not x-major (RoPE-K's 1 x 256 blocks put a warp's lanes 2,048-16,384 slots apart). | pp 1.76-1.77 ns, 9.0 points of 9.7-9.9%; lud 2% | rec-cost 5b `warpmajor`; ovr |
| P9 | **1532's footprint**: one slot per thread of the grid. Structural (the map's definition); 1530 is the model's answer for per-thread state. | lud 52-53%; tg 9.4-9.5 points | out of scope |
| P10 | **The framework on tg**: the empty exit probe costs 1.8-2.4% against no agent (entry and exit 2.8-3.2%). Not split: the probe call, or the agent's JIT build of the module against the shipped SASS. | tg only | rec-cost section 1; rec-e2e |
| P11 | **1534 delivers nothing mid-run** in applications that queue kernels back to back (hotspot, lud, CUTLASS: one buffer of 32,768 records per run, 6-10 passes). G1: a pass's launch call is held (CUTLASS 3.5 s, ending with the start-up module load; hotspot 1.6 s while the kernels are queued), and the guard (4 x work, the held call included) puts the next pass 6.5-14 s later, past the run's end; priority is not involved. Where inside the call (bpftime's launch replacement calls `cuFuncGetName`, then the driver's launch) is not measured. On CUTLASS the guard alone explains the silence; on hotspot the hold covers 1.63 of the 1.73 s region. 1531 meets the same held launches but has no guard. | | gdiag G1  **S10 (12-10):** CUTLASS delivers mid-run (5.67-5.82 million records per run): the agent's launches no longer wait in bpftime's launch hook (`gpu/s10-agent-launch-20261210`); hotspot (libcuda's lock, held by the application's copy) and lud (region shorter than the cadence) unchanged |
| P12 | **1534's delivery rate**: one buffer (32,768) per pass, passes at least 4 x the last pass's CPU work apart: about 1.4 million records a second. Delivery adds 1.4-1.6 points on tg. | | rec-e2e  **S8 D2 (12-10):** on tg the guard set the next pass in 3 of 691 passes; the 5 ms period binds (one buffer per 5.6 ms during generation, about 5.8 million records a second); the statement above about the guard does not hold |
| P13 | **1533's delivery reads the whole directory**: cost follows max_entries, not live keys. | 0.3-0.5 ms at 260-1,024 entries, 7.2-7.8 ms at 262,144 | hash S8  **S7 (12-10):** a delivery with no new key since a clean full one reads only the known rows: 0.49-0.50 ms at 262,144 entries (`gpu/s7-build-20261210`) |
| P14 | **1532 on FAISS k-selection**: 7.7-7.9 ns per probe call (lud: 0.16); in `l2SelectMinK`'s 34 long launches (about 9.3 ms each) +1.18 ms, +12.7%, and not slower in its 34 short ones (-7%) (K11, nsys). G2: not the deliveries (35 of the 38 ran during the 70 s start-up). K9: **kernel side**, 98-101% of the cost (the probe with the lookup removed, the map kept and delivered 38 times as before, costs within resolution of the empty probe). K10: **the dispatch part carries it** (everything `faithful` removes from helper 1: the type switch, the null-base check, the warning path with five `vprintf` sites, and with them the 49th register), 100% / 98% (`mo1532 - faithful`, beyond resolution); the 592 B frame with the call (`faithful - inl`) and the lookup's own work (`inl - nolk`) are within resolution, and an inline lookup with a constant key (`inl`, S1's shape) costs within resolution of the empty probe. Helper 1 is not inlined: in SASS it is a subroutine called once from the probe function (K9's "inlined" meant compiled into the same kernel). The probe runs once per thread at exit, so the cost acts through how the whole kernel runs. K11: **the cost follows the blocks an SM holds** (pattern (a)/(b) by its rule; residency supported over the as-built body, "consistent with" since achieved occupancy of patched kernels cannot be measured): the rung without the host-call path (50 registers, 9 blocks) keeps it, the rungs without the `vprintf` sites (47, 10) or without both (48, 10) lose it, and the as-built probe compiled with `.maxnreg 48` (33 registers, 12 blocks; dispatch chain, `vprintf` sites and host path all kept) loses it and runs 30-38 ms per run below `faithful`. The host-call path, the dispatch chain and "a body compiled differently" are ruled out; the `vprintf` sites are not the main carrier (the 12-block rung keeps them), a part up to that rung's shortfall against its prediction (about 9 ms of 40) not excluded. In nsys the long launches of the 9-block items are 1.127-1.133 of `faithful` (predicted 1.111-1.143). Open: why the 12-block rung gains less than predicted (0.885, not 0.833-0.857) and why short launches move the other way. **S1 (12-09, `gpu/s1-build-20261209`):** `l2SelectMinK` at 48 registers, 10 blocks per SM; 1532's cost on fsel from 34.1-34.5 ms to 0.43-0.58 ms per run (3.47-3.51% to 0.04-0.06% of the empty probe). By S1's rule P14 is not removed: the remainder is beyond the 0.146 ms resolution, and what it is was not measured | fsel 3.3-3.4% (after S1: 0.04-0.06%) | gdiag G2; opt-checks2 K9; opt-checks3 K10; opt-checks4 K11 |
| P15 | **Patched modules keep the trampoline's `.version 8.1`**: a module whose PTX needs a newer version (CUTLASS, 9.2) is refused by ptxas and every kernel in it runs unprobed. | CUTLASS: all kernels | mbench section 5 |
| P16 | **Start-up with eager loading**: each of 2,992 fatbins (FAISS + cuBLAS) is written out and given to cuobjdump. | 127 s against 3.7 s per start; memory 0.57-0.71 GB free against 2.44 GB; FAISS ran out of memory | mbench section 5 |
| P17 | **Start-up with lazy loading**: the whole patched 5.4 MB module is JIT-compiled for one probed kernel, at every start. | 68 s of 72 s per FAISS start | mbench section 5 |

Still unmeasured, and needed before the matching fix: 1530 with the value read at exit (P2), every
shard question with a key that differs between lanes (P3). 1534's state-word load apart from its
tests is not split and no step needs it (K6 times the inlined refusal as a whole).

## 3. Checks before building (PTX overrides only, no bpftime change)

Same method as `ovr-20261206`: dumps of the as-built PTX, one rung per question, every rung
compiled with ptxas (sm_87, -O3) and checked in SASS against its neighbour, timed through
`BPFTIME_CUDA_PTX_OVERRIDE_DIR`; lud 10 processes per item per pass, tg one process per item per
pass, two passes, units shuffled; rules written before the runs. **Beyond resolution** = larger
than the cell's A/A and pass shift in both passes, same sign (tg's A/A reached 62-85 µs per token
on 12-07).

| check | rung(s) | cells | built only if |
|---|---|---|---|
| K1 (P2) | a 1530 probe whose exit reads the value, as built, and the same with the carry in a `.reg` instead of the `.local` variable | lud, tg | the `.reg` form is cheaper beyond resolution on lud or tg and dearer on neither |
| K2 (P1) | the switch word in constant memory (`.const`, read with `ld.const`), against `nogate` and as built; SASS must show a constant-bank read; pre-check that the agent's global write (`cuLibraryGetGlobal`) reaches a `.const` symbol | lud, tg | the constant form is beyond resolution cheaper than as built and within resolution of `nogate` in at least one cell |
| K3 (P3) | 1531 with one word per SM (`smid & 7`, no lane: the address uniform in a warp), against as built and `one`; a second probe whose key differs between lanes (key = `laneid & 15`, 16 keys), both layouts | lud, tg | cheaper beyond resolution with the constant key in both cells, and not dearer beyond resolution with the lane key in either |
| K4 (P4) | 1533 with the row of a constant key taken from a constant-memory word (no directory load when the word is set), against as built | lud, tg | cheaper beyond resolution in both cells |
| K5 (P4, P5) | measurement forms only: 1533's directory load and 1534's state-word load as plain (weak) loads | lud, tg | memory-model work on either load is opened only if its weak form is cheaper beyond resolution in both cells (the gate, already a weak load, still costs 0.008-0.013 ns on tg) |
| K6 (P5) | 1534's refusal inlined in the probe (state word, tests, count; the call only for a reservation), with the counter (a) as built, (b) one word per SM | lud, tg | (a) cheaper beyond resolution in either cell; (b) as K3 |
| K7 (P10) | the empty-probe module with the probe call and its functions removed (only the agent's JIT build), against no agent and `empty` | tg | report only: says whether P10 is the call or the build |

Diagnosis, not a check (no fix proposed until it is settled): **G1** (P11) the agent's pass log
and launch times on hotspot and CUTLASS with a consumer, next to 1531's snapshots; **G2** (P14)
1532 on fsel with deliveries counted and timed (snapshot launch, copy), and once with deliveries
held off.

Cost of the checks: about 20 items per cell with the neighbours and the A/A pair. At 12-06's rate
(11 s per lud run, about 1 min per tg item) that is about 35-40 min per lud pass and 20 min per tg
pass, two passes each: about two hours of timed runs, plus compiling and the G1/G2 runs.

## 4. What to build, in order

Every step on `proto/map-model-70f7bc1f` (worktree `bpftime-proto-70f7`), as its own commit,
with its tests, mutation checks for anything that orders memory, and the exact-count checks of
12-03 (1531-1533 sums = thread executions; 1534: every attempt in exactly one status-word term).

| step | change | files (main ones) | needs | bound [source] | effort |
|---|---|---|---|---|---|
| S1 | **built 12-09 (bpftime efbc0cad3; `gpu/s1-build-20261209`)**: 1532 lookup inlined by the routing pass for a constant fd (no dispatch, no call), index warp-adjacent (block linear number x block size + thread linear number; the same as today for one-dimensional launches). The inlined and the called path must give a thread the same slot | `nv_thread_local_routing.cpp`; `trampoline/default_trampoline.cu` (`getGlobalThreadId`, `array_map_offset`; 1527's ring uses the same index and keeps it) and `trampoline_ptx.h` regenerated; routing tests | decision 2 (slot numbering seen by tools); rungs exist, counts were exact | tg about 8-9 points of 24.8; pp about 9 of 9.7-9.9 [measured rungs `faithful`, `warpmajor`]; fsel about all of P14 (3.4-3.6% in K10; the dispatch part carries it, `inl` is within resolution of the empty probe) [K10 rungs]. **Measured as built (12-09):** tg 7.55 / 7.82 points of the empty probe (drop 24.4-24.5% to 16.4-16.7%; at or just under the bound's low edge); pp 9.07 / 9.15 points (9.8-9.9% to 0.66-0.84%); fsel 33.7-34.1 ms per run, 3.42 / 3.46% (P14 34.1-34.5 ms to 0.43-0.58 ms, a remainder beyond resolution) | high |
| S2 | **built 12-08 (bpftime c4982a786)**: the gate's switch word in constant memory | `nv_attach_utils.cpp` (declaration), `pass/ptxpass_core/src/core.cpp` (`gate_probe_function`), `nv_attach_impl.cpp` (`turn_off_substituted_probes`), `test/test_load_substitution.cpp`, `test/test_thread_local_byvalue.cpp`; end to end `detach-switch.sh` | K2 (passed on lud only; tg: the `.const` word still costs 72-96 µs per token over `nogate`) | tg 0.006-0.007 ns per thread (58-70% of the gate), lud 0.001-0.002 ns [K2 `cgate`] | high |
| S3 | **built 12-09 (bpftime 6fb19426b; `gpu/s3-build-20261209`)**: 1530's carry in registers (the kernel's word a `.reg`; K1's `reg` rung byte for byte up to the register's name) | `nv_thread_local_routing.cpp`, `test/test_thread_local_byvalue.cpp` | K1 (passed) | a value the exit uses: lud 3.9 ms (66-67% of the probe), tg 174-189 µs per token (19-20%) [K1 `reg`]; lud up to 90% of 1530 with a dead value. **Measured as built (12-09, against S1):** live value lud 4.14-4.20 ms (91-92% of the probe's cost), tg 237 µs per token (32-35%), both above the bound; dead value lud 5.51-5.61 ms (98.5-99.4%) and tg 288-365 µs (93.5-104%), the rest within resolution of the empty probe (tg by the two-pass rule; pass 1 alone beyond) | high |
| S4 | not built: K3 failed (one word per SM gave no gain for 1531 on tg and cost more with lane keys in both cells). 1531's shards and 1533's rows keep today's layout; 1534's counter rows become one word per SM inside S6 (K6). `o1531-one` (one word for all threads) gains with a constant key (lud 73-74%, tg 17-27%) but K8 found it dearer with lane keys in both cells (lud +1.14 / +1.25 ms, tg +205 / +230 µs per token), so it is not proposed either | - | K3, K8 (failed) | - | - |
| S5 | **built in part 12-10 (bpftime 0d1ee3987; `gpu/s5-build-20261210`): words for keys live at patch time only; binding at a delivery not built (a word read on every miss regressed lud and tg, 81d059278 rejected by its rule)**. 1533: rows of constant keys bound by the agent in constant memory (a key's slot is permanent once live, so a set word stays true; an unset word takes today's path). Open: the agent writes the word while kernels may run; what a running kernel may read then is the xhigh part. The word is set at the copy (keys prefilled from the CPU) or at a delivery; applications with no syncs in the run (lud, hotspot, CUTLASS, P11) gain only for prefilled keys | routing pass (hash path), `nv_gpu_device_hash_map.cpp` (copy and delivery write the words), devhash tests | K4 (passed) | lud 2.8-2.9 ms (27-28% of 1533), tg 452-551 µs per token (33-37%), for keys whose word is set [K4 `crow`, a word always set]. **Measured as built (12-10, against S6):** prefilled key lud 2.74-2.82 ms (28%), tg 509-525 µs per token (38-39%; 604-614 as a difference of costs); a missing key unchanged (its PTX is S6's) | xhigh |
| S6 | **built 12-10 (bpftime 9fea623f1; `gpu/s6-build-20261210`)**: 1534's refusal inlined in the probe, the emit call only for a reservation; the FULL and CLOSED counters one word per SM (K6); the inline and called paths must agree on the counter address | routing pass (helper 25 path), `recstream/recstream.cu` (`count_row`), `recstream_ptx.h` regenerated, `gpu_recstream_layout.h`, the CPU-side sums of the counter rows, `test_recstream_routing.cpp`, recstream GPU tests | K6 (passed: inlining on tg, the per-SM counter in both cells) | lud 5.2 ms (41% of 1534 without a consumer, nearly all from the per-SM counter), tg 297-344 µs per token (17-20%) [K6 `inlsm`]; the lane-0 divergent call 3.8-3.9% of tg [rec-cost]. **Measured as built (12-10, against S3; counters on the SM group's first slot, not K6's `smid & 7`):** lud 5.98-6.09 ms (48%, above the bound), tg 272-297 µs per token (18-19%, at or just under it); the kept-path cell (lane 0 with a consumer, pp) within resolution by the rule, its empty probe 0.6-0.7% faster on S6 with identical PTX (unexplained) | xhigh |
| S7 | **built 12-10 (bpftime 15199111a; `gpu/s7-build-20261210`)**: 1533's delivery skips the directory when no key arrived: rows are dense (a claim's row is the reservation count before its add), so with the count unchanged since a full read that saw no slot between claim and publish, a delivery sums only the known keys' rows; otherwise it reads the directory as today. No change on the GPU's claim path | `nv_gpu_model_maps.cpp` (snapshot kernel), `nv_gpu_device_hash_map.cpp`, devhash delivery tests with a claim held between its steps | nothing | 7.2-7.8 ms per delivery at 262,144 entries, for deliveries with no new key [S8]. **Measured as built (12-10, against S5's variant):** 7.09 ms to 0.49-0.50 ms per delivery; tg 409-534 µs per token (30-36% of the large map's cost, 52-68 ms per tg128 run); a 64-entry map within resolution (its deliveries 0.23-0.25 to 0.47-0.50 ms) | xhigh |
| S9 | **closed 12-10 by argument, not built (`gpu/s9-weak-loads-20261210`): a weak load racing the strong writes has no single-copy atomicity in the PTX model (8.10.3); a torn 1533 header can name another key's live slot, a torn 1534 word a count never held**. weak loads: whether 1533's directory word and 1534's state word may be read by plain (weak) loads, a memory-model argument against 1533's claim CAS and 1534's close and reserve, with mutation checks; opened by K5. After S5 and S6, which change the same loads (S5 skips the directory load for bound keys; S6 moves the state-word load into the probe) | routing pass (hash and helper 25 paths), `devhash/devhash.cu`, `recstream/recstream.cu` | K5 (passed for both loads), S5, S6 | each alone: 1533 lud 20-21%, tg 16-22%; 1534 lud 10-13%, tg 20-22% [K5 `weak`]; not measured together with S5's or S6's forms | xhigh |
| S8 | **built 12-10, not kept by its rule (bpftime 242f4264c, reverted by 21e5b4823 on 12-10; `gpu/s8-pass-sched-20261210`): the guard counts the drain thread's CPU time; csg delivers 5.6-5.9 million records per run (S7 32,768), but hot's region +0.64 / +0.18 ms beyond its A/A resolution in both passes (statement 4). D1: csg's call waited for bpftime's `load_substitution_mutex` (the application's fatbin patch and compile), hot's for libcuda's lock held by the application's `cudaMemcpy` through the region (not reachable by scheduling)**. 1534's pass scheduling (P11, from G1): the guard must not count a held launch call as work (CUTLASS); where the launch call is held must be found first (a stack of the drain thread during the hold) before the hold itself can be avoided (hotspot); then the rate (P12). 1532's delivery dropped from S8 (G2) | `nv_gpu_record_stream_agent.cpp` | G1 (done); where inside the launch call; design of the change | hotspot, lud, CUTLASS: mid-run delivery at all (today one buffer per run) | xhigh |
| S10 | **built 12-10, kept (bpftime 92d68ce8c; `gpu/s10-agent-launch-20261210`)**: the agent's own launches skip the `cuLaunchKernel` hook (S8's finding A): `probed_launch_activity::agent_launch` launches inside a per-thread `agent_launch_scope`, and the hook hands such a launch to the original before its probed-code check, which waits for `load_substitution_mutex` at a kernel's first launch. Every launch in `runtime/src/bpf_map/gpu` uses it. **Measured as built (against S7):** CUTLASS delivers 5.67-5.82 million records per run in 196-201 deliveries (S7 32,768 in 6), +2.59-2.66 ms (0.25%, the deliveries' price); hotspot, lud, tg and hotspot's empty probe within resolution | `probed_launch_activity.hpp`, `nv_attach_impl_frida_setup.cpp`, `nv_gpu_model_maps.cpp`, `nv_gpu_record_stream_agent.cpp`, a hook test with the mutex held | S8's D1 | CUTLASS: mid-run delivery at all (one buffer per run on S7) | high |
| L1 | patched module's `.version` = the higher of the module's and the trampoline's | `nv_attach_utils.cpp` (`rewrite_ptx_target`), `pass/ptxpass_core/src/core.cpp` | nothing | CUTLASS's kernels probed at all | medium |
| L2 | eager loading: skip fatbins that cannot hold a probed kernel before cuobjdump | `nv_attach_impl.cpp`, `nv_attach_fatbin_record.cpp` | a census of what the 2,992 fatbins hold | 127 s start-up [mbench] | high |
| L3 | a cache of compiled patched modules keyed by the patched PTX's hash | `nv_attach_impl.cpp` | nothing | 68 s per FAISS start after the first [mbench] | high |

Not planned: 1534's kept-path orderings (P6). A weaker ordering is not a correct protocol
(rec-cost section 6); cutting it needs another design (fewer, larger reservations), and at every
thread on tg only 0.4-0.7% of attempts are kept. The lane-0 case gains from S6 (no divergent call).
1532's footprint (P9). The load-heavy pieces on tg beyond K5 (why loads dominate there is not
settled; no fix depends on it).

Which usage each step serves: S1 and S3 every counter and per-thread tool; S2 every probe;
S5 tools with fixed keys, once bound (prefilled keys, or applications that synchronize; histograms with computed keys keep today's path); S6
probes that write more records than the stream drains (and every lane-0 probe, through the call);
S7 every 1533 tool with a generous max_entries; L1-L3 applications whose modules are new, many or
large.

## 5. Acceptance

- After all steps: the five minimal probes against the empty probe on lud, tg and pp, as
  `ovr-20261206` and `rec-e2e-20261203` measured them, before and after, same passes. The gain is
  read only on these three cells.
- The eight `mbench` cells and llama tg/pp as regression: no map dearer beyond resolution.
- Every run's exact counts as on 12-03; existing suites (`[gpu-devhash-*]`, recstream, routing,
  `[load-substitution]`) pass; new protocol pieces (S5, S6, S8) with mutation checks whose controls
  fail.

## 6. Decisions for the user

1. **Scope.** (a, recommended) Maps and framework (S1-S8) first, then the loading problems (L1-L3)
   as their own round; (b) all in one round; (c) only the steps that need no check (S1, S7, L1).
2. **Layouts the CPU side and tools see.** S4 changes the shards of three maps and their CPU-side
   sums; S1 changes which slot of 1532 belongs to which thread in two- and three-dimensional
   launches (a tool that prints per-thread values numbers threads differently). (a, recommended)
   S4 by K3's rule, S1's index changed; (b) S4 by K3's rule, S1 inlined with today's index (pp's
   9 points stay); (c) neither.
3. **Weak loads** (round one: "would race with the CAS, not pursued"). (a, recommended) only K5's
   measurement forms now, memory-model work only if they pass their rule; (b) leave closed.
4. **1534's kept path** stays out (a, recommended), or (b) a design round for fewer, larger
   reservations after S6.

Decided 12-07 (user "按推荐来"): 1 (a), 2 (a), 3 (a), 4 (a). Next: the checks K1-K7 (rules
written before their runs), then G1, G2. Checks K1-K7 done 12-07 (`gpu/opt-checks-20261207`): by their
rules S2, S3, S5 and S6 are to be built (S6 with one counter word per SM; nothing built yet), S4
is not, the weak loads are opened (S9). G1 and G2 done 12-07 (`gpu/gdiag-20261207`): P11 is the held launch
call plus the guard; P14 is not carried by 1532's deliveries (rule outcome unsettled; its cause open, a
check with its own rules next).

12-08 (user "都按推荐做", `gpu/opt-checks2-20261208`): **S2 built** (bpftime c4982a786: the switch word in
`.const`; its patched PTX is byte for byte K2's measured rung; tests, every map's exact counts and the detach end to end pass).
**K8:** one word for all threads is dearer with lane keys in both cells, so 1531 keeps its
(SM, lane) shards. **K9:** P14 is on the kernel side (98-101%). **K10** (user "做 K10",
`gpu/opt-checks3-20261208`): the dispatch part (everything `faithful` removes from helper 1) carries P14 (98-100%);
the frame, the call and the lookup's work are within resolution. Which piece of the dispatch part (the 49th register's
residency, the kernel compiled differently, the `vprintf` sites) is open; the next check (ncu, a `.maxnreg 48` rung)
needs a go-ahead.

12-09 (user "做 K11", `gpu/opt-checks4-20261209`): **K11:** P14 on fsel follows the blocks an SM holds. The probe
raises `l2SelectMinK` from 48 to 49 registers, 10 to 9 blocks per SM, and its long launches take about one ninth
more; the host-call path and the dispatch chain are ruled out, and the `vprintf` sites are not the main carrier. ncu could not be used (the load
hook is bypassed under it; known since 12-06); nsys and the driver's occupancy calculator replaced it. Anything that
keeps the patched kernel at the unpatched kernel's register count removes P14 there: S1's shape (K10 `inl`, 48
registers) does; a register cap on patched kernels (`.maxnreg` = the unpatched count, without spills) is a further
candidate, not in the plan. Nothing built from K11 yet; the user decides.

12-09 (user "按推荐来", `gpu/s1-build-20261209`): **S1 built** (bpftime efbc0cad3; the register cap not built).
1532's lookup with a constant fd is inline and threads are numbered warp-adjacent. G2: `l2SelectMinK` 48 registers, 10
blocks per SM. Timed against S2 in two passes: no regression; gains on all three cells beyond resolution (tg 7.55-7.82
points of the empty probe, pp 9.07-9.15, fsel 3.42-3.46%). On fsel a remainder of 0.43-0.58 ms per run is beyond
resolution (P14 not removed by the rule's terms); on pp 0.66-0.84% remains, within resolution only because of one noisy
run in pass 2.

12-09 (user "做 S3", `gpu/s3-build-20261209`): **S3 built** (bpftime 6fb19426b). 1530's carry is a register of the
kernel. Gates: its PTX is K1's `reg` rung byte for byte (renamed); the empty probes' PTX unchanged; `l2SelectMinK` with a
live 1530 value stays at 48 registers and 10 blocks per SM. Timed against S1: no regression; with a live value lud
4.14-4.20 ms (91-92% of the probe) and tg 237 µs per token (32-35%), above K1's bound (base differs: S2 and S1 since);
with a dead value 1530's cost is gone (within resolution of the empty probes; on tg by the two-pass rule, pass 1 alone
beyond).

12-10 (user "做 S6", `gpu/s6-build-20261210`): **S6 built** (bpftime 9fea623f1). Every routed emit call has emit's hint
inline before it, the refusal counted with one warp-combined add on the SM group's word; the device functions' counts
move to that word too (readers sum all slots, so nothing else changes). Gates: the empty probes' PTX unchanged; the
inline add warp-combined in SASS; `l2SelectMinK` still 48 registers and 10 blocks per SM. Timed against S3: no
regression; lud gains 5.98-6.09 ms (48% of 1534's cost, above the bound), tg 272-297 µs per token (18-19%, at the
bound's low end); on the kept-path cell (lane 0, with a consumer) no change shown, and its empty probe ran 0.6-0.7%
faster on S6 with identical PTX (unexplained). User 12-10: continue with the remaining steps without asking.

12-10 (`gpu/s5-build-20261210`): **S5 built in part** (bpftime 0d1ee3987). The first form (81d059278: a word for every
constant key, 0 until bound) gained for a bound key but made every miss dearer beyond resolution on lud (+0.17/+0.38 ms)
and tg (+80/+124 µs per token), so its rule rejected it. The kept variant gives a word only to keys live at patch time:
a prefilled key gains lud 2.74-2.82 ms (28%, at K4's bound) and tg 509-525 µs per token (38-39%); misses keep S6's PTX
byte for byte and time within resolution. Binding at a delivery is not built. On tg the empty probe ran about 90 µs per
token slower on the variant with identical PTX (the base's own A/A sat on both levels).

12-10 (`gpu/s7-build-20261210`): **S7 built** (bpftime 15199111a). Each 1533 delivery reads the reservation count first
(an acquire, its own kernel); with the count unchanged since a full delivery that left no claiming slot, it reads only
the known rows and updates only the live slots' values. Tests: skip, new keys, a held claim, the count-before-directory
order, and a control that reads the count after the directory and misses a key as predicted. Timed against S5's
variant on tg: the 262,144-entry map 409-534 µs per token faster (deliveries 7.09 to 0.49-0.50 ms); the 64-entry map
within resolution. Remaining in the plan: S9 (weak loads), S8 (1534's pass scheduling).

12-10 (`gpu/s9-weak-loads-20261210`): **S9 closed by argument, not built.** Under the PTX memory model a plain (weak) load
racing the strong writes is a uniform-size data race without single-copy atomicity, so it may read a torn word: a 1533
header torn between 0 and live(K) reads as live(0, K's row) and sends key 0's adds to K's row; a 1534 word torn across
a count change holds a count no thread saw and refuses a stream with room. Only the model's argument was asked for; an
argument resting on the Orin's hardware (aligned 8-byte loads not torn) would be the user's call. Remaining: S8.

12-10 (`gpu/s8-pass-sched-20261210`): **S8 built, not kept by its rule.** Diagnosis first: on CUTLASS the pass's launch
call waited 3.5 s in bpftime's launch replacement for `load_substitution_mutex` (held by the application's thread
while patching and compiling its fatbin; the pass was already enqueued), on hotspot 1.6 s for libcuda's lock held by
the application's `cudaMemcpy` until the region's kernels end; lud is not held (its 60 ms region is shorter than the
idle cadence); on tg the guard is not binding (the 5 ms period is). Built: the guard counts the thread's CPU time
(bpftime 242f4264c). Timed against S7: CUTLASS delivers 5.6-5.9 million records per run instead of 32,768 (region
+0.10-0.34%); lud and tg within resolution; hotspot +0.64 / +0.18 ms beyond its A/A resolution in both passes: a
regression by the step's rule, cause not measured. All plan steps S1-S9 have now run; open for the user: S8's commit
(revert, keep, or diagnose hot first), push.

12-10 (`gpu/s10-agent-launch-20261210`): **S8 reverted, S10 built and kept.** On the user's word ("按建议做") S8's commit
was reverted by its rule (bpftime 21e5b4823) and S8's finding A built as a step of its own: the agent's own kernel
launches go through `probed_launch_activity::agent_launch`, and bpftime's `cuLaunchKernel` hook passes them to the
driver before its probed-code check (the check that waited 3.5 s on CUTLASS for `load_substitution_mutex`). Test: with
the mutex held 1,000 ms, a launch through the wrapper returns at 1 ms, a plain launch (the control) at 1,000 ms.
Timed against S7 (two passes, all units valid): CUTLASS delivers 5.67-5.82 million records per run instead of 32,768,
at +2.59-2.66 ms (0.25%); hotspot (records and deliveries as S7), lud, tg and hotspot's empty probe within resolution.
hotspot's held pass (libcuda's lock, the application's copy) and the rate (P12) stay as they were: the user's call.

12-11 (`gpu/cum-20261210`): **the plan's result in one run.** The section-1 table repeated on the plan-start build
(p0 = 9cbfc34e1, code of 08ff7993f) and the current build (S10) in the same two passes (396 of 396 units valid);
p0's patched PTX is byte-identical to the 12-06 dumps for all 14 probes. Throughput lost against the same build's
zero probe, p0 -> S10: tg 1530 live value 5.8 -> 2.8-3.0%, dead value 2.7% -> within resolution, 1531 4.8 -> 3.9-4.0%,
1532 24.9 -> 17.0%, 1533 8.9-9.0 -> 5.1%, 1534 (no consumer) 10.3-10.5 -> 8.0-8.1%; lud 1530 live 9.9-10.1 ->
0.4-0.9%, dead 11.0-11.5% -> 0-0.4% (within resolution in p1 only), 1531 12.5-12.6 -> 12.0-12.5% (not lower
beyond resolution in p1), 1532 34.6 -> 29.9-30.0%, 1533 16.5 ->
11.9-12.0%, 1534 19.3-19.5 -> 10.7%. Found on the way: frozen builds must carry their own PTX pass libraries (the
agent dlopens them from build-cuda); earlier steps are not affected (only S2 changed the passes, and every earlier
comparison had both builds at or after S2).

12-11 (`gpu/acc-20261211`): **§5 acceptance on pp and the seven other application cells** (p0 against S10, two
passes, 1,276 of 1,276 units valid, all 46 count checks equal 12-03's). By the rule no map is dearer; chc's 1534 with
a consumer is dearer in both passes but falls under the exception (5.0 million records per run against 32,768).
Gains in both passes: 1532 on pp 10.4/9.6 -> 0.6/0.6%, on fsel 3.4/3.5 -> 0.09/0.06%, on hot 0.95/0.83 ->
0.30/0.19%. **Not predicted: fivf's 1532 costs about 7 ms per run more on S10 (0.73/0.65 -> 1.41/1.34%) in every
look**; the rule calls pass a2 within only because one empty-probe outlier widened its resolution. Same slot, same
memory ops, registers 57 -> 64 without an occupancy change; S1 (never timed on fivf) is the likely source; cause open.
S10 makes all three CUTLASS cells deliver (5.0-5.9 million records), at about 46-52 µs per extra delivery on chc and
about 113 µs on chg.

12-11 (`gpu/fivf-1532-20261211`): **fivf's 1532 explained.** S1 did not make the probe dearer. With the main body
held fixed (p0: a gate-off variant of its PTX, the probe compiled in and returning at run time; S10: its main body is
the empty probe's), the probe costs 14.6/14.1 ms per run on p0 and 14.7/14.7 ms on S10. p0's call-based probe made
ptxas compile FAISS's `ivfInterleavedScan` with 57 instead of the empty probe's 64 registers and a different
schedule, and that compile runs 8.4/5.9 ms faster than the empty probe's kernel (why was not tested), hiding about
half of the probe's cost; S1's inline lookup leaves the main body exactly as the empty probe has it. Occupancy is 16 blocks per SM in every version. Method note: the empty probe is not a clean zero when a probe's
code shape changes the host kernel's register allocation.

12-11 (`gpu/l1-version-20261211`, bpftime b6e9ded98): **L1 built.** A patched module keeps the highest `.version` of
its parts (`filter_out_version_headers_ptx`; `rewrite_ptx_target` only raises). CUTLASS's kernels are probed with no
override: csg, chg, chc 27 of 27 untimed runs valid, counts as 12-03. All our workloads are CUDA 13.2 builds (9.2), so
every patched module moves 8.1 -> 9.2; for all 71 probe objects of `cum-20261210` and `acc-20261211` L1's PTX is S10's
with only that line changed (CUTLASS: byte for byte acc's override) and the SASS is identical in every function, so
no timing was needed. Suites as at S10 plus two new cases. Consequences (bpftime README 80f1fca7a): overrides made
before L1 no longer match on L1 and later builds; a module newer than the agent's compiler (above 9.2) is now refused
and loads unpatched.

12-12 (`gpu/l2-skip-20261211`, bpftime 4651aa0b3): **L2 built.** The load hook loads the original image first and asks
the driver (`cuLibraryGetKernel`) for each probed kernel; a fatbin without one stays as loaded (no cuobjdump, no
passes). FAISS eager start: IVF 127.7 -> 5.8 s, k-selection 194.8 -> 74.0 s (68 s of it the patched module's compile,
L3); cuobjdump calls 2,992 -> 1, pass runs 687 -> 1, lowest MemAvailable 1,082/861 -> 2,572/2,365 MiB. All 71 probe
objects dump byte for byte as on L1; suites as at L1.

12-12 (`gpu/l3-cache-20261212`, bpftime 284a6c96b): **L3 built; all plan steps done.** Compiled patched modules are
cached on disk (on by default, user decision; `~/.cache/bpftime/cuda-modules`, off with BPFTIME_CUDA_MODULE_CACHE=0;
key over the PTX, SM, options and compiler; entries checked by owner, mode and sha256). FAISS k-selection starts in
3.3 s warm against 72.0 s cold (eager 5.1 against 74.6 s); two cold starts write byte-identical entries, so warm runs
the same machine code; all 71 probe objects dump as on L2; corrupted, open-directory and off cases compile as before.
