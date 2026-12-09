# Rules: step S6, 1534's refusal inline, its counters one word per SM (2026-12-10)

Written 12-10 00:25, before any code of this step. G0 ran first; its outcome is at the end.

The user decided 12-09 ("做 S6", after S3) to build plan step S6
(`gpu/opt-plan-20261207/PLAN.md`, section 4). Its check K6 (`gpu/opt-checks-20261207`) passed by
its rule:
- inlining is cheaper on tg;
- the per-SM counter is cheaper in both cells.

## What is built (on `proto/map-model-70f7bc1f`, from 6fb19426b = S3)

1. **The refusal inline.** Every helper-25 call the routing pass makes an emit call
   (`rec_output`) gets, before the call, the emit function's hint (W1) as inline code. All of
   its immediates are taken from `gpu_recstream_layout.h`, and the cap is the value `make_geom`
   gets.
   - It does one `ld.relaxed.gpu.global.b64` of the reservation word at `base + WORD_OFF`.
   - **Closed** (`W_CLOSED`) is tested first, as `emit` tests it: one count on the CLOSED row,
     and the call's result `RET_EAGAIN`.
   - **Otherwise, full** (`count_of(word) >= CAP`): one count on the FULL row, and `RET_ENOSPC`.
   - **Otherwise** the emit call, unchanged; `emit` keeps its own hint.

   The count is `red.relaxed.gpu.global.add.u64 … 1` at
   `counter_offset(row, counter_shard_sm(%smid))`.
2. **The counters, one word per SM group.**
   - A new header helper, `counter_shard_sm(smid) = counter_shard(smid, 0)`, is the first of the
     32 slots of the SM's group.
   - `recstream.cu`'s `count_row` uses it. That function counts FULL and CLOSED for `emit`, and
     SIZE, ALIGN and NORING for `__bpftime_recstream_count`; the last three move too, unmeasured.
   - The trampoline's UNROUTED count keeps its (SM, lane) slot, because a new trampoline would
     change every module.
   - The reader kernel already sums the 32 slots of each group, and the host sums the groups. So
     no reader or CPU-side code changes, and the layout fingerprint stays.
   - **Not K6's rung.** `inlsm` counted on word `smid & 7`, eight adjacent words of the row. S6
     counts on words 256 B apart, so the bound is a comparison, not an identity.
3. **A control build.** `BPFTIME_RECSTREAM_FAULT=3` (`count_row` on the (SM, lane) slot) becomes
   one more harness variant in `recstream/Makefile`, for the tests only.
4. **Regenerated:** `recstream_ptx.h` and `recstream_test_ptx.h`
   (`make -C attach/nv_attach_impl/recstream`, clang++-16).
5. **Documentation.** The comments on the counter rows and on F1/F2 in the layout header and in
   `recstream.cu`.

## Gates, in order, before any timed run

- **G0 (toolchain).** `make -B -C attach/nv_attach_impl/recstream` on the unchanged sources must
  give both checked-in headers byte for byte. If not, stop.
- **G1 (tests).**
  - **`[recstream-routing]`, PTX text.**
    - An emit site gets the inline refusal, with the word's offset, the closed bit, the count
      shift, the cap, the two row offsets, the per-SM slot and both returns.
    - The emit call stays behind a branch.
    - Count sites (SIZE, ALIGN, NORING) are unchanged.
    - Two emit sites in one function get distinct labels.
  - **The writer harness (`[gpu-recstream-device]`).**
    - A new check: in every configuration that counts at the hint, every FULL and CLOSED count
      lies on the first word of an SM group.
    - A new control `ctl3` (the FAULT=3 build on `w-over`'s configuration) must fail that check.
      It must show only that violation; the identity still holds.
  - **The routed probe on the GPU (`[gpu-recstream-device]`, new child configurations).** The
    probe is `REC_ROUTED_PROBE`: an emit call, an unrouted call and a size refusal. Its threads
    are n = 512, all full warps.

    | configuration | word preset | required |
    |---|---|---|
    | `routed-full` | count = CAP | every emit attempt refused inline: FULL = n exactly, no word add, all returns `RET_ENOSPC` |
    | `routed-closed` | closed | CLOSED = n exactly, no word add, all `RET_EAGAIN` |
    | `routed-closed-full` | closed, count >= CAP | CLOSED = n, FULL = 0 (closed is tested first) |
    | `routed-race` | open, CAP = 64 | adds + FULL + CLOSED = n; OK returns = CAP; the CAP slots whole and unique; FULL > 0 |

    In all four:
    - FULL, CLOSED and SIZE counts lie only on the first words of SM groups;
    - SIZE = n;
    - UNROUTED = n, on any slot (the trampoline's).

    The existing `routed` configuration keeps its checks.
  - **Controls on the routed text.** Each is run on the configurations named, with its predicted
    outcome:

    | control | change | predicted outcome |
    |---|---|---|
    | `ctl-nocount` | the inline add deleted | `routed-full`: FULL = 0, not n. This also shows the call is skipped, since `emit`'s own hint would count n. `routed-closed`: CLOSED = 0 |
    | `ctl-rows` | the two row offsets swapped | `routed-full`: FULL = 0, CLOSED = n. `routed-closed`: CLOSED = 0, FULL = n |
    | `ctl-lane` | `%laneid` added to the inline slot | `routed-full`: 496 of 512 FULL counts off the first words (lane 0 of each of the 16 warps cannot show it); totals right |

    Each control must fail its configurations exactly as predicted.
  - **Existing suites.**
    - `[recstream-layout]`, `[recstream-routing]` and `[gpu-recstream-cpu]` pass on the
      regenerated headers.
    - The whole of `[gpu-recstream-device]` passes, controls included. Every harness variant's
      text changes.
    - nv_attach tests pass, except `[ptx-failure]`.
    - The other runtime GPU suites pass, as at S3.
- **G2 (static, on dumps of both builds).**
  - (a) The empty probes' patched PTX (`empty_ludi`, `empty_tgk`, `empty_ropek`) is
    byte-identical on S3 and S6.
  - (b) In S6's `mo1534` (ludi, tg), the probe function's SASS holds the inline refusal:
    - one strong 64-bit load before the call;
    - the warp-combined add (`VOTEU.ANY`, `UFLO`, `UPOPC`, one `RED` per warp), as K6's
      `inlsm`;
    - a branch around the call.

    lud's bound is almost all the combined add. If it is absent, stop before timing.
  - (c) fsel with `mo1534` (`mbench/bpf/mo1534_fsel.bpf.o`): `l2SelectMinK` has no fewer blocks
    per SM on S6 than on S3 (driver calculator, 128-thread blocks). If it has fewer, stop and
    report.
  - **Reported:** registers, stack and spills of every dumped probed kernel, on both builds.
- **G3 (every 1534 run, from `rec.json`).**
  - ATTEMPTS = RESERVED + OPEN + every DROP word (DROP_EXIT_QUEUE_FULL aside).
  - RESERVED = ENQUEUED + PENDING + LOST_PENDING_AT_EXIT + DROP_EXIT_QUEUE_FULL.
  - FAULTS = 0 and UNACCOUNTED_MAX = 0.
  - ATTEMPTS:
    - ludi: the executions, 176,865,280 per run;
    - tg and ppk: equal on both builds within a pass.

## Builds

- **The S3 baseline** is the frozen `builds/s3-6fb19426b` (agent 3abb12aa…, server 5747c3a7…).
- **The S6 build.** It is built in `build-cuda` (agent, server, nv_attach tests, runtime tests)
  and frozen to `builds/s6-<sha>/`. The runner logs both builds' md5s before every unit.

## Timed passes (after G1-G3)

- **Cells:**

  | cell | workload | probes | consumer | per item per pass | value |
  |---|---|---|---|---|---|
  | ludi | Rodinia `lud -s 2048`, EAGER loading, `lud_internal` | `optck/bpf/{empty,mo1534}_ludi` | none: drain 0 ("absent", as K6) | 10 processes | ms per run |
  | tg | llama-bench `-p 0 -n 128 -r 5`, `mul_mat_vec_q` | `optck/bpf/{empty,mo1534}_tgk` | absent, as K6 | 1 process | µs per token, 1e6 / median of samples 3-5 |
  | ppk | llama-bench `-p 512 -n 0 -r 5`, RoPE-K | `srec/bpf/empty_ropek`; a lane-0 1534 probe (`pt_srec.bpf.c`, REC_WARP, 32-B records, no check counters, built here) | the loader drains, `PT_DRAIN_US=10000`, as srec part 1 | 1 process | µs per token |

  - **Why ppk.** It is the kept-path cell. In srec part 1 (with check counters) it kept 72.7% of
    its attempts. Every kept attempt now reads the word twice (inline, then `emit`'s hint), and
    the refusing cells cannot show that cost. `pre` reports its kept share; the rule reads it
    whatever it is.
  - **The runner.** 1534 runs use `pt_loader_srec` from `proto/srec`, with `PT_REC_SZ` 8 (ludi,
    tg) or 32 (ppk). tg and ppk use the driver's default loading; ludi uses EAGER.
- **Items per cell:**
  - `e3`, `ea3`: the empty probe on S3, twice (the A/A pair);
  - `e6`: the empty probe on S6;
  - `m3`, `m6`: the cell's 1534 probe on S3 and on S6.
- **Passes.**
  - `dump`: untimed, for G2.
  - `pre`: untimed, one run per item, for validity and ppk's kept share.
  - `p1` and `p2`: timed, each running ludi, tg and ppk.

  The order is shuffled by the pass label. Clocks are checked before every unit, and every unit
  runs under the GPU lock and `timeout`.
- **Validity:**
  - rc 0;
  - the right md5s;
  - no override and no dump lines;
  - the routing log of the 1534 items: one emit call, none left;
  - G3.

## Reading (committed now)

- **Cost of 1534 on a build:** `m - e`, in ms (ludi) or µs per token (tg, ppk). Shares are a % of
  `m3 - e3`.
- **Resolution, per cell and pass:** the largest of
  - `|e3 - ea3|`;
  - `e3`'s pass shift;
  - the pass shifts of the two items compared;
  - for tg and ppk also the spread of samples 3-5 (µs per token) of the two items.

  "Beyond" means it exceeds the resolution in both passes, with the same sign.
- **Statements:**
  1. **The empty probes unchanged:** `e6 - e3` within resolution, besides G2 (a).
  2. **S6 gains on the refusing cells:** `m6` below `m3` beyond resolution in ludi or tg, read per
     cell.
  3. **The kept path:** ppk's `m6 - m3`, reported.
  4. **No regression:** on no cell (ludi, tg, ppk) is `m6` above `m3` beyond resolution. A
     regression stops the step: S6 is not kept as built, and the user is told.
- **The plan's bounds (K6 `inlsm`, on the 12-06 build, word `smid & 7`), set beside the
  results:**
  - ludi: 5.22 ms, 41% of 1534's cost, nearly all from the per-SM counter;
  - tg: 297-344 µs per token (17-20%).

  A gain below its bound is reported. It is not a reason to revert.

## Not concluded here

- 1534 at other rates and record sizes.
- The SIZE, ALIGN and NORING rows' per-SM move (not timed).
- The acceptance of section 5 of the plan.

## G0 outcome (written 12-10 00:25, before any change)

**G0 passes.**
- `make -B -C attach/nv_attach_impl/recstream`, with clang++-16 (the Makefile's default), on the
  unchanged sources rewrote `recstream_ptx.h` (md5 2252071a…) and `recstream_test_ptx.h`
  (e7b6b266…).
- Both are byte-identical to the committed files, and git shows no change, including the
  intermediate `.ptx` files.
- The first plain `make` did nothing (the headers were newer than their sources). Only the
  forced run counts.

## Amendment R1 (written 12-10 00:26, before any test of S6 ran)

- **`routed-race` runs 16,384 threads, not 512.** With 512 threads and a CAP of 64, every warp's
  inline load could come before any reservation add, so "FULL > 0" could fail by chance. 16,384
  threads keep refusing at the hint for long after the word fills. The other configurations keep
  n = 512, and so do the controls' predictions.
- **How the controls are run.** Each control is a configuration of its own: `routed-full-ctl-*`
  and `routed-closed-ctl-*`. Its child exits 0 only if the outcome is exactly the predicted one;
  the outcomes are those of the table above.

## G1 outcome and the S6 freeze (written 12-10 00:36, before `dump`)

- **G1 passes.**
  - `[recstream-routing]`: 6 cases, 180 assertions. That includes the new inline-text case and
    ptxas on the routed modules.
  - `[recstream-layout]`: 9 cases.
  - `[gpu-recstream-device]`: all 14 cases, 825 assertions.
- **The routed configurations, as required:**
  - `routed-full`: FULL = 512, no add, all ENOSPC.
  - `routed-closed` and `routed-closed-full`: CLOSED = 512, FULL = 0, all EAGAIN.
  - `routed-race`: 8,448 adds + 7,936 FULL = 16,384 attempts, 64 OK, 64 whole records.
  - In all four, nothing lies off the SM group's word, SIZE = n, and UNROUTED = n.
- **Every control failed exactly as predicted:**
  - nocount: FULL or CLOSED = 0, all returns as before.
  - rows: the count on the other row.
  - lane: 496 of 512 counts off the word.
- **`ctl3`** showed one violation only: 11,904 hint counts off the SM group's word. That is
  12,288 × 31/32, every lane but lane 0 of each warp.
- **Other suites.**
  - nv_attach tests: 107 of 108 pass. `[ptx-failure]` fails, as before.
  - `[gpu-recstream-cpu]` and the other runtime GPU suites pass, `[gpu-tl-byvalue]` included.
- **S6 is committed** on `proto/map-model-70f7bc1f` as 9fea623f1.
- **The S6 freeze.** It is in `builds/s6-9fea623f1`: agent md5 95f0ee5a6a847df9b59db582cabe20c2,
  server 35ec1f7f635e76a0cffc3f6caa3aa296.

Next: `dump`, then G2.

## G2 outcome (written 12-10 00:50, before `pre`)

`g2-s6.txt`. The dumps are from `out-s6-dump.log`: 14 units, all rc 0. Each 1534 module logged
one emit call, no count call and nothing left to the trampoline.

- **(a) passes.** `empty_ludi`, `empty_tgk` and `empty_ropek` are byte-identical on S3 and S6.
- **(b) passes, on ludi and tg.** The probed kernel's SASS on S6, against S3, has:
  - one more `LDG.E.64.STRONG.GPU` (the inline hint);
  - `VOTEU.ANY`, `UFLO.U32` and `UPOPC` (0 → 1 each);
  - one more `RED.E.ADD.64.STRONG.GPU`, executed by one lane per warp;
  - `BRA`, `RET` and the emit `CALL`, still there.

  The ppk probe and fsel show the same additions.
- **(c) passes.** `l2SelectMinK` with `mo1534` has 48 registers and 10 blocks per SM on both builds.
- **Registers and stack.** They are unchanged on every dumped kernel:
  - ludi: 34 registers, 592 B;
  - tg: 56 registers, 592 B;
  - ppk RoPE: 24 registers, 592 B;
  - fsel: 48 registers, 592 B.
- **A fix to the checker, not to the rule.** The first run of `g2_s6.py` looked for the probe
  function as a SASS section of its own and found none. cuobjdump gives no device function a
  section of its own: the probe function and `emit` are subroutines inside the probed kernel's
  section. The checker now compares that section between S3 and S6. The criterion is unchanged.
- **`emit`'s own counts.** Its F1 and F2 adds, on the SM group's word now, are not
  warp-combined in SASS: `VOTEU` rose by the inline one only. Only the inline add is combined.

Next: `pre`, then `p1`, `p2`.

## Pre-check outcome (written 12-10 00:58, before `p1`)

`s6-pre-20261210-005004`: all 15 units were rc 0, with the right builds and no override.
- Every 1534 unit logged one emit call and none left, and G3 held in each.
- ATTEMPTS:
  - ludi: 176,865,280 on both builds;
  - tg (`-r 1`): 3,161,849,856 on both;
  - ppk (`-r 1`): 720,896 on both.
- `analyze_s6.py` marks tg and ppk "no metric" here, because `-r 1` gives one sample, and calls
  the pass INVALID for too few runs. Both are by design for `pre`.

**ppk's kept share differs between the builds in this one run each:**
- S3: 163,840 of 720,896 attempts kept (22.7%), 191 deliveries;
- S6: 393,216 kept (54.5%), 155 deliveries.

The kept share depends on when the consumer's passes run, and it is not fixed by the probe. The
rule stands as written: ppk's `m6 - m3` is read as it comes. The timed passes report the kept
share of every ppk unit beside it, and a cost read on unequal kept work is called that.

Descriptive only (one run each; the rules do not read these):

| cell | empty | `m3` | `m6` |
|---|---|---|---|
| ludi (ms) | about 52.95 | 66.01 | 59.54 |
| tg (tokens/s) | about 66.1 | 60.04 | 61.09 |
| ppk (tokens/s) | about 2431-2446 | 2359.7 | 2362.2 |

No rule changes. Next: `p1`, `p2`.
