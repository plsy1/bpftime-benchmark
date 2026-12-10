# Rules: step S10, the agent's own launches skip the launch hook (2026-12-10)

Written 2026-12-10 16:57, before any code or run of this step. A new plan step after S8
(`gpu/opt-plan-20261207/PLAN.md`), on the user's word of 12-10 ("按建议做": revert S8 by its rule,
then build finding A of S8 as a step of its own, rules first). S8's commit 242f4264c is reverted
by bpftime 21e5b4823; the tree equals S7's (6f89b45e7), and `build-cuda` was rebuilt to S7's md5s
(agent 491220e4..., server ed74953b...).

## What S8's diagnosis found (`gpu/s8-pass-sched-20261210`, D1)

On CUTLASS (csg) the first pass of 1534's drain thread launched its switch kernel; the original
`cuLaunchKernel` returned (the pass was enqueued), and the call then waited 3.5 s in bpftime's
replacement: `note_launch_if_probed` → `runs_probed_code` takes `load_substitution_mutex` for a
CUfunction not yet in its cache, and the application's thread holds that mutex across the patch
and compile of CUTLASS's fatbin. The guard (no pass before `last_pass + 4 x work`, work = the
pass's wall time) then put the next pass past the run's end: csg delivers one buffer (32,768
records) per run, and the stream refuses the rest.

The agent's own kernels (1534's switch and scan kernels, 1531's delivery snapshot, 1533's count,
rows and snapshot kernels) live in modules the agent loads with `cuModuleLoadData`; they are never
in a substituted library, so `runs_probed_code` is false for every one of them. The replacement's
work for such a launch (the cache lookup, `cuFuncGetModule`, the mutex, the late path's name
lookup) never changes what runs.

## The change

(Revised 17:03 after a review, before any code: one wrapper instead of a scope per site, a gate on
the sites, the test's place and set-up, hot's empty items, statement 1's bound and the outcome
it lacked, lud in statement 4.)

- `probed_launch_activity.hpp` gets, beside `agent_sync_scope`, a per-thread depth
  `agent_launch_depth()` with its `agent_launch_scope`, and one wrapper `agent_launch(...)`
  (`cuLaunchKernel`'s arguments) that calls `cuLaunchKernel` inside an `agent_launch_scope`.
  Every launch of the agent's own kernels uses the wrapper: `nv_gpu_record_stream_agent.cpp`
  (the pass's switch and scan launches), `nv_gpu_model_maps.cpp` (1531's snapshot launches,
  including the first launch in `prepare_locked`, and 1533's three launch helpers).
- **Gate on the sites:** after the change, `grep -n 'cuLaunchKernel(' runtime/src/bpf_map/gpu`
  finds no call outside the wrapper (none at all: the wrapper lives in the attach header).
- `cu_launch_kernel_common` (the `cuLaunchKernel` replacement): a launch made while
  `agent_launch_depth() != 0` calls the original and returns its result, before any other step.
  Every application launch reads the depth once more (one thread-local load). Nothing else
  changes: the cudart `cudaLaunchKernel` replacement (the agent does not use cudart), the guard
  (wall time, as S7), the period, the cadences, the PTX.
- Not marked: `nv_attach_impl`'s direct program run (`bpf_main`, a test and tool path, not a map
  agent's kernel).
- Test hook: `nv_attach_impl::hold_load_substitution_for_test()` returns a lock on
  `load_substitution_mutex` (tests only).
- Recorded as a rule: one line in `CLAUDE.md` ("CUDA Attach: Host Calls And GPU Ringbuf") and the
  detail in `attach/nv_attach_impl/README.md`.

## G1: tests (written before the code)

A new case in `bpftime_runtime_tests` (`test_gpu_recstream_device.cpp`, whose child runner it
uses: the configuration runs in a child process, `exec`'d, under a deadline), "An agent launch
does not wait in the launch hook for a fatbin load" `[gpu-recstream-device]`, skipped without a
GPU. Two children, `hook-agent` and `hook-control`; each constructs `nv_attach_impl(true)` (load-
time substitution, the measured configuration; its constructor installs the replacements; no
fatbin is loaded through the hook, so the bootstrap is not done and every launch takes the early
path that calls `note_launch_if_probed`), loads a module of one empty kernel with
`cuModuleLoadData` (the kernel not in the probed-function cache), and holds
`load_substitution_mutex` for 1,000 ms while a second thread makes that kernel's first launch:

| child | launch | predicted |
|---|---|---|
| `hook-agent` | through `agent_launch` | returns while the mutex is still held (before the 1,000 ms release), `CUDA_SUCCESS`, and the kernel completes (`cuCtxSynchronize` succeeds) |
| `hook-control` | plain `cuLaunchKernel` (today's path) | has not returned 500 ms into the hold; returns `CUDA_SUCCESS` after the release |

The control shows that the replacement is installed in the test and that the hold reaches it; it
is the mutation of the change (the marker removed). Every existing `bpftime_nv_attach_tests` case
and the GPU suites run for S8 (`[gpu-recstream-device]`, `[gpu-recstream-cpu]`, host call,
ringbuf, watcher policy, devhash cpu/device/s5, device array, map host, tl-byvalue) pass on the
new build; `[ptx-failure]`'s known failure (predates S2) is reported as such.

**Not covered by G1:** a runtime launch site under a held mutex. The gate above shows every site
uses the wrapper the test exercises; 1534's two sites are also exercised by the timed csg cell
(statement 1), 1531's and 1533's only by their suites (function, not the hold).

## G2

The patched PTX of every timed probe is byte-identical between S7 and S10 (a host-only change);
the CUTLASS override made from S7's PTX (`../s8/ovr/mo1534_csg`, `.version 9.2`) applies to both.

## Timed passes

Pre-check (one process per item, read alone before p1), p1, p2. Frozen builds S7
(`builds/s7-15199111a`) and S10, the measurement agent, S8's runner and items (1534 probe
`mo1534_<cell>` with a consumer, `PT_DRAIN_US=10000`):
- csg: m7, ma7 (A/A), m10, 10 processes each per pass; MB-METRIC ms.
- hot: m7, ma7, m10, 5 processes each; Region-ms.
- lud (`ludi`): m7, ma7, m10, 10 processes each; Time consumed (ms).
- tg: m7, ma7, m10, one process each (`-r 5`); t/s median of samples 3-5 as S7, reported as
  µs per token.
- hot with the empty probe (`empty_hot`, no 1534 map, no consumer: S8's A4 items): e7, ea7, e10,
  5 processes each, in p1 and p2 (pre-registered this time). On these the agent's launches never
  run; S10's code that does run is the depth check on every application launch.

Valid only if rc 0, csg's override applied (one line), and every accounting identity holds
(every attempt in one status term; enqueued = consumed = received).

## Reading

- Resolution per cell and pass = |ma7 - m7| of that pass (tg: the larger of that and the samples
  3-5 spread, as S7).
- **Statement 1 (the goal): csg delivers mid-run.** S10 on csg delivers more than 65,536 records
  per process, with DELIVERIES above 12, in every valid process of both passes; S7 stays at
  32,768. (S8, which only stopped counting the held call, delivered 5.6-5.9 million in 178-186
  DELIVERIES; S10 is compared with it, no prediction.)
  *Why it should hold, and where it can fail.* With the hook's wait gone the drain thread makes
  a pass every 200 ms (idle cadence) during the application's 3.5 s load, and the guard is wall
  time again. The application's thread holds bpftime's mutex across the patch and compile (every
  D1 sample, at 300, 600 and 1,500 ms and under gdb, found it in `compile_ptxs`, outside the
  driver) and then calls the original `cuLibraryLoadData` of the patched image (EAGER loading)
  and writes the trampoline globals. If that load holds the driver's lock for X, a pass landing
  in it is charged up to 4X; statement 1 fails only if 4X pushes the next pass past the run's
  end, about 1.07 s after the load (S7's exit pass gap): X above about 250 ms. The load's length
  is not measured (the log has one-second stamps: compile start and "loaded the patched image"
  one second apart).
- **Outcome without the goal.** If statement 1 fails and nothing is slower (statement 4 does not
  hold), S10 is **not kept** (it adds nothing measurable); the next step would be an untimed run
  of S8's diagnostic agent on S10 to find where csg's pass was held. Statement 1 holding in some
  processes and not others is reported per process and counts as failing.
- **Statement 2: hot unchanged.** hot's held call is inside the driver (libcuda's lock, held by
  the application's `cudaMemcpy`), which the change does not touch, and its passes before the
  region are placed by the 200 ms cadence. So hot's records equal S7's (32,768) and its
  DELIVERIES equal S7's (10) in every valid process, and its region is within resolution. A
  DELIVERIES difference is reported as a wrong prediction about hot's schedule (the mechanism
  above is incomplete), not as a regression by itself.
- **Statement 3: lud and tg unchanged.** lud's records (32,768) and DELIVERIES (6) equal S7's,
  its time within resolution; tg within resolution (passes and records reported).
- **How a cost on csg is read.** If S10's csg run is slower beyond resolution while it delivers
  mid-run, that is the price of the deliveries the step adds, reported per delivered buffer and
  set beside S8's (3.59 / 1.07 ms for 172-180 more DELIVERIES). The same reading applies to lud
  if S10 makes more lud DELIVERIES than S7 (a mid-region pass).
- **Statement 4 (regression; stops the step, S10 not kept):** hot, lud or tg slower beyond
  resolution in both passes (lud: unless it delivers more, as above); csg slower beyond
  resolution while S10 delivers nothing more than S7; any accounting identity broken; or a G1
  prediction failing. lud is included knowingly: the changed code runs on lud (its agent
  launches), and S8's lud A/A was 0.012 / 0.050 ms, so lud can stop the step on a small
  difference. No size threshold is added (the resolution rule is S8's; changing it is the
  user's call).
- **hot's empty items (attribution only; the verdict above is unchanged).** If hot m10 - m7 is
  beyond resolution in both passes, e10 - e7 is read against |ea7 - e7|: beyond in both passes
  with the same sign and at least half the size says the difference comes with the build or the
  per-launch depth check (both run on the empty probe), not with the agent's launches; otherwise
  that is not shown. With hot's records and DELIVERIES equal to S7's, a beyond is still a
  regression by statement 4.

## G1 record (17:12-17:20)

- Site gate: `grep -rn 'cuLaunchKernel(' runtime/src/bpf_map/gpu` finds nothing; the seven launches
  (1534's two, 1531's two, 1533's three helpers) call `agent_launch`.
- New case: `hook-agent` launch returned at 1 ms of the 1,000 ms hold, rc 0, sync 0;
  `hook-control` returned at 1,000 ms (at the release), rc 0, sync 0. Both as predicted.
- `[gpu-recstream-device]`, `[gpu-recstream-cpu]`: 25 of 25 cases pass (the new one included).
  `[cuda-host-call]`, `[cuda-ringbuf]`, `[cuda-watcher-policy]`, `[gpu-devhash-cpu]`,
  `[gpu-devhash-device]`, `[gpu-devhash-s5]`, `[gpu-device-array]`, `[gpu-map-host]`,
  `[gpu-tl-byvalue]`: 81 of 81 cases pass. `bpftime_nv_attach_tests`: 112 of 113; the failure is
  `[ptx-failure]` (no exception thrown), the known failure that predates S2. (Added 18:25: S8 counted
  82 for this list; the 82nd case is `[cuda-no-device]`, run alone afterwards: 1 of 1 passes.)
- Commit bpftime 92d68ce8c (on the revert 21e5b4823); frozen `builds/s10-92d68ce8c` (agent
  f9a68152..., server 2a02df2e...); `build-cuda` is S10.
- G2 (17:22, `g2-s10.txt`): the patched PTX of mo1534 csg, hot, ludi, tgk is byte-identical on S7
  and S10; the csg override's key is that PTX's.
- Pre-check (17:28, read alone before p1; one process per item, all VALID, every identity held):
  csg m10 5,767,273 records in 199 DELIVERIES (m7, ma7: 32,768 in 6); hot m10 32,768 in 10 (m7,
  ma7 10); lud m10 32,768 in 6 (as S7); tg m10 604 (m7, ma7 598). Every prediction holds in the
  pre-check; no amendment.

## Reading (18:21, `analysis-s10.txt`; p1 17:28-17:54, p2 17:54-18:20; 93 of 93 units VALID per pass)

- Statement 1 holds: csg S10 5,669,083-5,824,320 records per process in 196-201 DELIVERIES (every
  valid process of both passes); S7 32,768 in 6.
- Statement 2 holds: hot records 32,768 and DELIVERIES 10 in every valid process; region
  -0.411 / +0.463 ms against resolution 0.533 / 0.673 (within). Empty items: e10 - e7 +0.377 /
  -1.199 against 0.198 / 0.928 (within).
- Statement 3 holds: lud 32,768 in 6, +0.001 / -0.098 ms against 0.049 / 0.119 (within); tg
  -32.9 / -14.8 us/token against 40.3 / 12.6 (within).
- csg region +2.662 / +2.585 ms against resolution 0.767 / 1.447 (beyond, slower) while it
  delivers: the price of the deliveries (by the rule), about 13-14 us per added delivery.
- Statement 4: no regression. **S10 is kept.**
