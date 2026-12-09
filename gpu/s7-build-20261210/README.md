# Step S7: a 1533 delivery skips the directory when no key arrived (2026-12-10)

- **The step.** Plan step S7 (`gpu/opt-plan-20261207/PLAN.md`, section 4). It needs no check.
- **The user's word.** 12-10, "昨晚S6之后继续推进其他步骤 不用问我": the remaining steps go ahead
  without asking.
- **Rules.** `RULES-s7.md`, written before any code, with the outcomes appended in order.

**Built:** bpftime 15199111a on `proto/map-model-70f7bc1f`, on S5's variant (0d1ee3987). Docs:
the GPU maps README in the same commit; CLAUDE.md's 1533 rules in 6f89b45e7.

## What it does

Before S7, every delivery of 设备哈希表(1533) read the whole directory on the GPU and passed over
every slot on the CPU. At the tools' default 262,144 entries that was 7.2-7.8 ms per delivery,
whatever the number of keys (hash build S8).

**Now each delivery first reads the block's reservation count** with `ld.acquire.gpu`, in a
one-thread kernel of the delivery's stream.

**The skip.** If the count equals the count of the last full delivery, and that delivery left no
claiming slot in the mirror, then no key became live since:
- a rows kernel reads the known rows' values and the counters;
- the CPU updates only the listed live slots' values in the mirror;
- nothing on the CPU runs over all slots.

**Otherwise** the full snapshot runs as before, and records the count it read first, whether it
was clean, and the live (slot, row) list.

**Why it is correct.**
- A claim's add on the count follows its slot's CAS.
- The directory read follows the count's acquire in stream order, so a claim included in the
  count is seen as claiming, live or refused.
- A slot becomes live only after its add.
- Refused keys add to the count too.

## Outcome

**S7 is kept.** No regression (statement 4: none). Values are pass 1 / pass 2, from llama-bench
tg128 with `mul_mat_vec_q` probed, one process per item and pass.

| item | 1533's cost on S5's variant | on S7 | S7 against S5 | per delivery (S5 → S7) | deliveries | skipped (S7) |
|---|---|---|---|---|---|---|
| 262,144-entry map | 1,471 / 1,341 µs per token | 833 / 928 | **-534 / -409, beyond** (36.3 / 30.5%) | 7,095 / 7,092 → 497 / 492 µs | 1,153 / 1,154 → 1,519 / 1,699 | 1,518 / 1,698 |
| 64-entry map | 923 / 823 | 805 / 824 | -13 / +4.5, within | 233 / 253 → 499 / 471 µs | 1,531 / 1,518 → 1,522 / 1,523 | 1,521 / 1,522 |

- **The large map (statement 2).**
  - The gain is 409-534 µs per token, or 52-68 ms per tg128 run (128 tokens). That is the
    plan's bound of 0.05-0.07 s per run.
  - A delivery fell from 7.1 ms to 0.49-0.50 ms, so more deliveries ran in the same time.
  - As a difference of costs the gain is 638 / 412 µs per token.
- **The small map (statement 3): within resolution.** Its deliveries take about twice as long
  (0.23-0.25 → 0.47-0.50 ms): a skip makes two launches (the count read, the rows read) where
  the full delivery made one. The application does not see it.
- **The empty probe (statement 1): within** (+105 / +4 µs per token, resolution 119 / 94).
- **Resolution and the two levels.** `e5`'s two passes sat on the two levels seen in S5
  (14,995 and 15,090 µs per token), and the A/A pair was 119 µs in pass 1. The large map's gain
  is 4.5 / 4.3 times the resolution.

## Gates (details in `RULES-s7.md`)

- **G1, tests** (`[gpu-devhash-device]`, "A delivery skips the directory when no key arrived").
  All run on the 1533 delivery harness: prefill, the agent's copy, GPU rounds, the application's
  syncs.

  | child | result |
  |---|---|
  | `s7-skip` | 4 skipped deliveries over two rounds of adds; every mirror value exact |
  | `s7-newkey` | new keys force a full read; their values exact; skipping resumes (4 skipped) |
  | `s7-held` | a claim held between its CAS and its add: no skip while held (0), the completed key delivered exactly, then 5 skipped |
  | `s7-order` | a key made live between the count read and the directory read is delivered (777); then 2 of 3 deliveries skipped |
  | `s7-ctl-order` (control: the count recorded after the directory read) | the key is never delivered and the 3 quiet deliveries skip, exactly as predicted |

  - **The first run.** It needed two harness corrections, recorded before the rerun, and the
    mutation is unchanged:
    - the control's count prediction ignored timer deliveries;
    - the order children's wait expected a timer delivery.
  - **Other suites.**
    - The snapshot-module load test now checks each kernel: the count read is one acquire, and
      the rows read is relaxed loads only.
    - `[gpu-devhash-device]`: 33 of 33 pass.
    - nv_attach: 112 of 113 pass; `[ptx-failure]` failed before this step too.
    - The other runtime GPU suites pass.
- **G2.** The timed probes' patched PTX is byte-identical on both builds (`g2-s7.txt`).
- **G3, every run.**
  - The 1533 routing line has the constant key's word made and bound.
  - The 1533 sums are equal on both builds in a pass.
  - The exit line reports the deliveries and, on S7, the skips.

## Validity

- **Runs.** 14 timed llama-bench processes (2 passes × 7 items, `-r 5`), all VALID. All 28 clock
  lines were fixed.
- **Builds.**
  - S5's variant `builds/s5-0d1ee3987`: agent 91032b59…, server ec546a27….
  - S7 `builds/s7-15199111a`: agent 491220e4…, server ed74953b….

## Items

- `e5`, `ea5`: the empty probe on S5's variant, twice.
- `e7`: the empty probe on S7.
- `b5`, `b7`: `pt_mo5`'s 1533 probe (look up key 0, add 1) on a 262,144-entry map, key 0
  prefilled, so no new key ever arrives.
- `s5`, `s7`: the same probe on the 64-entry map (`optck/bpf/mo1533_tgk`), prefilled.

## Not concluded here

- **Maps whose keys keep arriving.** Every delivery stays full and pays one more launch.
- **Processes that do not deliver mid-run** (lud, P11).
- **The small map's longer deliveries.** They are not seen by tg; on a busier CPU they might be.
- **The acceptance of section 5.**

## Files

- `RULES-s7.md`.
- `scripts/`:
  - `run_s7.sh`, `passes_s7.sh`: the runner and the pass driver;
  - `g2_s7.py`: G2;
  - `analyze_s7.py`: the timed reading;
  - `build_s7.sh`, `pt_big.bpf.c`: the large-map probe.
- **Analysis and gates:** `analysis-s7.txt`, `g2-s7.txt`.
- **Outputs and logs:** `out/` and `runs/`.
