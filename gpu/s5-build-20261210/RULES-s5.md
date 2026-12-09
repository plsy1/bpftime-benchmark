# Rules: step S5, 1533's constant keys bound in constant memory (2026-12-10)

Written 12-10 01:45, before any code of this step.
- **The step.** Plan step S5 (`gpu/opt-plan-20261207/PLAN.md`, section 4). Its check K4
  (`gpu/opt-checks-20261207`) passed by its rule on 12-07.
- **The user's word.** 12-10, during S6: "昨晚S6之后继续推进其他步骤 不用问我", so the remaining steps
  go ahead without asking. Pushing is not covered.
- **The base.** S6, bpftime 9fea623f1.

## The premise (checked before writing)

**A live header in 设备哈希表(1533)'s device block never changes during that block's life.**
- **Deletes.** On the GPU they answer -22 (the routing pass and the trampoline). On the CPU they
  fail with EPERM from the seal on (`runtime/src/bpf_map/gpu/README.md`, items 2 and 8).
- **The host.** It writes only the opaque word, into slots that are not live (gap repair,
  takeover seeding).
- **A takeover** makes a new block in a new owner process, with new modules.

So a word that holds a key's live header stays true for every module patched against that block.

## What is built

**Commit 1: the word, bound at patch time.**
1. **The routing pass.** Each 1533 lookup with a constant fd and a constant key K gets a word,
   `.visible .const .align 8 .b64 __bpftime_dhk_<fd>_<K>`, declared once per module and per
   (fd, K).
   - **Which keys count as constant:** the key register the pass forwards from the key's store
     is defined once, by a `mov` of a decimal immediate in 0..2^32-1.
   - **The new code** comes before today's code:
     - an `ld.const.b64` of the word;
     - if its state is LIVE and its key field is K, the hit path with that header;
     - every other value (0, claiming, refused, opaque, another key's header, a torn half) falls
       through to today's whole path: the hash, the directory load, its tests and the walk.
       Nothing new answers NULL.
   - `.visible` keeps ptxas from treating the initialiser as a constant.
2. **The initialiser.** It is the key's live header if the key is live at patch time, else 0.
   - **Where the header comes from:** a query the runtime gives the attach side
     (`nv_attach_private_data`, set where `map_basic_info` is). It finds map fd's
     `nv_gpu_device_hash_map_impl` and checks that this process's device copy is the descriptor's
     base. It then reads the mirror without a lock: `mirror_live_header(K)`, a new public method
     that uses `mirror_find` and acquire loads, in phase 2 only.
   - **Before a header is baked in,** it must be state LIVE, key K, and row below max_entries.
     Anything else gives 0.
   - **Limits on the query:** it never fails a load, never takes `map_binding_mutex`, and never
     makes a copy.
3. **Stats and log.** `hash_key_words` counts words made, and `hash_key_words_bound` counts those
   bound at patch time. Both are logged with the other 1533 routing counts.

**Commit 2: the word, bound at a delivery (agent side only).**
- After each delivery of a 1533 map, the agent writes the live header into every unbound word of
  every patched library that holds one for a key now live in the mirror.
- The write uses a stream of the agent's own (non-blocking), relaxed capture mode and
  `agent_sync_scope`, as `make_device_hash_copy` does. It does not use
  `write_library_global`'s synchronous copy.
- A word is written once, from 0 to its final value.
- **What a running kernel may read:** the old 0, the new header, or a torn half. Each is safe:
  - **The low half alone:** state LIVE and the right row, with key field 0. This is the true
    header if K = 0; otherwise the key test fails and the lookup falls through.
  - **The high half alone:** state 0, so the lookup falls through.
- If commit 2's gates fail, commit 1 stands and commit 2 is reported as not built.

## Gates

- **G1, commit 1.**
  - **`[hash-map-routing]`, text.**
    - A constant-key lookup gets the word and the bound branch; a non-constant key does not.
    - One declaration per (fd, K), even with two sites.
    - The initialiser comes from the query: bound, unbound, and invalid answers (wrong key, not
      live, row too large) given 0.
    - ptxas assembles the module.
  - **A new GPU test, `[gpu-devhash-device]`.** A probe looks up a constant key K inline, and
    calls `__bpftime_devhash_lookup` for K directly. The word is preset through
    `cuModuleGetGlobal` to each of:
    - the right header;
    - 0;
    - claiming(K) and refused(K);
    - opaque;
    - another key's live header;
    - the low half of the right header alone;
    - the high half alone.

    For every preset, every thread's two pointers must be equal. Then:
    - **The fast path ran:** with K's directory slot emptied in the block after the launch set-up,
      the bound word must still give the value's address, and the unbound word must give NULL.
    - **The run:** 4 blocks of 256 threads, K live at a row below r (per-SM shards) and,
      separately, at a row at or above r (single rows).
  - **Controls (mutations of the routed text), with predicted outcomes:**

    | control | change | predicted outcome |
    |---|---|---|
    | `ctl-zero` | an unbound word (state 0) treated as empty: jump to the NULL exit | preset 0, key live: every thread NULL against the call's address |
    | `ctl-row` | row + 1 in the bound branch | preset right header: every thread's pointer differs from the call's |
    | `ctl-nokey` | the key test dropped from the bound branch | preset another key's live header: every thread gets that key's row, differing from the call's |

  - **Existing suites.** `[hash-map-routing]`, `[devhash-*]`, `[gpu-devhash-device]` and
    `[gpu-devhash-cpu]` pass. So do nv_attach (except `[ptx-failure]`) and the other runtime GPU
    suites.
- **G2, static, commit 1, on dumps of the S6 and S5 builds.**
  - (a) The empty probes' PTX is byte-identical.
  - (b) In S5's prefilled `mo1533` (ludi, tg), the word's initialiser is the key's live header,
    and the probed kernel's SASS reads it from a constant bank. The word is not folded away.
  - (c) fsel with `mo1533` (prefilled): `l2SelectMinK` has no fewer blocks per SM than on S6.
  - **Reported:** registers, stack and spills.
- **G3, every run.**
  - The 1533 routing log: one lookup inline.
  - Words: 1 made in the module, with 1 bound (prefilled) or 0 bound (unprefilled).
  - The 1533 sum of key 0 equals the executions (prefilled), or is 0 (unprefilled).
- **G1', commit 2.**
  - A GPU test runs a kernel that loops on the constant-key lookup while the host writes the word
    (0 → header) through commit 2's write. Every result must equal the call's address.
  - A routed module whose key becomes live on the GPU gets its word written after the binding
    function runs, read back through `cuModuleGetGlobal`.
  - A run on tg with a probe that inserts K and looks it up logs one word bound at a delivery.
    The exact sums hold.

## Timed passes (commit 1; commit 2 adds only the unprefilled item if its PTX is unchanged)

- **Cells:**
  - **ludi:** Rodinia `lud -s 2048`, EAGER, `lud_internal`, 10 processes per item per pass, ms.
  - **tg:** llama-bench `-p 0 -n 128 -r 5`, `mul_mat_vec_q`, one process per item per pass, µs
    per token (1e6 / median of samples 3-5).
- **Objects:** `optck/bpf/{empty,mo1533}_{ludi,tgk}`.
- **Items per cell:**
  - `e6`, `ea6`: empty on S6, twice (the A/A pair);
  - `e5`: empty on S5;
  - `m6`, `m5`: `mo1533` with `PT_PREFILL=m:1` (key 0 live before the copy) on S6 and S5;
  - `u6`, `u5`: `mo1533` without prefill. Key 0 stays absent, and every lookup misses. This is
    the regression item: an unbound word costs one more load and test per lookup.
- **Validity:**
  - rc 0, the right md5s, no override and no dump lines;
  - G3.
- **Passes:** `dump` (untimed, for G2), `pre`, `p1`, `p2`. Shuffled, clocks checked, GPU lock,
  `timeout`.

## Reading (committed now)

- **Cost:** `m - e` and `u - e`, in ms or µs per token. Shares are a % of the S6 cost.
- **Resolution, per cell and pass:** the largest of
  - `|e6 - ea6|`;
  - `e6`'s pass shift;
  - the pass shifts of the two items compared;
  - for tg also their sample spreads (µs per token).

  "Beyond" means beyond in both passes, with the same sign.
- **Statements:**
  1. **The empty probes unchanged:** `e5 - e6` within, besides G2 (a). If not, the gain is read
     as the difference of the two costs, and both readings are reported.
  2. **S5 gains for a bound key:** `m5` below `m6` beyond resolution, read per cell.
  3. **The unbound key:** `u5 - u6`, reported.
  4. **No regression:** on no cell is `m5` above `m6`, or `u5` above `u6`, beyond resolution. A
     regression stops the step: it is not kept as built.
- **Bounds (K4 `crow`, on the 12-06 build):**
  - lud: 2.83-2.94 ms (27-28% of 1533);
  - tg: 452-551 µs per token (33-37%).

  A gain below its bound is reported, not reverted.

## Not concluded here

- Keys computed at run time (histograms): they keep today's path.
- Applications with no syncs mid-run, where only prefilled keys bind (P11).
- A takeover's new block. Its modules are patched anew.
- The acceptance of section 5.

## G1 outcome (commit 1) and the S5 freeze (written 12-10 01:56, before `dump`)

- **G1 passes for commit 1.**
  - `[hash-map-routing]`: 24 cases, 173 assertions. The five new cases cover:
    - the branch's text;
    - the initial value from the query, and every invalid answer given 0;
    - only a key register set once by an immediate getting a word;
    - one word per (fd, K);
    - ptxas.
  - **The new GPU test (`[gpu-devhash-device]`, "Constant keys' words …").** Two layouts were
    run: K's row below r, and at or above it.
    - For all eight presets, 1,024 threads, every routed pointer equals the walk's. No pointer
      is NULL.
    - With K's slot emptied, the bound word gave K's row for all 1,024 threads (none NULL, none
      outside the row), and the unbound word gave NULL for all 1,024.
  - **Controls, exactly as predicted:**
    - `kw-ctl-zero`: preset 0 differs, and gives NULL, on 1,024 of 1,024.
    - `kw-ctl-row`: preset live differs on 1,024; preset 0 differs on 0.
    - `kw-ctl-nokey`: preset another key differs on 1,024; preset live differs on 0.
  - nv_attach tests: 112 of 113 pass. `[ptx-failure]` fails, as before.
  - The runtime GPU suites pass:
    - `[gpu-devhash-device]`: 31 cases;
    - `[gpu-devhash-cpu]`;
    - `[gpu-recstream-device]`, `[gpu-recstream-cpu]`;
    - `[gpu-tl-byvalue]`, `[gpu-device-array]`;
    - `[cuda-host-call]`, `[cuda-ringbuf]`, `[gpu-map-host]`.
- **Commit 1** is on `proto/map-model-70f7bc1f` as 81d059278.
- **The freeze** is in `builds/s5-81d059278`: agent md5 2af27177d7ff67d6a24af3dd00b3ef3e, server
  db08ca8af0b8aa6b405b93fd10d78f94.

Next: `dump`, then G2.

## G2 outcome (written 12-10 02:11, before `pre`)

`g2-s5.txt`. The dumps are from `out-s5-dump.log`: 14 units, all rc 0.

**The routing lines of the S5 build:**
- prefilled units (ludi, tg, fsel): "constant keys' words: 1 made, 1 bound at patch time";
- unprefilled units: "1 made, 0 bound".

**1533 sums:** ludi 176,865,280, tg (`-r 1`) 3,161,849,856, fsel 4,456,448, and 0 unprefilled.

- **(a) passes.** `empty_ludi` and `empty_tgk` are byte-identical on S6 and S5.
- **(b) passes.**
  - S5's word `__bpftime_dhk_4_0` holds 2 when prefilled (live, key 0, row 0) and 0 otherwise,
    on ludi and on tg.
  - In SASS the module reads the constant bank `c[0x3]` on 5 lines against S6's 1. The word is
    read, not folded, in the unbound modules too.
- **(c) passes.** `l2SelectMinK` with `mo1533` has 48 registers and 10 blocks per SM on both builds.
- **Registers and stack.** They are unchanged on every kernel:
  - ludi: 34 registers, 0 B;
  - tg: 56 registers, 0 B;
  - fsel: 48 registers, 0 B.

Next: `pre`, then `p1`, `p2`.

## Pre-check outcome (written 12-10 02:18, before `p1`)

`s5-pre-20261210-021116`: all 14 units were rc 0, with the right builds and no override.
- Every 1533 unit logged one lookup inline.
- On S5, the prefilled units logged their word bound at patch time, and the unprefilled units
  logged it unbound.
- The 1533 sums were exact: ludi 176,865,280, unprefilled 0, tg equal on both builds.
- tg's "no metric" (one sample with `-r 1`) is by design for `pre`.

Descriptive only (one run each; the rules do not read these):

| item | ludi (ms) | tg (tokens/s) |
|---|---|---|
| empty | 52.6-53.0 | 66.0-66.2 |
| `m6` | 62.83 | 60.67 |
| `m5` | 60.07 | 62.86 |
| `u6` | 57.03 | 61.71 |
| `u5` | 57.24 | 61.03 |

No rule changes. Next: `p1`, `p2`.

## Outcome of commit 1's timed passes (written 12-10 03:05, after `p1`/`p2`; `analysis-s5.txt`)

**All 154 runs are VALID, and the clocks stayed fixed (308 lines).**

**Statement 4 fails. S5 as built (81d059278) is not kept.** The missing key regresses on both cells,
beyond resolution in both passes:

| reading | lud (ms) | tg (µs per token) |
|---|---|---|
| `u5 - u6` | +0.168 / +0.375 (resolution 0.143) | +80.0 / +124.4 (resolution 74.3 / 101.5) |
| as a difference of the two costs | +0.167 / +0.227 | -19.0 / +32.6 |

- **lud** carries the regression under both readings: every unbound lookup pays the word's load
  and test.
- **On tg it is confounded with the empty probes.**
  - `e5 - e6` is +99 / +92 µs, within only by the two-pass rule; pass 1 alone is beyond.
  - After the runs, not by the rules: tg's empty items sit on two levels about 100 µs apart
    (15,012-15,017 and 15,107-15,116).

**The bound key gained as planned (statement 2).**

| | lud (ms) | tg (µs per token) |
|---|---|---|
| `m5 - m6` | -2.861 / -2.745, i.e. 29.0 / 27.5% of 1533's cost on S6 | -439 / -518 (32.9 / 39.4%) |
| as a difference of costs | -2.862 / -2.893 | -538 / -610 |
| the bound | 2.83-2.94 ms | 452-551 µs |

## Amendment S5-A1: the variant (written 12-10 03:05, before any code of it)

1. **A word only where the key is live at patch time.**
   - A constant-key lookup gets a word and its branch only when the query answers a valid live
     header of K at patch time (state LIVE, key K, row below max_entries). The text of such a
     site is commit 1's, unchanged.
   - Every other site emits today's lookup (S6), unchanged: no word, no `ld.const`.
   - `hash_key_words` then counts bound words only.
2. **Delivery-time binding (commit 2) is not built.** It needs the word read on every unbound
   lookup, and that read is what regressed. Its unbuilt code is kept as
   `part2-unbuilt.patch`, outside the branch.
3. **G1 for the variant.**
   - The routing test "starts at 0 unless …" becomes "no word unless the query answers live(K)":
     no declaration and no `ld.const` for each invalid answer.
   - The GPU presets and the three controls run as before. Their word is bound.
   - Existing suites as G1.
4. **G2 for the variant.**
   - (a) Empty dumps are byte-identical on S6 and the variant.
   - (b) The prefilled dumps are byte-identical to commit 1's `-s5` dumps.
   - (b') The unprefilled dumps are byte-identical to S6's `-np-s6` dumps.
   - (c) fsel as before.
5. **Re-timed with the same items, rules and statements.** The variant replaces S5 in the
   items, as `*5`.
   - Predictions: `u5 - u6` within in both cells; `m5 - m6` about as measured.
   - Identical PTX can still time differently between agent binaries (S6's ppk). So if lud's
     `u` still regresses with PTX identical to S6's, the cause is the build and not the word:
     stop and leave both forms for the user.
6. **The analyzer's validity for `u5`.** The routing line must read "constant keys' words: 0
   made, 0 bound".

## G1 for the variant and its freeze (written 12-10 03:14, before its `dump`)

- **G1 passes.**
  - `[hash-map-routing]`: 24 cases, 180 assertions. The rewritten case requires no word and no
    `ld.const` for every invalid answer.
  - nv_attach tests: 112 of 113 pass. `[ptx-failure]` fails, as before.
  - The runtime GPU suites pass. That includes `[gpu-devhash-device]` (31 cases), and with it
    the keyword presets and the three controls, whose word is bound.
- **The variant** is on `proto/map-model-70f7bc1f` as 0d1ee3987, on top of 81d059278.
- **Its freeze:** `builds/s5-0d1ee3987`, agent md5 91032b59b0ec3afab87e752d97a5ab03, server
  ec546a2777229bc5f4317c94f9e93803.
- **Commit 1's outputs** were renamed before the variant's runs, so the variant's runs do not
  overwrite them:
  - logs `out-s5c1-*.log`;
  - `analysis-s5c1.txt`, `g2-s5c1.txt`;
  - dumps `dumpv/*-s5c1`.

Next: `dump` (the variant as `*5`), `g2_s5b.py`, `pre`, `p1`, `p2`.

## G2 for the variant (written 12-10 03:24, before its `pre`)

`g2-s5b.txt`, on the variant's `dump` (`out-s5-dump.log`): 14 units, all rc 0.

**The routing lines:**
- prefilled: "1 made, 1 bound at patch time";
- unprefilled: "0 made, 0 bound".

**Checks:**
- (a) passes. The empty modules are byte-identical to S6's, on ludi and tg.
- (b) passes. The prefilled `mo1533` modules are byte-identical to commit 1's, on ludi, tg and
  fsel.
- (b') passes. The unprefilled `mo1533` modules are byte-identical to S6's, on ludi and tg.
- (c) passes. fsel has 10 blocks per SM on both.

Next: `pre`, `p1`, `p2`, read by `analyze_s5.py` with A1's validity line.

**Note (03:24).** I started `pre`, `p1` and `p2` as one chained run. That would have begun `p1`
before the pre-check was read, so I stopped it during `pre`, in its tg units (no timed unit
had run). Its partial output is kept as `out/s5-pre-20261210-032414-stopped` and
`out-s5-pre-stopped.log`; one leftover `/dev/shm` segment was removed. `pre` runs again alone.

## The variant's pre-check (written 12-10 03:32, before its `p1`)

`s5-pre-20261210-032440`: all 14 units were rc 0, with the right builds and no override.
- The routing lines were as A1 requires, and the 1533 sums were exact.
- tg's "no metric" is `pre`'s one sample, by design.

Descriptive only (one run each):

| | ludi | tg |
|---|---|---|
| `m6` → `m5` | 62.76 → 60.05 ms | 60.71 → 62.94 tokens/s |
| `u6` → `u5` | 56.91 → 57.37 ms | 61.68 → 61.67 tokens/s |

No rule changes. Next: `p1`, `p2`.
