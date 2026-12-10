# Step S10: the agent's own launches skip the launch hook (2026-12-10)

## Scope cuts first

- **CUTLASS only.** S10 removes the wait that kept 1534's passes away from CUTLASS (csg).
  - **hotspot's held pass is untouched.** The wait there is libcuda's lock, held by the
    application's `cudaMemcpy` through the region (S8's D1). hotspot still delivers one buffer per
    run, as predicted.
  - **lud stays silent:** its 60 ms region is shorter than the 200 ms idle cadence.
  - **The rate (P12) is unchanged:** on tg the 5 ms period binds.
- **The test covers the wrapper, not every call site.** G1's test holds the mutex for one kernel
  launched through the wrapper. A gate shows that every agent launch in `runtime/src/bpf_map/gpu`
  uses that wrapper.
  - The timed csg runs also exercise 1534's two sites.
  - 1531's and 1533's sites were never run with the mutex held; only their suites ran them.
- **Statement 1's bound was not measured.** The rules name the one way the goal could fail: a pass
  landing in the driver's load of the patched image is charged up to 4 times that load's length.
  That length is unknown (the log's stamps are one second apart). The goal held anyway.
- **S8's open question stays open.** S8 is reverted (bpftime 21e5b4823). Why S8 made hotspot
  0.01-0.04% slower was not found, and S10 does not explain it.
- **Effort and review.** The step ran at the session's effort. The rules were reviewed once before
  any code, and the review's points went into them. The code had no independent review.

**The step.** It builds finding A of S8 as a step of its own, on the user's word of 12-10
("按建议做": revert S8 by its rule, then this step, rules first). Rules: `RULES-s10.md`, written
before any code and revised once after the review, still before any code. Records of G1, G2, the
pre-check and the reading are appended there.

## What was wrong

S8's diagnosis (`gpu/s8-pass-sched-20261210`, D1) found the following on CUTLASS:
- The first pass of 记录流(1534)'s drain thread launched its switch kernel. The driver accepted
  it.
- bpftime's `cuLaunchKernel` replacement then checked whether the kernel runs probed code
  (`note_launch_if_probed` → `runs_probed_code`). For a kernel not yet in its cache, that check
  takes `load_substitution_mutex`.
- The application's thread held that mutex for 3.5 s while bpftime patched and compiled
  CUTLASS's fatbin.
- The pass guard (no pass before `last pass + 4 x work`, work measured as wall time) then put the
  next pass past the run's end. csg delivered one buffer of 32,768 records per run, and the stream
  refused the other 5.9 million attempts.

The agent's kernels come from modules the agent loads itself (`cuModuleLoadData`), never from a
substituted library. The check is therefore always false for them, and the replacement's work
never changes what they run.

## What was built (bpftime 92d68ce8c, on the revert 21e5b4823)

- **The wrapper.** `probed_launch_activity` gets `agent_launch_depth()` and `agent_launch_scope`
  (a per-thread depth, beside the existing `agent_sync_scope`), and the wrapper `agent_launch(...)`,
  which calls `cuLaunchKernel` inside the scope.
- **The hook.** The `cuLaunchKernel` replacement hands a launch made under the scope to the
  original before any other step.
- **The sites.** All seven agent launches use the wrapper:
  - 1534's switch and scan kernels;
  - the snapshot kernel shared by 求和数组(1531) and 每线程数组(1532), at its set-up and at each
    delivery;
  - 设备哈希表(1533)'s count, rows and snapshot helpers.

  Gate: `grep -rn 'cuLaunchKernel(' runtime/src/bpf_map/gpu` finds nothing.
- **What every application launch pays:** one thread-local load more.
- **What does not change:** the guard (wall time, as S7), the cadences, the PTX.
- **Docs.** `CLAUDE.md` has the rule as one line; the detail is in
  `attach/nv_attach_impl/README.md`.

**G1** (`out/g1/`). The new case "An agent launch does not wait in the launch hook for a fatbin
load" runs two children. Each installs the hook (`nv_attach_impl(true)`) and holds
`load_substitution_mutex` for 1,000 ms. Meanwhile a second thread makes a kernel's first launch:

| child | launch | returned at | predicted |
|---|---|---|---|
| `hook-agent` | through `agent_launch` | 1 ms (rc 0, the kernel completed) | during the hold |
| `hook-control` | plain `cuLaunchKernel` (the path before S10) | 1,000 ms, at the release (rc 0) | not before 500 ms |

The other suites:
- record-stream device and CPU suites: 25 of 25 pass;
- the other GPU suites: 81 of 81 pass, and `[cuda-no-device]` (run alone afterwards) 1 of 1:
  82 of 82, the same set as S8's count;
- `bpftime_nv_attach_tests`: 112 of 113 pass. The failure is `[ptx-failure]`, which has failed
  since before S2.

**G2** (`g2-s10.txt`). The patched PTX of the four timed probes is byte-identical on S7 and S10,
so S8's CUTLASS override applies to both.

## Timed (`analysis-s10.txt`)

**Setup.**
- Frozen builds: S7 (agent 491220e4, server ed74953b) and S10 (`builds/s10-92d68ce8c`, agent
  f9a68152, server 2a02df2e).
- The probe: 1534 (`mo1534_<cell>`) with a consumer, as in S8.
- hotspot's empty probe (e7, ea7, e10) was registered in the rules before the runs.
- Two passes, 93 of 93 units VALID in each: right build, rc 0, csg's override, every accounting
  identity. All 372 clock lines are fixed (cpu5 1728000, GPU 1020000000).
- Medians are pass 1 / pass 2. Lower is better.

| cell (metric) | S7 (m7) | S7 again (ma7) | S10 (m10) | S10 - S7 | resolution (A/A) | reading |
|---|---|---|---|---|---|---|
| csg (ms) | 1,046.80 / 1,046.83 | 1,046.04 / 1,045.38 | 1,049.47 / 1,049.42 | +2.66 / +2.59 | 0.77 / 1.45 | beyond, while delivering |
| hot (Region-ms) | 1,729.44 / 1,728.93 | 1,728.91 / 1,728.26 | 1,729.03 / 1,729.40 | -0.41 / +0.46 | 0.53 / 0.67 | within |
| hot, empty probe (Region-ms) | 1,724.94 / 1,725.57 | 1,724.74 / 1,724.65 | 1,725.32 / 1,724.37 | +0.38 / -1.20 | 0.20 / 0.93 | within |
| lud (ms) | 59.45 / 59.40 | 59.40 / 59.52 | 59.45 / 59.30 | +0.00 / -0.10 | 0.05 / 0.12 | within |
| tg (µs per token) | 16,596.1 / 16,582.2 | 16,555.8 / 16,572.5 | 16,563.2 / 16,567.4 | -32.9 / -14.8 | 40.3 / 12.6 (spreads included) | within |

| cell | records per process, S7 | records per process, S10 | DELIVERIES S7 / S10 |
|---|---|---|---|
| csg | 32,768 | **5,669,083-5,824,320** (of 5,963,776 attempts) | 6 / 196-201 |
| hot | 32,768 | 32,768 | 10 / 10 |
| lud | 32,768 | 32,768 | 6 / 6 |
| tg | 62.36-62.49 million | 62.46-62.49 million | 2,119-2,196 / 2,120-2,140 |

**Statements.**
1. **csg delivers mid-run: yes.** Every process of both passes delivered 5.67-5.82 million
   records (S7: 32,768). That is 95-98% of the probe's attempts, against 0.5% on S7.
2. **hot unchanged: yes.** Records 32,768 and DELIVERIES 10 in every process, as predicted. The
   region is within resolution.
3. **lud and tg unchanged: yes.** lud's records and DELIVERIES equal S7's.
4. **Regression: none. S10 is kept.**

**The price on csg.**
- csg is slower by +2.66 / +2.59 ms per run (0.25% of the 1,047 ms metric). The rule reads that
  as the price of the deliveries S10 adds.
- Per added delivery that is about 13-14 µs (about 193 more per run).
- S8 had paid +3.59 / +1.07 ms for 172-180 more deliveries and 5.64-5.90 million records.
- S10 makes more DELIVERIES per run than S8 (196-201 against 178-186, 10-23 more). Passes during
  the 3.5 s load, at the 200 ms idle cadence, would account for about 17; this was not checked
  pass by pass.

## Open

- **hot:** a pass that needs no launch (the CPU reading the stream, or a resident reader kernel)
  would be a design change of 1534. That is the user's call, as in S8.
- **The rate (P12):** a shorter period than 5 ms is a cost trade-off: the user's call.
- **S8's hot difference:** the cause was not found. S8 is reverted, so it no longer applies to the
  branch.
- **The guard's measure: code and design disagree again.** The agent's header (and DESIGN 4.7) say
  "four times the last pass's CPU work"; since the revert the code measures the pass's wall time,
  so a launch call held by a lock counts as work. S10 removes the one hold seen in bpftime's own
  code; a hold inside the driver (hotspot's) is still counted. Whether the header or the code is
  right is the user's call.

## Files

- `RULES-s10.md`: the rules with the G1, G2, pre-check and reading records.
- `analysis-s10.txt`: the reading.
- `g2-s10.txt`: the PTX comparison.
- `scripts/`: `run_s10.sh`, `passes_s10.sh`, `analyze_s10.py`.
- `out/`:
  - `s10-g2-*`, `s10-pre-*`, `s10-p1-*`, `s10-p2-*`: driver logs and per-unit outputs. The
    `run-*` links point to `bpftime-gpu-work/runs/`, which is not in this repository.
  - `g1/`: the suite logs.
