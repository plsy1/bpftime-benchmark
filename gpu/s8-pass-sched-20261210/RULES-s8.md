# Rules: step S8, 1534's pass scheduling (2026-12-10)

Written 2026-12-10 05:08, before any build or run of this step. Plan step S8
(`gpu/opt-plan-20261207/PLAN.md`, section 4), on the user's word of 12-10 ("昨晚S6之后继续推进其他步骤
不用问我"). The plan asks first where the pass's launch call is held (a stack of the drain thread
during the hold); then a design; then the rate (P12). This file holds the diagnosis D1. The design's
rules are appended before any of its code is written.

## D1: where inside the launch call the pass is held

**Known from G1** (`gpu/gdiag-20261207`): on csg the first pass's `cuLaunchKernel` of the switch
kernel returned after 3.5 s, when the application's module load (CUTLASS's fatbin, bpftime's
patching and compiling of about 3 s) ended; on hot the fifth pass's call returned after 1.6 s, near
the end of the region of back-to-back kernels. bpftime's replacement of `cuLaunchKernel` takes
the agent's call too: its late path calls `cuFuncGetName` (unless the name is cached), looks the
name up in bpftime's tables, and calls the original.

**Diagnostic agent** (`shadow/`, untimed runs only). Source: bpftime 6f89b45e7 (S7 and its docs)
plus `diag-s8.patch`, every addition marked "DIAGNOSIS ONLY":
- thread names `bpftime-rec` (1534's drain thread), `bpftime-dlv` (1531-1533's), `bpftime-watch`
  (the host-call watcher), `bpftime-s8w` (the watchdog below);
- a log line for every call of the `cuLaunchKernel` replacement over 50 ms (thread, time), for
  every `cuFuncGetName` over 50 ms, and for every pass switch launch over 50 ms;
- with `BPFTIME_S8_DIR` set, a watchdog thread. While a pass's launch call (switch and scan) has
  been held 300 ms, 600 ms and 1,500 ms, it writes every thread's name, state, wait channel and
  `/proc/self/task/*/syscall` line. With `BPFTIME_S8_GDB=1` it also runs gdb on the process at
  600 ms and 1,500 ms (all threads' stacks; the process is stopped while gdb runs). For gdb the
  process allows any tracer (`PR_SET_PTRACER_ANY`; Yama scope is 1).
- Built in `build-cuda`, copied out, the source restored and rebuilt; both md5s must equal S7's
  frozen build (agent 491220e4..., server ed74953b...).

**CUTLASS override.** S6 changed the patched PTX, so the 12-03 override (keyed by the old PTX's
sha256) no longer applies. Pass `dump`: one csg `mo1534` process with the diagnostic agent dumps the
patched PTX; its `.version 8.1` is replaced by `9.2` and nothing else (as `mbench`'s rule), in
`ovr/mo1534_csg/`. A csg run without one override line is invalid.

**Runs.** Pass `d1`, untimed, under the GPU lock and `timeout`, the clocks checked as for the
timed passes: hot and csg, `mo1534` with a consumer (G1's runner, probes and inputs):
- `w`: watchdog only (no gdb), 1 process per cell;
- `g`: watchdog with gdb, 2 processes per cell.

**Valid only if:** rc 0; csg's override applied; ATTEMPTS = the probe's executions (hot
946,688,000; csg 5,963,776); and the hold reproduced: a pass's launch call held over 1 s (the
replacement's log line). A run without the hold is reported as such and not read.

**Reading.** At each sample of a held call, the calling thread's top frames (gdb) and its state
and system call (`/proc`). The outcome is one of:
- **(i) bpftime holds it:** the calling thread waits in bpftime's code (a bpftime frame above the
  wait, e.g. a mutex of the attach impl or the map registry) outside any driver call.
- **(ii) the driver's lock, held by a load:** the calling thread waits inside a driver function
  (`cuFuncGetName` or the original `cuLaunchKernel`) on a futex while another thread is inside a
  driver call that loads or compiles a module.
- **(iii) the driver waits for room to submit:** the calling thread is inside the original
  `cuLaunchKernel` in an `ioctl`, poll or yield loop, with no other thread inside a module load.
- **(iv) the driver's lock, held by a submission wait:** the calling thread waits on a futex
  inside a driver function while another thread (the application's) is inside a driver call in
  (iii)'s state.
- **none of these:** the stacks are reported as they are and no mechanism is named.

Which driver function the caller is in is read from the replacement's frames (the frame below
`cu_launch_kernel_common_inner`: `cuda_graph_maybe_get_kernel_name_from_cufunction` → `cuFuncGetName`,
or the original's address); libcuda's internal frames have no names and are reported as addresses.
The outcome is read per cell; the two cells may differ. If gdb's stop changes the hold (the `g`
runs' holds differ from `w`'s by more than the stop's length), that is reported.

## Amendment A1 (2026-12-10 05:15, after passes dump, d1w, d1g; before any further run)

- **What happened.** The watchdog spawned gdb through `/bin/sh` with the process's environment,
  so `sh`, `timeout` and gdb each loaded the agent (`LD_PRELOAD`): each started an agent of its
  own (the extra `s8-<pid>.txt` files) and gdb took more than a second to start. On csg gdb
  attached and wrote all stacks (both `g` runs). On hot both gdb attempts came after the process
  had exited ("ptrace: No such process"): no stack.
- **Change.** The diagnostic agent spawns gdb with an environment of `PATH` only (no
  `LD_PRELOAD`, no `BPFTIME_*`). Nothing else changes. The rebuilt agent replaces `shadow/`, with
  the same restore-and-rebuild check (md5s equal S7's).
- **Runs.** Pass `d1g2`: hot `mo1534+g`, 2 processes. The csg reading uses the `d1g` runs as they
  are (their stacks are complete; the agents in gdb's helpers ran in other processes and did not
  touch the target's threads).

## Amendment A2 (2026-12-10 05:22, after D1's runs; before any further run): D2 and lud

D1's outcome on csg is (i) (bpftime's `load_substitution_mutex`, in `runs_probed_code`, after the
original launch had returned); on hot the holder is the application's `cudaMemcpy`
(`cuMemcpyDtoH_v2`) waiting for the region's kernels inside the driver. Rule (iii)/(iv) did not
foresee a synchronous copy as the holder; it is reported as that, not as (iv). Before the design's
rules two things are measured, untimed, with the diagnostic agent:

- **D2, the pass's wall time against its CPU time.** The diagnostic agent adds one log line per
  pass, written after `work_ns` is updated: the launch call's wall and thread-CPU time
  (`CLOCK_THREAD_CPUTIME_ID`), consume's wall and CPU time, the wait (launch return to consume),
  the gap since the previous pass's end, records taken and enqueued, and the guard term
  (4 x work). Runs: `tg:mo1534+w` (llama-bench tg128, `mul_mat_vec_q`, every thread, one
  process, `-r 1`, a consumer as the G1 cells: `PT_DRAIN_US=10000`, lazy loading) and
  `csg:mo1534+w`, one process each. Read: per run, the median and the 90th percentile of each
  term over the mid-run passes, and the share of passes whose next pass was set by the guard
  (gap within 0.5 ms of 4 x the previous work). If on tg the launch call's wall time is mostly
  not CPU time, the guard rewritten as CPU time raises tg's pass rate, and the design's rules
  must say beforehand how a higher delivery cost on tg is read.
- **lud.** `ludi:mo1534+w`, one process (the watchdog's `/proc` samples): a plain futex in the
  rec thread with a load in progress reads as csg's case; a PI futex with the application's
  thread in an `ioctl` inside a driver call reads as hot's. No hold over 300 ms: lud is reported
  as not held, and its silence (if any) is read from D2-style lines of the same run.

## D1 and D2 outcomes (read 2026-12-10 05:26; details `analysis-d1.txt`)

- **csg: (i), bpftime holds it.** The original launch had already returned (the pass was
  enqueued); the call then waited in the replacement's `note_launch_if_probed` →
  `runs_probed_code` for `load_substitution_mutex`, which the application's thread holds across
  the patch and compile of CUTLASS's fatbin (3.5 s). The switch kernel's CUfunction was not yet
  in the probed-function cache.
- **hot: the driver's lock, held by the application's synchronous copy.** The rec thread waits on
  libcuda's priority-inheritance mutex inside the original `cuLaunchKernel`; the application's
  thread is in `cudaMemcpy` → `cuMemcpyDtoH_v2`, in an `ioctl` waiting on a fence until the
  region's queued kernels end. Rule (iii)/(iv) did not foresee a copy as the holder. Sampled: the
  rec thread here (and 1531's set-up launch in G1). No pass that needs a launch can run in that
  time; scheduling cannot reach hot.
- **lud:** no hold over 50 ms; the region (60 ms) is shorter than the first pass's wall guard
  (84 ms) and than the 200 ms idle cadence.
- **tg (D2):** launch and consume are CPU work (CPU/wall 0.91 and 1.00); the guard set the next
  pass in 3 of 691 passes; the 5 ms period binds (one buffer per 5.6 ms during generation).

## The design: B, the guard counts the pass's CPU time (written 05:27, before any of its code)

**Change.** `work_ns` (the guard's measure, `due_ns`: no pass before `last_pass + 4 x work`)
becomes the drain thread's CPU time (`CLOCK_THREAD_CPUTIME_ID`) over the launch call and the
consume step, instead of their wall time. That is what the design says (DESIGN 4.7 and the
header: "four times the last pass's CPU work"); the code measured wall time. Nothing else changes:
the period, the cadences, the record timer, the rescans, the exit passes, the PTX.

**Not built here (findings for the report, not fixed per finding):**
- **A:** the agent's own kernel launches pass through bpftime's `cuLaunchKernel` replacement and
  meet `load_substitution_mutex` at each kernel's first launch (1534's two pass kernels, 1531's
  set-up in G1, 1533's count and rows kernels of S7). Bypassing the replacement for agent kernels
  would remove the wait itself; B makes it harmless for the schedule.
- **hot:** a pass that needs no launch (the CPU reading the stream from host-visible memory, or a
  resident reader kernel) is a design change of 1534: the user's call.
- **The rate (P12):** on tg the 5 ms period binds, not the guard; a shorter period is a cost
  trade-off: the user's call.

**Test hooks** (agent, tests only): the next launch held for N ms inside `launch` (before the
driver call) by sleeping or by spinning; a control that measures `work_ns` as wall time (today's
code).

**G1 tests** (one new case, three children, on the held-shard harness of "passes every 20 ms",
counts changing every 2 ms so the cadence is 20 ms; the window starts when the held pass has been
consumed and lasts 1 s):
| child | hold | guard | predicted passes in the window |
|---|---|---|---|
| `a-hold-sleep` | 300 ms sleeping | CPU (as built) | 25 to 80 (the busy cadence) |
| `a-hold-spin` | 300 ms spinning | CPU (as built) | 0 (guard about 1.2 s) |
| `a-hold-sleep-wall` (control) | 300 ms sleeping | wall (today) | 0 (guard about 1.2 s) |
Every existing `[gpu-recstream-device]` and record-stream suite passes on the new build.

**G2.** The patched PTX of every timed probe is byte-identical between S7 and S8 (host-only
change); the CUTLASS override made from S7's PTX therefore applies to both.

**Timed passes** p1, p2 (pre-check first, read alone), frozen builds S7 (`builds/s7-15199111a`)
and S8, the measurement agent (no diagnostic patch), consumer as G1's cells (`PT_DRAIN_US=10000`):
- csg `mo1534`: m7, ma7 (A/A), m8, 10 processes each per pass; metric MB-METRIC ms.
- hot `mo1534`: m7, ma7, m8, 5 processes each; Region-ms.
- lud `mo1534`: m7, ma7, m8, 10 processes each; Time consumed (ms).
- tg `mo1534` with a consumer: m7, ma7, m8, one process each (`-r 5`); t/s median of the samples
  3-5 as S7.
- No empty items: without a 1534 map the changed code never runs.

**Reading.**
- Resolution per cell = max(A/A difference of that pass, the sample spread used in S7 for tg).
- **Statement 1 (the goal): csg delivers mid-run.** S8 on csg delivers more than 65,536 records
  per process in every valid process of both passes (G1's P11 bound), with DELIVERIES above
  12; S7 stays at 32,768.
- **Statement 2: hot unchanged.** hot's records and DELIVERIES equal S7's (no mid-run delivery is
  predicted), and its region within resolution.
- **Statement 3: lud and tg reported.** lud: records, DELIVERIES and time, as measured, no
  prediction. tg: passes, records and t/s; the guard bound 3 of 691 passes, so S8 = S7 within
  resolution is predicted.
- **How a cost on csg is read.** If S8's csg region is slower beyond resolution while it delivers
  mid-run, that is the price of the deliveries the step adds (reported per delivered buffer),
  not a regression of the change. A regression (statement 4) is: tg or hot slower beyond
  resolution in both passes, or csg slower beyond resolution while S8 delivers nothing more, or
  any accounting identity broken (every attempt in one status term; enqueued = consumed =
  received). A regression stops the step.

## G1 record (05:33-05:37)

- First run of the new case: `a-hold-spin` failed (49 passes, predicted 0) and, on a debug rerun,
  the control too (49). Temporary prints in the agent showed the guard at 1.2 s after the held
  pass in both: the harness, not the agent. The window started from a pass count read after the
  held pass could already have been consumed, so it began one pass late, after the guard. Fixed
  in the harness (a hook says when the hold was taken; the held pass is the launches at that
  moment + 1, and the window starts when the passes reach it); the predictions are unchanged.
  Three reruns: 49 / 0 / 0 each time. The prints were removed before the commit.
- `[gpu-recstream-device]`, `[gpu-recstream-cpu]`: 25 of 25 cases pass. The other GPU suites
  (host call, ringbuf, watcher policy, devhash cpu/device/s5, device array, map host,
  tl-byvalue): 82 of 82 pass.
- Commit bpftime 242f4264c; frozen `builds/s8-242f4264c` (agent 98a51984..., server 4d35a8e0...).
- G2 (`g2-s8.txt`): the patched PTX of mo1534 csg, hot, ludi, tgk is byte-identical on S7 and S8;
  the csg override's key is that PTX's.

## Amendment A3 (2026-12-10 05:50, after the pre-check, before p1)

- **Pre-check** (one process per item, all VALID, every identity held): csg m8 delivered
  5,801,146 records in 183 passes (S7: 32,768 in 6); hot m8 32,768 records as S7 but
  DELIVERIES 16 (S7: 10, 10); lud m8 as S7 (6); tg m8 595 (S7: 598, 641).
- **Statement 2 was wrong for DELIVERIES.** After hot's held call returns (near the region's end)
  S8's passes follow the cadence instead of the 6.5 s wall guard, so hot makes more passes, none of
  them with records. Statement 2 now reads: hot's **records** equal S7's in every valid process
  (no mid-run delivery), its region within resolution; its DELIVERIES are reported, not
  predicted. Nothing else changes.

## Amendment A4 (2026-12-10 06:39, after p1/p2 and the reading; statement 4 stands)

The reading (`analysis-s8.txt`): statement 4 holds (hot +0.637 / +0.184 ms beyond its A/A
resolution of 0.599 / 0.080), so S8 is not kept as built. This amendment adds a control that
does not change that verdict; it only says where hot's difference can come from.
- Candidates read from data already taken: (a) S8's extra passes on hot follow the held call,
  which returns with the application's copy, after which the region timer stops at once
  (`Region-ms` is printed right after `cudaMemcpy`): they fall after the region. (b) Passes before
  the region: in G1 passes 1-4 were placed by the 200 ms base cadence (guard 0.1-0.8 ms), so a
  CPU guard does not move them. Both fall; what remains is (c) a build-level shift, identical PTX
  timing differently between agent builds (seen in S6 on ppk and S5 on tg).
- **Control, pass `c1`, `c2`:** hot with the empty probe (`empty_hot`, no 1534 map: the changed
  code never runs) on S7 twice (e7, ea7) and S8 (e8), 5 processes each per pass, as hot's items.
- **Reading:** e8 - e7 against |ea7 - e7| per pass. If e8 - e7 is beyond resolution in both
  passes with the same sign as m8 - m7 and at least half its size, hot's difference is reported
  as a build-level shift seen without the changed code running; otherwise (c) is not shown and
  the cause stays open. Either way statement 4 and the verdict are unchanged.
