# Step S8: 1534's pass scheduling (2026-12-10)

## Scope cuts first

- **Not kept as built, by its own rule.** The change was built, tested and timed:
  bpftime 242f4264c, a guard that counts the pass's CPU time. Its goal holds: CUTLASS now
  delivers mid-run. But hotspot ran slower than S7 beyond resolution in both passes, by
  +0.64 / +0.18 ms on a 1,727 ms region (0.04% / 0.01%). The rules count that as a regression,
  and a regression stops the step.
  - The pass-2 difference is well inside the spread of single processes (about 1.2 ms within each
    item). The rule's resolution, the A/A difference of 5 processes, was 0.08 ms there.
  - Where hotspot's extra time comes from is not measured (see "Open").
  - The commit is local, at the head of `proto/map-model-70f7bc1f`. Whether to revert it, keep it,
    or diagnose hot first is the user's call.
- **hotspot cannot be reached by scheduling.** During the region the application is inside
  `cudaMemcpy` (device to host), and the driver's lock is held while it waits. No pass that needs
  a kernel launch can run then. A pass that needs no launch would be a design change of 记录流(1534)
  (CPU reads of host-visible memory, or a resident reader kernel): the user's call.
- **lud stays silent.** Its region (60 ms) is shorter than the 200 ms idle cadence. The guard is
  not what holds it.
- **The rate (P12) is not the guard.** On tg the 5 ms period binds: during generation one pass
  every 5.6 ms takes one buffer. The guard set the next pass in only 3 of 691 passes. A shorter
  period is a cost trade-off: the user's call.

**Since (12-10 evening):** the S8 commit 242f4264c was reverted by its rule (bpftime 21e5b4823), and
finding A below was built as step S10 and kept (bpftime 92d68ce8c, `gpu/s10-agent-launch-20261210`):
CUTLASS now delivers mid-run without the CPU-time guard. The text below is S8's record as it was.

**The step.** Plan step S8 (`gpu/opt-plan-20261207/PLAN.md`, section 4), on the user's word of
12-10 ("昨晚S6之后继续推进其他步骤 不用问我"). Rules: `RULES-s8.md`, written before each part, with
amendments A1-A3 before the runs they affect.

## D1: where the pass's launch call is held

The diagnostic agent (`scripts/diag-s8.patch`, untimed runs only) names the agent's threads. A
watchdog writes every thread's state, wait channel and system call when a pass's launch call has
been held for 300 ms, and runs gdb on the process at 600 ms and 1,500 ms. The stacks are in
`out/s8-d1g-*/` and `out/s8-d1g2-*/`; the summary is `analysis-d1.txt`.

| cell | what the rec thread waits on | who holds it |
|---|---|---|
| CUTLASS sgemm (csg), first pass, 3.5 s | bpftime: in `note_launch_if_probed` → `runs_probed_code` (`nv_attach_impl.cpp:1753`), `load_substitution_mutex`. The original `cuLaunchKernel` had already returned: the pass was on the GPU | the application's thread, in bpftime's `cuLibraryLoadData` hook: patching CUTLASS's fatbin and compiling it with nvPTXCompiler (`compile_ptxs`) |
| hotspot, fifth pass, 1.6 s | libcuda: a priority-inheritance mutex inside the original `cuLaunchKernel` | the application's thread, in `cudaMemcpy` → `cuMemcpyDtoH_v2` → an `ioctl` waiting on a fence (`dma_fence_default_wait`) until the region's kernels end |

- **csg.** The lock is taken because the switch kernel's CUfunction is not yet in the
  probed-function cache at its first launch.
- **gdb's effect.** gdb's stop lengthened the holds it fell inside, as expected. The stacks show
  the state at the stop.

**D2 (wall time against CPU time, per pass), from `runs/d2-pass-lines.txt`:**

| cell | launch call, wall / CPU | consume, wall / CPU | the guard after it (4 x work), wall / CPU |
|---|---|---|---|
| csg, first pass | 3,506,740 / 1,503 µs | 4 / 3 µs | 14.0 s / 6.0 ms |
| lud, first pass | 21,086 / 275 µs | 4 / 4 µs | 84 ms / 1.1 ms |
| tg, 692 mid-run passes (median) | 30 / 30 µs | 418 / 418 µs | 1.77 ms (wall and CPU equal) |

**What D1 and D2 show.**
- The guard (`last pass + 4 x work`) was meant to count the pass's CPU work: the design and the
  agent's header both say so. The code measured wall time, so a held call counted as work.
- On tg the guard almost never binds: 3 of 691 passes.

## What was built: the guard counts CPU time (bpftime 242f4264c)

- **The change.** `work_ns` is now the drain thread's `CLOCK_THREAD_CPUTIME_ID` over the launch
  call and consume. Nothing else changes: the period, the cadences, the timers, the PTX.
- **Test hooks.**
  - The next launch can be held inside the agent's launch, sleeping or spinning.
  - A control measures wall time instead.
  - A third hook says when the hold was taken.

**G1.** One new case runs three children. The shard is held and the counts change every 2 ms, so
the cadence is 20 ms. One launch is held 300 ms, and the passes are counted in the second after
the held pass:

| child | hold | guard | passes in that second |
|---|---|---|---|
| `a-hold-sleep` | sleeping | CPU (as built) | 49 (predicted 25-80) |
| `a-hold-spin` | spinning | CPU (as built) | 0 (predicted 0) |
| `a-hold-sleep-wall` (control) | sleeping | wall (the old code) | 0 (predicted 0) |

- **The first run.** The spin child failed, and on a debug rerun the control too: the harness
  started its window one pass late. Debug prints in the agent showed the guard at 1.2 s in both.
  The harness was fixed and the predictions were kept. Three reruns gave 49 / 0 / 0 each time.
- **Other suites.** The record-stream suites pass 25 of 25. The other GPU suites pass 82 of 82.

**G2.** The patched PTX of the four timed probes is byte-identical on S7 and S8 (`g2-s8.txt`).
The CUTLASS override, made from that PTX with `.version 9.2` as in `mbench`, applies to both.

## Timed (`analysis-s8.txt`)

- **Setup.**
  - Frozen builds: S7 (agent 491220e4, server ed74953b) and S8 (agent 98a51984, server 4d35a8e0).
  - The probe: 1534 (`mo1534_<cell>`) with a consumer.
  - Two passes, all 156 processes VALID: right build, rc 0, csg's override, every accounting
    identity. All 312 clock lines of the two passes fixed.
- **Medians** below are pass 1 / pass 2. Lower is better.

| cell (metric) | S7 (m7) | S7 again (ma7) | S8 (m8) | S8 - S7 | resolution (A/A) | reading |
|---|---|---|---|---|---|---|
| csg (ms) | 1,049.23 / 1,052.36 | 1,050.53 / 1,052.69 | 1,052.82 / 1,053.42 | +3.59 / +1.07 | 1.30 / 0.34 | beyond, while delivering |
| hot (Region-ms) | 1,727.53 / 1,727.37 | 1,726.93 / 1,727.45 | 1,728.16 / 1,727.55 | +0.64 / +0.18 | 0.60 / 0.08 | **beyond: regression by the rule** |
| lud (ms) | 59.39 / 59.38 | 59.38 / 59.33 | 59.36 / 59.43 | -0.03 / +0.05 | 0.01 / 0.05 | within |
| tg (µs per token) | 16,553.7 / 16,575.1 | 16,561.0 / 16,591.4 | 16,571.1 / 16,533.2 | +17.5 / -41.9 | 7.3 / 16.3 (and spreads to 10.9) | within |

| cell | records per process, S7 | records per process, S8 | DELIVERIES S7 / S8 |
|---|---|---|---|
| csg | 32,768 | **5,637,632-5,895,205** (of 5,963,776 attempts) | 6 / 178-186 |
| hot | 32,768 | 32,768 | 10 / 16 |
| lud | 32,768 | 32,768 | 6 / 6 |
| tg | 62.42-62.55 million | 62.19-62.23 million | 2,115-2,133 / 2,110 |

**Statements.**
1. **csg delivers mid-run: yes.** Every S8 process delivered 5.6-5.9 million records (S7 32,768).
   - The price: +3.6 / +1.1 ms per run (0.34% / 0.10%).
   - That is 6-20 µs for each of the about 175 extra buffers.
2. **hot.** Its records equal S7's, as predicted (A3). Its region was slower beyond resolution in
   both passes.
3. **lud and tg:** within resolution.
4. **Regression: yes (hot).** S8 is not kept as built.

## Open

- **Where hot's +0.2-0.6 ms comes from: not found** (amendment A4, `analysis-c.txt`).
  - **Not the extra passes**, read from data already taken. S8's extra passes (16 against 10 per
    run) follow the held call. That call returns with the application's `cudaMemcpy`, and
    `Region-ms` is printed right after that copy, so the passes fall after the region.
  - **Not the passes before the region.** In G1 passes 1-4 were placed by the 200 ms base
    cadence; the guard was 0.1-0.8 ms there, so counting CPU time does not move them.
  - **Not shown as a build-level shift.** Identical PTX has timed differently between agent builds
    before (S6 on ppk, S5 on tg). The control ran hot with the empty probe, where the changed code
    never runs, on both frozen builds, 5 processes per item per pass. S8 - S7 was +0.13 / -0.20 ms
    against an A/A of 0.34 / 0.31: within, with opposite signs.
  - **The cause stays open.** A per-pass timeline against the region's start and end, on both
    builds with 1534, would be the next measurement. Statement 4 and the verdict are unchanged.
  - Aside: 1534 with a consumer costs hot about 5 ms of its 1,722 ms region on both builds.
- **Not built (findings, not fixed per finding).**
  - **A:** the agent's own launches go through bpftime's launch replacement and, at each
    kernel's first launch, can meet `load_substitution_mutex`.
    - Observed on a stack: 1534's switch kernel only (D1).
    - Read from the code path (the early path), not observed: 1534's scan kernel, 1531's
      set-up kernels (G1 timed that set-up at 3.68 s on csg, without a stack) and 1533's count
      and rows kernels (S7).
    - Bypassing the replacement for agent kernels would remove the wait itself.
  - **hot:** a pass with no launch.
  - **The rate:** the period.
- **P12's statement needs correcting.** It says passes are "at least 4 x the last pass's CPU work
  apart" (from rec-e2e's README). On tg the guard is not what spaces them: the 5 ms period is.

## Files

- **Rules and analyses:** `RULES-s8.md`, `analysis-d1.txt` (D1, D2, lud), `analysis-s8.txt`,
  `analysis-c.txt` (A4's control), `g2-s8.txt`.
- **`scripts/`:**
  - `run_s8.sh` and `passes_s8.sh`: diagnostic runs;
  - `run_s8t.sh` and `passes_s8t.sh`: timed runs;
  - `analyze_s8.py`;
  - `diag-s8.patch`: the diagnostic agent, final form.
- **`out/`:** driver logs. The diagnostic directories hold the watchdog samples and the gdb
  stacks.
- **`runs/`:** the pass log and every D2 per-pass line.
