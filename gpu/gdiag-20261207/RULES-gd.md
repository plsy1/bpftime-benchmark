# Rules: diagnoses G1 and G2 (2026-12-07)

Written before any run of this round. These are the diagnoses of the optimization plan
(`gpu/opt-plan-20261207/PLAN.md`, section 3). They are diagnoses, not checks: no fix is
proposed until one is settled, and S8 decides afterwards.

- **G1 (P11):** 记录流(1534) delivers nothing mid-run on hot and CUTLASS.
- **G2 (P14):** 每线程数组(1532) costs fsel 3.3-3.4%.

## Setup

- **Board:** as for the K checks.
  - cpu5 runs at 1,728,000 kHz and the GPU at 1,020 MHz. EMC is taken as it is at the pass start.
  - The clocks are checked before every unit, and the driver stops if they change.
  - The GPU lock is held with `flock -o`, and every run is bounded by `timeout`.
- **Timed runs** use the measurement build, `bpftime-proto-70f7/build-cuda` at 9cbfc34e1. The
  md5 of the agent is d1e0aefc..., and of the server c747c3f8....
- **Diagnostic agent** (`shadow/`, untimed runs only):
  - **Source:** 9cbfc34e1 plus `diag.patch`, with every addition marked "DIAGNOSIS ONLY".
  - **Environment switches:**
    - `BPFTIME_GPU_DIAG_TRACE=1` writes one line per 1534 pass and one line per 1531/1532
      delivery.
    - `BPFTIME_GPU_REC_PLAIN_PRIORITY` creates 1534's pass stream with `cuStreamCreate`
      instead of at the greatest priority.
  - **When each 1534 line is written:** after `consume` has added its time to `work_ns`. The
    line is never written inside the intervals that the schedule's guard
    (`last_pass + 4 x work_ns`) counts.
  - **Build:**
    - Before patching, a no-op build kept both md5s.
    - The patched agent was built in `build-cuda` and copied out. The server is the original
      (`orig/`).
    - The source was then restored and rebuilt. Both md5s equal the values above, and
      `git status` is clean.
- **Driver:** `run_gd.sh`, a copy of `../mbench/run_mb.sh`.
  - Cells, inputs, probe objects and CUTLASS's version-line overrides come from `../mbench`
    unchanged.
  - Output goes to `out/gd-PASS-*`; the runs are in `runs/gd-*`.
  - Item suffix `+d` uses the diagnostic agent with the trace on.

## G1: why 1534 delivers nothing mid-run on hot and CUTLASS

**Runs.** Pass `g1`, untimed, 2 processes per item: hot and csg, each with `mo1534+d` (with a
consumer), `mo1534-pp+d` (the same at plain priority) and `mo1531+d`.

**Valid only if:**
- rc is 0;
- csg has one PTX override per run;
- ATTEMPTS = the probe's executions (hot 946,688,000; csg 5,963,776);
- the 12-03 identities hold: every attempt is in exactly one status term, and
  enqueued = consumed = received.

**The symptom must be reproduced.** `mo1534+d` reproduces P11 if a run delivers at most 65,536
records and its DELIVERIES are at most twice 12-03's (hot 10, csg 6). If no valid `mo1534+d` run
reproduces it, G1 is reported as "not reproduced under the trace" and nothing more is concluded.

**Reading**, per run, from the `rec diag` lines. Each mid-run pass (not `exit`) has four parts:
- **call:** the time inside `cuLaunchKernel` for the switch kernel and the scan kernel;
- **wait:** from the launch call's return until the query found the pass done;
- **consume;**
- **idle:** from the end of consume until the next pass's launch.

The four parts summed over a run's mid-run passes cover the time from the first launch to the
exit passes. That time is set beside the run's region time.

The term holding more than half of that time names the mechanism:
- **(a) call:** the pass's launch is held in the driver.
- **(b) wait:** the pass kernel runs only after the application's queued kernels.
  - A pass whose sync count at done exceeds its count at launch, with no other pass between,
    has waited for an application synchronization.
  - The probed-launch counts at launch and at done are reported.
- **(c) idle:** the agent's own schedule. The due-time term that set the next launch is
  reported: guard 4 x work, base 20/200 ms, record timer, rescan, or sync.
- **No term above half:** each share is reported, and no mechanism is named.

**1531 on the same cell.** For each delivery (`map diag` lines), the launch and wait are
reported beside 1534's call and wait.

**Second stage (`mo1534-pp`), read per cell.** The pass stream's priority is named as part of
the mechanism on a cell only if both of these hold:
- (b) holds for `mo1534+d` on that cell;
- `mo1534-pp+d`'s median wait is under half of `mo1534+d`'s.

hot and csg are concluded separately.

**Not concluded:**
- any fix;
- cells other than hot and csg;
- any time cost (these runs are not timed comparisons, and the trace runs on the agent's
  thread).

## G2: whether 1532's deliveries cost fsel its 3.3-3.4%

**Timed passes** `t1` and `t2`, with the measurement build:
- fsel items `empty`, `empty-aa`, `mo1532` and `mo1532-hold`;
- 5 processes per item per pass, all units of a pass shuffled;
- the value is the region time in ms from fsel's own timer (`MB-METRIC`), as on 12-03.

`mo1532-hold` sets these three in the victim's environment, so 1532's mid-run deliveries are
held off:
- `BPFTIME_GPU_DELIVERY_PERTHREAD_BUSY_MS` = 3,600,000;
- `BPFTIME_GPU_DELIVERY_PERTHREAD_IDLE_MS` = 3,600,000;
- `BPFTIME_GPU_DELIVERY_SYNC_GAP_MS` = 3,600,000.

The delivery set-up (`prepare_locked`) still runs on the first wake. Its µs is read from the
exit summary.

**Untimed pass** `g2`, one process each: `mo1532+d` and `mo1532-hold+d`, giving every
delivery's launch, wait and copy.

**Valid only if:**
- rc is 0;
- the region metric is present;
- 1532's value sum = 4,456,448 (the probe's executions) with no failed lookup;
- for `mo1532-hold`, 1532's exit summary shows one delivery (the exit delivery). A hold run with
  more is invalid.

**Reading.**
- Medians per item per pass.
- **Resolution** per pass is the larger of the A/A pair (`empty` - `empty-aa`) and empty's pass
  shift.
- **added** = `mo1532 - empty`; **held** = `mo1532-hold - empty`; **delivery part** =
  `mo1532 - mo1532-hold`.

**Outcomes (both passes must agree):**
- **"The deliveries explain P14":** the delivery part is beyond resolution and at least 2/3 of
  added. The `g2` lines then say which part of a delivery reaches the application (launch,
  wait or copy), reported only.
- **"The deliveries are part of P14":** the delivery part is beyond resolution but under 2/3 of
  added. Both parts are reported.
- **"Not the deliveries":** the delivery part is within resolution. The cost is then on the
  probe's side in the kernel, and the next step is a PTX-override check, not S8.
- **Passes disagree:** reported as unsettled.

**Also reported:** deliveries per run, total delivery µs, set-up µs and application syncs (exit
summary).

## Order

1. Pre-check `pre`: one process of every item, untimed, with every validity condition.
2. `g1`.
3. `g2`.
4. `t1`, `t2`.

The diagnostic runs come first, because the timed passes must have the board to themselves.
