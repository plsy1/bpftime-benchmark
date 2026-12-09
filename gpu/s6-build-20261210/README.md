# Step S6: 1534's refusal inline, its counters one word per SM group (2026-12-10)

**Decision and rules.**
- The user decided 12-09 ("做 S6", after S3) to build plan step S6
  (`gpu/opt-plan-20261207/PLAN.md`, section 4). Its check K6 (`gpu/opt-checks-20261207`) passed on
  12-07.
- The rules are in `RULES-s6.md`, written before any code. Every gate's outcome, one amendment
  (R1) and one checker fix were appended there before the step they affect.

**Built:** bpftime 9fea623f1 on `proto/map-model-70f7bc1f`, on top of S3 (6fb19426b). Two
changes, plus one control build for the tests:

- **The refusal inline.** Before every emit call, the routing pass puts 记录流(1534)'s hint
  inline: one `ld.relaxed.gpu` of the reservation word.
  - A closed word (tested first) counts CLOSED and answers `-EAGAIN`.
  - COUNT ≥ CAP counts FULL and answers `-ENOSPC`.
  - Only an open word below CAP reaches the emit call. `emit` keeps its own hint, for a word that
    fills or closes in between.
  - Every immediate comes from `gpu_recstream_layout.h`. The text is in
    `inline-refusal-ludi.ptx.txt`.
- **The counters on one word per SM group.** The device functions' `count_row` now counts on the
  first of the 32 slots of the SM's group (`counter_shard_sm`), so a warp's lanes add to one word
  and the add is combined into one atomic per warp.
  - Readers already sum every slot. No reader, CPU-side or fingerprint change is needed.
  - The trampoline, and its UNROUTED count on (SM, lane), are unchanged.
  - The inline add is warp-combined in SASS (`VOTEU.ANY`, `UFLO`, `UPOPC`, one `RED` per warp).
    `emit`'s own F1/F2 adds are not.
- **Not K6's rung.** `inlsm` counted on the eight adjacent words `smid & 7`. S6 counts on words
  256 B apart.
- **A control build.** `BPFTIME_RECSTREAM_FAULT=3` is a new harness variant, for the tests only.

## Outcome

- **S6 is kept.** On no cell is the 1534 probe slower on S6 than on S3 beyond resolution
  (statement 4: none).
- **lud, no consumer:** 1534's cost fell from 12.58 / 12.40 ms per run to 6.56 / 6.43.
  - The gain is 6.09 / 5.98 ms (48.4 / 48.3%), 0.034 ns per thread execution.
  - That is above the plan's bound of 5.22 ms (41%).
- **tg, no consumer:** 1534's cost fell from 1,484 / 1,581 µs per token to 1,324 / 1,319.
  - The gain is 272 / 297 µs per token (18.3 / 18.8%), 0.012 ns per thread execution.
  - That is at or just under the low end of the bound (297-344 µs, 17-20%).
- **ppk, the kept-path cell** (a lane-0 probe with a consumer):
  - **By the rule:** `m6 - m3` is +1.13 / -1.94 µs per token against a resolution of 3.11, so
    within: no regression, and no gain shown.
  - **Statement 1 failed on ppk.** The empty probe ran 2.55 / 2.88 µs per token faster on the S6
    build than on S3, beyond resolution in both passes, although its patched PTX is byte-identical
    on both builds (G2 (a)). The cause is not known.
  - **Read as the difference of the two costs** (as S1's rules prescribed in that case), S6's
    1534 costs 3.68 / 0.94 µs per token more. That figure is 21 / 5% of 1534's cost on this
    cell, and pass 1 carries most of it: `m6`'s median moved 3.1 µs between passes.
  - **The two builds did not keep the same work.** S3's runs kept 84.1 / 84.1% of 2,162,688
    attempts, and S6's runs 75.0 / 82.6%. The kept share follows when the consumer's passes run.
  - **What it adds up to:** the kept path is neither shown to be faster nor shown to be slower.
    Every kept attempt reads the word twice on S6, inline and in `emit`. That cost was not
    separated.
- **lud and tg:** statement 1 holds in both, since `e6 - e3` is within resolution.
  - lud: within in both passes.
  - tg: within only by the two-pass rule. Pass 1 alone is beyond (-112.4 against 91.7) because
    `e3`'s pass-1 median sits 92 µs above `ea3`'s.

## Gates (before the timed runs; details in `RULES-s6.md`)

- **G0.** `make -B` on the unchanged recstream sources reproduced both checked-in headers byte for
  byte. A plain `make` did nothing, because the headers were newer than their sources.
- **G1, tests.**
  - `[recstream-routing]` (6 cases) checks:
    - the inline text, against the header's constants;
    - the labels;
    - that count sites stay without it;
    - ptxas on the routed modules.
  - `[gpu-recstream-device]` (14 cases): the writers check that hint counts lie on the SM group's
    word. The control `ctl3` (FAULT=3) showed one violation only: 11,904 of 12,288 counts off it,
    which is 31/32 of them.
  - **The routed probe on the GPU:**

    | configuration | result |
    |---|---|
    | `routed-full` | FULL = 512, no add, all `-ENOSPC` |
    | `routed-closed`, `routed-closed-full` | CLOSED = 512, FULL = 0, all `-EAGAIN` |
    | `routed-race` (16,384 threads, CAP 64) | 8,448 adds + 7,936 FULL = 16,384; 64 OK, 64 whole records |

    In all of them nothing lies off the SM group's word, SIZE = n and UNROUTED = n.
  - **Controls on the routed text.** Each failed exactly as predicted:

    | control | outcome |
    |---|---|
    | inline add deleted | FULL or CLOSED = 0 |
    | rows swapped | the count on the other row |
    | lane added | 496 of 512 counts off the word |

  - nv_attach tests: 107 of 108 pass. `[ptx-failure]` failed before this step too.
  - The runtime GPU suites pass.
- **G2, static (`g2-s6.txt`, `ptxas/`).**
  - (a) The empty probes are byte-identical on S3 and S6.
  - (b) On lud and tg, the probed kernel's SASS on S6 has, against S3:
    - one more `LDG.E.64.STRONG.GPU`;
    - `VOTEU.ANY`, `UFLO.U32` and `UPOPC` (0 → 1 each);
    - one more `RED`;
    - the emit `CALL` behind a branch.
  - (c) FAISS's `l2SelectMinK` with 1534: 48 registers and 10 blocks per SM on both builds.
  - Registers and stack are unchanged on every dumped kernel.
  - One checker fix, recorded before `pre`: cuobjdump gives device functions no SASS section of
    their own, so the probed kernel's section is compared.
- **G3, every 1534 run (`rec.json`).**
  - ATTEMPTS = RESERVED + OPEN + the DROP words.
  - RESERVED = ENQUEUED + PENDING + the exit words.
  - FAULTS = 0 and UNACCOUNTED_MAX = 0.
  - ATTEMPTS:
    - lud: 176,865,280 per run;
    - tg: 15,711,207,424;
    - ppk: 2,162,688, equal on both builds.

## Validity

- **Runs.**
  - lud: 100 processes (2 passes × 5 items × 10).
  - tg and ppk: 20 llama-bench processes (2 passes × 2 cells × 5 items, `-r 5`).
  - All were VALID.
- **Clocks.** All 240 clock lines read cpu5 1,728,000 kHz, GPU 1,020 MHz and EMC 3,199 MHz.
- **Builds.**
  - S3 `builds/s3-6fb19426b`: agent 3abb12aa…, server 5747c3a7….
  - S6 `builds/s6-9fea623f1`: agent 95f0ee5a…, server 35ec1f7f….

## Items

- `e3`, `ea3`: the empty probe on S3, twice (the A/A pair).
- `e6`: the empty probe on S6.
- `m3`, `m6`: the cell's 1534 probe on S3 and on S6.
- **The 1534 probes.**
  - lud and tg: `mo1534`, every thread, no consumer ("absent", drain 0), as K6.
  - ppk: a lane-0 1534 probe on RoPE-K, 32-B records, with the loader draining
    (`PT_DRAIN_US=10000`).

## lud (Rodinia `lud -s 2048`, `lud_internal`, ms per run; lower is better)

| item | pass 1 (`s6-p1-20261210-005818`) | pass 2 (`s6-p2-20261210-011617`) | shift |
|---|---:|---:|---:|
| `e3` | 52.978 | 53.051 | 0.073 |
| `ea3` | 53.012 | 53.008 | 0.005 |
| `e6` | 52.909 | 53.037 | 0.128 |
| `m3` | 65.555 | 65.451 | 0.104 |
| `m6` | 59.471 | 59.468 | 0.002 |

| difference | pass 1 / pass 2 (ms) | resolution | reading |
|---|---|---:|---|
| `m3 - e3` (cost on S3) | +12.577 / +12.399 | 0.104 | beyond |
| `m6 - e6` (cost on S6) | +6.562 / +6.431 | 0.128 | beyond |
| `e6 - e3` (empty) | -0.069 / -0.014 | 0.128 | within |
| `m6 - m3` | -6.085 / -5.983 | 0.104 | beyond, faster |
| `ea3 - e3` (A/A) | +0.034 / -0.044 | 0.073 | within |

## tg (llama-bench tg128, `mul_mat_vec_q`, µs per token; lower is better)

| item | pass 1 (`s6-p1-20261210-010859`) | pass 2 (`s6-p2-20261210-012659`) | tokens/s |
|---|---:|---:|---|
| `e3` | 15114.2 | 15032.2 | 66.16 / 66.52 |
| `ea3` | 15022.5 | 15021.5 | 66.57 / 66.57 |
| `e6` | 15001.7 | 14997.1 | 66.66 / 66.68 |
| `m3` | 16598.1 | 16613.7 | 60.25 / 60.19 |
| `m6` | 16325.9 | 16316.6 | 61.25 / 61.29 |

| difference | pass 1 / pass 2 (µs per token) | resolution | reading |
|---|---|---|---|
| `m3 - e3` | +1483.9 / +1581.5 | 91.7 / 81.9 | beyond |
| `m6 - e6` | +1324.1 / +1319.5 | 91.7 / 81.9 | beyond |
| `e6 - e3` | -112.4 / -35.1 | 91.7 / 81.9 | within by the two-pass rule (pass 1 alone beyond) |
| `m6 - m3` | -272.2 / -297.2 | 91.7 / 81.9 | beyond, faster |
| `ea3 - e3` | -91.7 / -10.7 | 91.7 / 81.9 | within |

The resolution is wide because `e3`'s median in pass 1 (15114) sits 92 µs above `ea3`'s. The gain
is still 3.0 / 3.6 times the resolution.

## ppk (llama-bench pp512, RoPE-K, lane-0 1534 probe with a consumer, µs per token)

| item | pass 1 | pass 2 | kept share (pass 1 / pass 2) |
|---|---:|---:|---|
| `e3` | 399.712 | 399.914 | |
| `ea3` | 399.396 | 399.570 | |
| `e6` | 397.161 | 397.037 | |
| `m3` | 417.687 | 417.643 | 84.1 / 84.1% |
| `m6` | 418.815 | 415.707 | 75.0 / 82.6% |

| difference | pass 1 / pass 2 (µs per token) | resolution | reading |
|---|---|---|---|
| `m3 - e3` | +17.97 / +17.73 | 0.78 / 0.34 | beyond |
| `m6 - e6` | +21.65 / +18.67 | 3.11 / 3.11 | beyond |
| `e6 - e3` | -2.55 / -2.88 | 0.78 / 0.34 | **beyond** (statement 1 fails) |
| `m6 - m3` | +1.13 / -1.94 | 3.11 / 3.11 | within |
| `ea3 - e3` | -0.32 / -0.34 | 0.78 / 0.34 | within |

## Not concluded here

- Why the S6 build's empty probe runs 0.6-0.7% faster on ppk, with byte-identical PTX.
- The kept path's own cost on S6 (a second hint load per kept attempt).
- 1534 at other rates and record sizes.
- The SIZE, ALIGN and NORING rows' per-SM move (not timed).
- The acceptance of section 5 of the plan.

## Files

- `RULES-s6.md`: the rules, G0-G2 outcomes, amendment R1, the checker fix and the pre-check.
- `scripts/`:
  - `run_s6.sh`: the runner;
  - `passes_s6.sh`: the pass driver;
  - `g2_s6.py`: G2;
  - `analyze_s6.py`: the timed reading;
  - `build_s6.sh`: builds the ppk probe.
- **Outputs and logs.**
  - `out/` holds every unit's output.
  - `runs/` holds the pass drivers' logs.
- **Analysis and gates.**
  - `analysis-s6.txt`: the analyzer's output.
  - `g2-s6.txt` and `ptxas/`: G2's report and the ptxas reports.
  - `inline-refusal-ludi.ptx.txt`: the inline refusal as emitted.
- **Not kept here.** The dumped PTX and the cubins with their SASS. The frozen builds make them
  again.
