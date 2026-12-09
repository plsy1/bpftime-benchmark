# Step S5: 1533's constant keys bound in constant memory, built in part (2026-12-10)

**Scope cut: S5 is built for keys live at patch time only.**
- **The first form was rejected by its own rule.** It gave every constant-key lookup a word.
  Commit 81d059278 gained as planned for a bound key, but made every lookup of a *missing* key
  dearer beyond resolution.
- **The variant, kept.** It gives a word only to keys that are live when the module is patched.
  Commit 0d1ee3987, amendment S5-A1, written before its code.
- **The delivery-time binding the plan named is not built.** It needs the word read on every
  unbound lookup, and that read is what regressed. Its unbuilt code is
  `scripts/part2-unbuilt.patch`.
- **Decision and rules.**
  - The user said 12-10 "昨晚S6之后继续推进其他步骤 不用问我": the remaining steps go ahead
    without asking.
  - Rules: `RULES-s5.md`, written before any code, with every outcome and amendment appended in
    order.

## What is built (bpftime 0d1ee3987 on `proto/map-model-70f7bc1f`, on S6 9fea623f1)

- **The word.** A 设备哈希表(1533) lookup gets a word when:
  - its key is a constant K: the forwarded key register is set once, by a `mov` of a decimal;
  - and the runtime answers K's live header at patch time.

  The word is `.visible .const .align 8 .b64 __bpftime_dhk_<fd>_<K>`, holding that header. The
  lookup reads it first: live(K) takes the hit path with no hash and no directory load. Any other
  value falls through to today's path, whole. `word-ludi.ptx.txt` shows the emitted text.
- **Every other key** keeps today's lookup (S6's text), unchanged.
- **The query.**
  - It is `nv_attach_private_data::devhash_live_header`, set by the runtime.
  - It checks that the descriptor's base is this process's device copy, then reads the mirror
    without a lock (`mirror_live_header`: phase 2, acquire loads).
  - The pass keeps only a header that is live, K's, and below max_entries. The query never fails
    a load.
- **Why a set word stays true.** A live header never changes during a device block's life:
  - GPU deletes answer -22;
  - CPU deletes fail after the seal;
  - the host writes only opaque words;
  - a takeover makes a new block with new modules.
- **The log.** The 1533 routing line now ends "constant keys' words: N made, N bound at patch
  time".

## Outcome

**The variant is kept.** No regression on any item (statement 4: none). Values are pass 1 / pass 2.

**A prefilled key (`m`) gains in both cells (statement 2):**

| | lud (ms per run) | tg (µs per token) |
|---|---|---|
| 1533's cost on S6 | 9.86 / 9.77 | 1,347 / 1,331 |
| on the variant | 6.96 / 7.04 | 733 / 727 |
| gain | 2.82 / 2.74 (28.5 / 28.1%) | 525 / 509 (39.0 / 38.3%); as a difference of costs 614 / 604 |
| plan bound (K4 `crow`) | 2.83-2.94 ms | 452-551 µs |

- **lud** is at the bound.
- **tg** is within or above it, depending on the reading.

**A missing key (`u`) is unchanged.** Its PTX is byte-identical to S6's:
- lud: +0.070 / +0.027 ms, within 0.073 / 0.150;
- tg: -25 / -17 µs per token, within 111 / 91.

**The empty probe on tg (statement 1 fails).**
- Its patched PTX is byte-identical on both builds, yet `e5 - e6` is +89 / +95 µs per token,
  beyond resolution in both passes.
- The base build's own A/A pair is on two levels about 90 µs apart: `ea6` 15,010 in pass 1 and
  15,092 in pass 2. The variant's `e5` sat on the upper level in both passes.
- By the rule, the gain is also read as the difference of the two costs (the table above).
- lud's empty probes are within resolution.
- This is the same kind of build-to-build difference S6 saw on its kept-path cell.

## The first form (commit 81d059278), rejected

Every constant-key lookup got a word: the key's live header when the key was live at patch time,
else 0, for a later binding.

| | lud (ms) | tg (µs per token) |
|---|---|---|
| bound key `m5 - m6` | -2.86 / -2.75 | -439 / -518 |
| **missing key `u5 - u6`** | **+0.168 / +0.375 (resolution 0.143), beyond** | **+80 / +124 (resolution 74 / 102), beyond** |
| missing key as a difference of costs | +0.167 / +0.227 | -19 / +33 |

lud carries the regression under both readings: every unbound lookup paid the word's load and
test. On tg it was confounded with the empty probes' two levels. Statement 4 said the form was not
kept. `analysis-s5c1.txt`, `g2-s5c1.txt` and `runs/out-s5c1-*.log` keep its record.

## Gates (details in `RULES-s5.md`)

- **G1, both forms.**
  - **`[hash-map-routing]`**, 24 cases. They check:
    - the word's declaration and value;
    - the branch's text;
    - only a once-set immediate key getting a word;
    - one word per (fd, K);
    - ptxas;
    - for the variant, no word and no `ld.const` for every invalid answer of the query.
  - **`[gpu-devhash-device]`, the new case.** The constant-key lookup equals the walk for all
    1,024 threads under eight presets of the word, for rows below and above r:
    - live;
    - 0;
    - claiming;
    - refused;
    - opaque;
    - another key;
    - each half alone.

    With K's slot emptied, the bound word still answers for all threads (none NULL, none outside
    K's row), and the unbound word gives NULL for all.
  - **The controls failed exactly as predicted:**

    | control | outcome |
    |---|---|
    | 0 taken as empty | 1,024 NULL |
    | row + 1 | 1,024 differ when bound, 0 when unbound |
    | key test dropped | another key's header: 1,024 differ; K's: 0 |

  - nv_attach: 112 of 113 pass. `[ptx-failure]` failed before this step too.
  - The runtime GPU suites pass.
- **G2.**
  - **Commit 1.** The word held key 0's live header (2) when prefilled and 0 otherwise. SASS read
    the constant bank on 5 lines against S6's 1, so the word was not folded.
  - **The variant.** Its modules are byte-identical:
    - prefilled modules to commit 1's (ludi, tg, fsel);
    - unprefilled modules to S6's;
    - empty modules to S6's.
  - **Both.** `l2SelectMinK` holds 10 blocks per SM, and registers and stack are unchanged.
- **G3, every run.**
  - The routing line: one lookup inline. On S5, the word "1 made, 1 bound" for prefilled items
    and "0 made, 0 bound" for the variant's unprefilled ones.
  - The 1533 sum of key 0: ludi 176,865,280 per run; tg equal on both builds in a pass; 0
    without prefill.

## Validity

- **Runs.** Each form had 154 timed runs (140 ludi processes and 14 llama-bench processes), all
  VALID. All 308 clock lines per form were fixed.
- **One stopped run.** The variant's first chain of `pre`, `p1` and `p2` was stopped during `pre`
  so that `pre` would be read before `p1`. No timed unit had run. Its output is kept as
  `out/s5-pre-20261210-032414-stopped` and `runs/out-s5-pre-stopped.log`. One leftover
  `/dev/shm` segment was removed.
- **Builds.**
  - S6 `builds/s6-9fea623f1`: agent 95f0ee5a…, server 35ec1f7f….
  - Commit 1 `builds/s5-81d059278`: agent 2af27177…, server db08ca8a….
  - The variant `builds/s5-0d1ee3987`: agent 91032b59…, server ec546a27….

## Items

- `e6`, `ea6`: the empty probe on S6 (the A/A pair).
- `e5`: the empty probe on S5.
- `m6`, `m5`: `mo1533` with key 0 prefilled (`PT_PREFILL=m:1`).
- `u6`, `u5`: `mo1533` without prefill, so every lookup misses.

## Medians, the variant's passes

**lud** (ms per run; pass 1 `s5-p1-20261210-033212`, pass 2 `s5-p2-20261210-035423`):

| item | pass 1 | pass 2 |
|---|---:|---:|
| `e6` | 52.901 | 52.974 |
| `ea6` | 52.884 | 52.824 |
| `e5` | 52.984 | 52.956 |
| `m6` | 62.764 | 62.742 |
| `m5` | 59.948 | 60.001 |
| `u6` | 57.180 | 57.195 |
| `u5` | 57.250 | 57.222 |

**tg** (µs per token; pass 1 `s5-p1-20261210-034712`, pass 2 `s5-p2-20261210-040922`):

| item | pass 1 | pass 2 |
|---|---:|---:|
| `e6` | 15,007.3 | 15,001.3 |
| `ea6` | 15,010.2 | 15,092.2 |
| `e5` | 15,096.4 | 15,095.8 |
| `m6` | 16,354.5 | 16,331.8 |
| `m5` | 15,829.3 | 15,822.6 |
| `u6` | 16,133.2 | 16,207.6 |
| `u5` | 16,107.7 | 16,190.3 |

## Not concluded here

- Keys that become live after patching: they keep today's path, since a word is never bound
  later.
- Keys computed at run time.
- Why identical PTX times differently between agent builds: tg here, and S6's kept-path cell.
- The acceptance of section 5.

## Files

- `RULES-s5.md`: the rules and every outcome and amendment.
- `scripts/`:
  - `run_s5.sh`, `passes_s5.sh`: the runner and the pass driver;
  - `g2_s5.py`: commit 1's G2;
  - `g2_s5b.py`: the variant's G2;
  - `analyze_s5.py`: the timed reading;
  - `part2-unbuilt.patch`: delivery-time binding with its race test, not built;
  - `build_s5.sh`, `pt_ins.bpf.c`: part 2's end-to-end probe, not used.
- **Analysis and gates.**
  - `analysis-s5.txt`, `g2-s5b.txt`: the variant.
  - `analysis-s5c1.txt`, `g2-s5c1.txt`: commit 1.
- **Outputs and logs.**
  - `out/`: every unit, both forms.
  - `runs/`: the pass drivers' logs, both forms.
  - `ptxas/`: ptxas reports (S6, commit 1 as `-s5c1`).
- `word-ludi.ptx.txt`: the emitted word and branch.
