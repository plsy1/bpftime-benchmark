# Checks K1-K7 before building (2026-12-07)

The checks of the optimization plan (`gpu/opt-plan-20261207/PLAN.md`, section 3), run after the
user accepted the plan's four recommended decisions ("按推荐来"). Every check is a PTX override of
a probe's patched PTX, as in `gpu/ovr-20261206`. Nothing in bpftime was changed. The build is
`bpftime-proto-70f7/build-cuda` at 9cbfc34e1.

- **Rules:** `RULES-ok.md` was written before any timed run and is kept unchanged here. It holds
  the cells, items, passes, validity rules, decision rules, the rungs' SASS and the pre-check
  outcome. The outcomes are below.
- **Scripts:** in `scripts/`:
  - `pt_ok.bpf.c` and `build_ok.sh`: the two new probes;
  - `make_ok.py`, `gen_ok.sh` and `compile_ok.sh`: the rungs;
  - `forms_ok.py`: the SASS comparison, written to `forms-ludi.txt` and `forms-tgk.txt`;
  - `run_ok.sh` and `passes_ok.sh`: the driver;
  - `analyze_ok.py`: the analysis, written to `analysis-ludi.txt` and `analysis-tg.txt`.
- **Logs:** `out/` holds the dump run (`ok-dumpk-*`), the pre-check (`ok-pre-*`) and the timed
  passes `l1`, `t1`, `l2`, `t2`, each run's output included.
- **Dumps:** `dumpv/` holds the lud dumps of the two new probes only. The other probes' dumps
  are 12-06's, with the same shas, and tg's dumps are 12 MB each.

**Terms.**
- Cell **ludi**: Rodinia `lud -s 2048`, probe on `lud_internal`. 10 processes per item per pass;
  the value is the median of lud's own timer, in ms.
- Cell **tg**: llama-bench `-p 0 -n 128` on TinyLlama Q4_K_M, probe on `mul_mat_vec_q`. One process
  per item per pass; the value is µs per token, from the median tokens/s of samples 3-5.
- **ns per thread**: a difference divided by the kernel's thread executions (lud 176,865,280 per
  run; tg 24,510,464 per token). It is an average over the GPU's parallel threads, not one
  thread's latency.
- **Share**: a difference divided by the map's whole added time.
- **Beyond resolution**: the difference exceeds both the A/A pair and empty's pass shift, in both
  passes, with the same sign.

The map names are 线程本地 map(1530), 求和数组(1531), 设备哈希表(1533) and 记录流(1534).
记录流(1534) is measured without a consumer, as on 12-06, so nearly every attempt is refused.

## Validity and resolution

**Runs.**
- Pre-check: 43 units, all valid. Its semantics checks are in `RULES-ok.md`.
- Timed: lud 2 passes x 21 items x 10 processes, plus tg 2 passes x 22 items. That is 464 runs,
  all VALID with rc 0.
- Clocks did not change: all 928 checks before and after units read cpu5 1,728,000 kHz, GPU
  1,020 MHz and EMC 3,199 MHz.

**Semantics.** Every timed run passed the semantics checks:
- the sums of 1531, of 1531 with lane keys, and of 1533 equal the executions;
- 1530l's check sum is 0, with and without `.reg`;
- 1534's ATTEMPTS equal the executions, and both of its identities hold in all four 1534 forms.

**Resolution.**

| | lud (ms) | tg (µs per token) |
|---|---:|---:|
| A/A (`empty` vs `empty-aa`), pass 1 / pass 2 | 0.063 / 0.088 | 2.96 / 6.18 |
| empty's pass shift | 0.075 | 2.42 |
| largest pass shift of any other item | 0.30 (`o1534-weak`); also `o1531-cgate` 0.25, `o1534-inl` 0.22, `o1531-nogate` 0.21 | 103 (`mo1533`); also `o1534-weak` 76, `base` 48, `mo1534-absent` 47 |

The rule's resolution comes from the empty pair, and some items moved more than that between
passes. The verdicts below note it where a difference is close to these shifts.

## The items (medians, pass 1 / pass 2)

| item | what | lud ms | tg µs per token |
|---|---|---:|---:|
| `base` | no agent | 52.495 / 52.507 | 14748.4 / 14796.5 |
| `empty` | empty exit probe | 52.957 / 53.032 | 15098.8 / 15101.2 |
| `empty-aa` | the same again (A/A) | 53.020 / 52.944 | 15101.8 / 15107.4 |
| `empty2` | empty entry and exit probes | 53.364 / 53.353 | 15295.6 / 15307.8 |
| `oe-jit` | `empty`'s module, the kernel's probe call removed | - | 14803.3 / 14786.4 |
| `mo1530` | 1530, the exit's read unused (12-03) | 60.044 / 60.114 | 15733.4 / 15725.8 |
| `mo1530l` | 1530, the exit uses the value | 59.203 / 59.269 | 16263.0 / 16232.3 |
| `o1530l-reg` | `mo1530l`, value carried in a `.reg` | 55.293 / 55.382 | 16074.3 / 16058.5 |
| `mo1531` | 1531, constant key | 60.610 / 60.690 | 15898.0 / 15866.8 |
| `o1531-nogate` | without the gate | 60.290 / 60.085 | 15661.0 / 15634.9 |
| `o1531-cgate` | gate word in `.const` | 60.220 / 60.469 | 15732.6 / 15731.1 |
| `o1531-sm` | one word per SM | 55.267 / 55.312 | 15912.3 / 15896.4 |
| `o1531-one` | one word for all threads | 55.012 / 54.947 | 15738.8 / 15714.4 |
| `mo1531k` | 1531, key `threadIdx.x & 15` | 103.131 / 103.107 | 17456.0 / 17441.8 |
| `o1531k-sm` | `mo1531k`, one word per SM | 104.219 / 104.335 | 17688.4 / 17684.7 |
| `mo1533` | 1533 | 63.366 / 63.457 | 16584.9 / 16481.8 |
| `o1533-crow` | row from a `.const` word | 60.537 / 60.517 | 16034.1 / 16029.9 |
| `o1533-weak` | directory word by a weak load | 61.234 / 61.281 | 16263.2 / 16260.3 |
| `mo1534-absent` | 1534, no consumer | 65.665 / 65.674 | 16806.4 / 16853.0 |
| `o1534-weak` | state word by a weak load | 64.358 / 64.057 | 16429.8 / 16506.1 |
| `o1534-inl` | refusal inlined | 65.447 / 65.663 | 16541.1 / 16540.4 |
| `o1534-inlsm` | refusal inlined, counter one word per SM | 60.437 / 60.454 | 16509.5 / 16509.2 |

The maps as built, against their zero points, agree with 12-06:

| map | lud | tg |
|---|---|---|
| 1530 (`mo1530` vs `empty2`) | +6.68 / +6.76 ms, 11.1 / 11.3% | +438 / +418 µs, 2.8 / 2.7% |
| 1531 (vs `empty`) | +7.65 / +7.66 ms, 12.6 / 12.6% | +799 / +766 µs, 5.0 / 4.8% |
| 1533 | +10.41 / +10.43 ms, 16.4 / 16.4% | +1486 / +1381 µs, 9.0 / 8.4% |
| 1534 without a consumer | +12.71 / +12.64 ms, 19.4 / 19.3% | +1708 / +1752 µs, 10.2 / 10.4% |

## The checks (difference a - b, pass 1 / pass 2)

| check | a - b | lud ms | lud ns/thread | tg µs per token | tg ns/thread | share lud / tg |
|---|---|---:|---:|---:|---:|---:|
| K1 | `mo1530l - o1530l-reg` | +3.910 / +3.886 | 0.022 | +188.7 / +173.8 | 0.007-0.008 | 66-67% / 19-20% |
| K2 | `mo1531 - o1531-cgate` | +0.390 / +0.221 | 0.001-0.002 | +165.4 / +135.7 | 0.006-0.007 | 3-5% / 18-21% |
| | `o1531-cgate - o1531-nogate` | -0.070 / +0.384 | | +71.6 / +96.3 | 0.003-0.004 | |
| | `mo1531 - o1531-nogate` (the gate) | +0.320 / +0.605 | 0.002-0.003 | +237.0 / +232.0 | 0.010 | 4-8% / 30% |
| K3 | `mo1531 - o1531-sm` | +5.343 / +5.377 | 0.030 | -14.3 / -29.5 | -0.001 | 70% / -2 to -4% |
| | `mo1531 - o1531-one` | +5.598 / +5.743 | 0.032 | +159.2 / +152.5 | 0.006 | 73-75% / 20% |
| | `o1531k-sm - mo1531k` | +1.088 / +1.228 | 0.006-0.007 | +232.4 / +242.9 | 0.010 | per-SM dearer in both |
| K4 | `mo1533 - o1533-crow` | +2.829 / +2.940 | 0.016-0.017 | +550.8 / +451.9 | 0.018-0.022 | 27-28% / 33-37% |
| K5 | `mo1533 - o1533-weak` | +2.132 / +2.176 | 0.012 | +321.7 / +221.5 | 0.009-0.013 | 20-21% / 16-22% |
| | `mo1534-absent - o1534-weak` | +1.307 / +1.617 | 0.007-0.009 | +376.7 / +346.9 | 0.014-0.015 | 10-13% / 20-22% |
| K6 | `mo1534-absent - o1534-inl` | +0.218 / +0.011 | 0.000-0.001 | +265.3 / +312.7 | 0.011-0.013 | 0-2% / 16-18% |
| | `o1534-inl - o1534-inlsm` | +5.010 / +5.209 | 0.028-0.029 | +31.6 / +31.2 | 0.001 | 39-41% / 2% |
| K7 | `oe-jit - base` | - | | +55.0 / -10.1 | | within |
| | `empty - oe-jit` (the call) | - | | +295.5 / +314.8 | 0.012-0.013 | |
| | `empty - base` (framework) | - | | +350.4 / +304.7 | 0.012-0.014 | |

## Verdicts (the rules of `RULES-ok.md`, applied as written; nothing is built yet)

| check | rule | lud | tg | outcome |
|---|---|---|---|---|
| K1 | `.reg` cheaper beyond resolution in lud or tg, dearer in neither | cheaper | cheaper | **S3 to build** |
| K2 | `.const` gate cheaper than as built beyond resolution, and within resolution of `nogate`, in at least one cell | cheaper; within `nogate` | cheaper; dearer than `nogate` | **S2 to build: passes, through lud only** (see below) |
| K3 | per-SM cheaper with the constant key in both cells, and not dearer with the lane key in either | cheaper | no gain | **S4 is not built** (it fails on both conditions) |
| K4 | `.const` row cheaper beyond resolution in both cells | cheaper | cheaper | **S5 to build** |
| K5 | weak form cheaper beyond resolution in both cells | both loads | both loads | **memory-model work opened for both loads** (1533's directory word and 1534's state word) |
| K6 | inlined cheaper beyond resolution in either cell, dearer in neither; per-SM counter as K3 | within | cheaper | **S6 to build**, its counter one word per SM (`inl - inlsm` beyond resolution in both cells) |
| K7 | report only | - | the build within resolution | **tg's framework cost is the probe call** (with its effect on the kernel's layout), not the agent's build of the module |

Notes on the verdicts:

- **K2 rests on a noisy cell.** lud's "within" (-0.070 / +0.384 ms) has a second pass as large as
  the effect itself (+0.390 / +0.221). tg resolves the gate clearly: it costs 232-237 µs per token,
  and the `.const` word removes 136-165 of it (58-70%). The remaining 72-96 µs is the
  constant-bank read, the compare and the early return. The measured bound for S2 is therefore
  0.006-0.007 ns per thread on tg, and 0.001-0.002 ns on lud.
- **K3 on tg is "no gain", not a clear loss.** -14 / -30 µs per token is beyond the empty pair,
  but `mo1531` itself moved 31 µs between passes. The verdict does not depend on it, because the
  lane-key condition fails in both cells anyway.
- **K3 outcome.** 1531's shards and 1533's rows keep today's layout. Only 1534's counter rows
  change (by K6), inside S6: `count_row` in `recstream.cu`, `gpu_recstream_layout.h` and the
  CPU-side sums must agree on it.
- **`o1531-one` gains in both cells** (lud 73-75%, tg 20%), but the rule did not ask about it,
  and its lane-key form was not measured. Any layout other than per-SM is a new question.
- **K6b on tg is small** (31 µs per token, 2%), but both items repeated to under 1 µs between
  passes. On lud the per-SM counter is most of the gain: inlining alone is within resolution, and
  inlining plus the per-SM counter saves 5.22 / 5.22 ms, 41% of 1534's cost.

## Bounds for the plan's steps, from these measurements

| step | bound in the plan | measured now |
|---|---|---|
| S2 | gate piece: lud 0.003-0.004 ns, tg 0.008-0.013 ns | lud 0.001-0.002 ns (noisy), tg 0.006-0.007 ns (58-70% of the gate) |
| S3 | with a live value: K1 | lud 3.89-3.91 ms (66-67% of 1530l), tg 174-189 µs per token (19-20%) |
| S4 | per-SM layout: K3 | not built; only 1534's counter rows, inside S6 |
| S5 | lud 37%, tg 45-47% of 1533 (rung `dirfix`) | lud 2.83-2.94 ms (27-28%), tg 452-551 µs per token (33-37%), for keys whose word is set |
| S6 | lud call 3-4% + K6 | lud 5.22 ms (41%, nearly all from the per-SM counter), tg 297-344 µs per token (17-20%) |
| weak loads (new) | - | 1533: lud 20-21%, tg 16-22%; 1534: lud 10-13%, tg 20-22%. Not measured together with S5's or S6's forms, which change the same loads |

## Observed, not explained

- **`mo1530l - mo1530` flips sign:** lud -0.84 ms, tg +507 to +530 µs per token. `mo1530l` does
  strictly more work (one more local load, a compare and a skipped RED), yet on lud it is cheaper.
  No rung separates the two probes. On tg, the `.reg` form still costs 751-779 µs per token over
  `empty2`, more than `mo1530`'s whole 418-438. That remainder is not decomposed.
- **`mo1531k`'s absolute cost** (lud +50.1 ms, 48.6%; tg +2341 to +2357 µs, 13.5%) is that
  probe's cost, not 1531's cost under lane keys. Its key comes from the thread-index helper (505),
  which gives the kernel a 592 B stack frame, a second call, stores through generic pointers and
  a local load. Only the difference `o1531k-sm - mo1531k` is used.
- **Per-SM combining:** for 1531 on tg it brings no gain, while for 1534's counter on tg it gains
  2%. Both counter forms take `smid & 7`, and the mechanism is not settled.
- **Not measured:**
  - the per-SM counter without inlining;
  - `inl` together with `weak`;
  - `.const` row (`crow`) together with `weak`;
  - `one` under lane keys.

## Not concluded here

From the rules:
- other kernels;
- keys other than the two used;
- any kept-record cost (both cells refuse nearly every 1534 attempt);
- whether the built forms cost what the rungs cost (the final round measures that).

Whether the `.const` gate word, once switched off by the agent, is seen by a later launch is for
S2's tests: the write itself succeeded in the pre-check.
