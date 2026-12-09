# Rules: step S7, a 1533 delivery skips the directory when no key arrived (2026-12-10)

Written 12-10 03:33, before any code of this step.
- **The step.** Plan step S7 (`gpu/opt-plan-20261207/PLAN.md`, section 4). It needs no check.
- **The user's word.** 12-10: "昨晚S6之后继续推进其他步骤 不用问我". Pushing is not covered.
- **The base.** S5's variant, bpftime 0d1ee3987. If S5's variant is not kept by its rules, the
  base becomes S6, 9fea623f1, and this file says so before any timed run.

## The problem (P13)

Every delivery of a device hash map reads the whole directory on the GPU and passes over every
slot on the CPU (`apply_delivery`). The cost follows max_entries, not the keys:
- 0.3-0.5 ms at 512-1,024 rows;
- 7.2-7.8 ms per delivery at the tools' default 262,144 entries (`gpu/hash-build-20261127`,
  S8). That was 1,640-1,770 deliveries and about 12 s per tg128 process, 0.05-0.07 s of the
  application's time per run.

## What is built

1. **A count read first.** Every delivery of a 1533 map starts with a one-thread kernel, in the
   delivery's stream, that reads the block's reservation count with `ld.acquire.gpu` into a
   word of the staging. That word is the staging's tail, beyond `staging_for().total`; the
   layout header does not change. Only then does any directory read start (the next kernel in
   the same stream).
2. **A full delivery, as today.** It is the hash snapshot plus `apply_delivery`, unchanged, and
   it runs unless the skip below holds. After it, the delivery records:
   - the count C read first;
   - whether the mirror holds no CLAIMING slot ("clean");
   - the list of (slot, row) of every live slot in the mirror.
3. **The skip.** It applies when the last delivery of this map was full and clean and the count
   read first equals its C.
   - A rows kernel reads the values of rows 0 .. min(C, max_entries) - 1, with the snapshot's
     loads (shards summed below r, single words above), then the counters and the count.
   - The CPU writes each listed live slot's value into the mirror where it changed (pass A's
     form), then the counters and count status words. Headers, live and refused are unchanged.
   - Nothing in the CPU passes is O(slots).
4. **Stats.** A count of skipped deliveries per map, logged with the exit line. A test accessor
   sums them.
5. **For the tests only:**
   - a hook point between the count read and the directory read (`delivery_count_read`, with C);
   - a switch that reads the count *after* the snapshot instead (the control).

**Why the skip is correct** (the memory model of PTX ISA 8.x; a claim is CAS empty→claiming, then
`atom.acq_rel` add on the count, then `st.release` live):
- A claim whose add is included in C performed its CAS before that add. The count read is an
  acquire that reads the add's value or a later one, so the CAS happens-before the count read.
- The directory read runs in a later kernel of the same stream, so it happens after the count
  read. It therefore sees that slot as claiming, live or refused, never empty.
- If the read sees claiming, the delivery is not clean and the next one is full.
- A key becomes live only after its add. So if a later count read still gives C, no key became
  live since the full read, and the list of live slots is complete.
- Refused keys add to the count too. The host never writes the device directory. A takeover
  registers a new block, whose first delivery is full.
- A claim that has CASed but not added is neither live nor in C. The skip ignores it, as it
  should: it holds no value. Its add changes the count, so the next delivery is full.

## Gates

- **G1 (tests), on the existing delivery harness (`[gpu-devhash-device]` children, as the S5
  tests of the hash build). All runs are prefilled, copied, have GPU adds to existing keys, and
  wait for deliveries.**
  - **`s7-skip`.**
    - The second and later deliveries with no new key skip: the accessor counts them, at least 2.
    - The mirror's values equal the adds exactly after each.
  - **`s7-newkey`.**
    - A GPU insert of a new key makes the next delivery full.
    - The key is in the mirror with its exact value.
    - Later deliveries skip again.
  - **`s7-held`.**
    - A claim held between its CAS and its add (the test writes claiming(K) into a free slot of
      the device directory, and leaves the count alone): the delivery is full and not clean, and
      the next one is full too, though the count did not change.
    - Then the test completes the claim: the count + 1, live(K, row = old count), a value.
    - The next delivery is full, and K's value is exact.
  - **`s7-order`.** The hook between the count read and the directory read makes a new key live
    there (CAS, add, live, value).
    - That delivery must hold K, because its directory read follows the count read.
    - The next delivery is full, because the count changed, and the one after skips.
    - K's later adds must still be delivered exactly.
  - **Control `s7-ctl-order`.** The same, with the switch (the count read after the snapshot).
    - Predicted: the hook runs between the directory read and the count read.
    - The recorded C includes K, so the next deliveries skip, and K is never in the mirror.
    - The child must show exactly that: K missing after 3 deliveries, all of them skipped after
      the first.
  - **Existing suites.** `[gpu-devhash-device]`, `[gpu-devhash-cpu]`, nv_attach (except
    `[ptx-failure]`) and the other runtime GPU suites pass.
- **G2 (static).** None: no patched PTX changes. Before timing, check that the S7 build's dumps
  of the timed probes are byte-identical to the base's.
- **G3 (every timed run).**
  - The 1533 sum of key 0 equals the executions: it is equal on both builds within a pass.
  - The exit log line shows the deliveries and, on S7, how many skipped.

## Timed passes

- **Cell:** tg only. llama-bench `-p 0 -n 128 -r 5`, `mul_mat_vec_q`, one process per item per
  pass, µs per token. Deliveries follow tg's syncs. lud has none mid-run.
- **Items** (base = S5's variant, 7 = S7):
  - `e5`, `ea5`, `e7`: the empty probe.
  - `b5`, `b7`: a 1533 probe on a 262,144-entry map, `pt_mo5`'s 1533 probe built with
    max_entries 262,144, key 0 prefilled, so no new key ever arrives.
  - `s5`, `s7`: the same probe on the 64-entry map (`optck/bpf/mo1533_tgk`), prefilled. This
    is the regression item: every delivery now has one more launch.
- **Also read:** each run's per-delivery time from the exit line (µs in all / deliveries), and
  the skipped count.
- **Passes:** `dump` (untimed), `pre`, `p1`, `p2`, as before.

## Reading (committed now)

- **Resolution and "beyond"** as S5 (µs per token; A/A, `e5`'s pass shift, the items' pass shifts
  and sample spreads).
- **Statements:**
  1. **The empty probes unchanged:** `e7 - e5` within. If not, the costs' difference is
     reported as well.
  2. **S7 gains on the large map:** `b7` below `b5` beyond resolution. The per-delivery time is
     reported beside it.
  3. **The small map:** `s7 - s5`, reported.
  4. **No regression:** on no item is the S7 form above the base beyond resolution. A
     regression stops the step: it is not kept as built.
- **Bound (S8 of the hash build):** about 0.05-0.07 s per tg128 run on the large map, and per
  delivery from 7.2-7.8 ms toward the small map's 0.3-0.5 ms.

## Not concluded here

- Maps whose keys keep arriving: every delivery stays full, and pays the extra count read.
- Processes that do not deliver mid-run.
- The acceptance of section 5.

## G1 first run (written 12-10 04:23, after the first run of the S7 tests)

- **The correct form passes all four children.**
  - `s7-skip`: 4 skipped deliveries over two rounds of adds, 0 wrong values.
  - `s7-newkey`: 4 skipped after the new keys, 0 wrong.
  - `s7-held`: 0 skipped while the claim was held, 5 after, 0 wrong.
  - `s7-order`: the hook ran; K is in the mirror with 777; 0 wrong.
- **The control's mutation behaved as predicted in substance.** With the count read after the
  directory, the hook ran and K never reached the mirror.
- **Its count prediction was wrong.** "The 3 quiet deliveries all skipped" counted 6 skips,
  because timer deliveries (every 20 ms while busy, 200 ms when idle) run beside the sync-driven
  ones. The prediction ignored them; the mutation is not changed.
- **The correction.** The two order children set `BPFTIME_GPU_DELIVERY_BUSY_MS` and
  `BPFTIME_GPU_DELIVERY_IDLE_MS` to 10^6 before the agent registers the map. Then only the
  application's syncs cause deliveries, and the prediction stands as written: K missing, the 3
  quiet deliveries skipped.

## G1 outcome and the S7 freeze (written 12-10 04:36, before `dump`)

- **The order children's wait.** With timer deliveries off, D16's wait ("then one more
  delivery") never ended: `s7-order` logged "delivered: false" and failed on the wait only. Its
  values were right: K delivered with 777, then 2 of 3 skipped. The two order children now wait
  only for the delivery that covers each sync. Nothing else changed.
- **An existing test counted the loads of the whole snapshot module.** That module now holds the
  two new kernels. The test checks each kernel apart:
  - the snapshot as before;
  - the count kernel: one acquire;
  - the rows kernel: 4 relaxed loads, no acquire.
- **G1 passes.**
  - `s7-skip`, `s7-newkey`, `s7-held`, `s7-order`: 0 wrong values. Skips as required: 4; 4
    after the new keys; 0 while held and 5 after; K delivered and 2 of 3 skipped.
  - The control `s7-ctl-order` failed exactly as predicted: K not in the mirror, the 3 quiet
    deliveries skipped.
  - `[gpu-devhash-device]`: 33 of 33 pass.
  - nv_attach: 112 of 113 pass; `[ptx-failure]` fails, as before.
  - The other runtime GPU suites pass.
- **S7** is on `proto/map-model-70f7bc1f` as 15199111a, with docs in the GPU maps README.
  CLAUDE.md's 1533 rules were added in the next commit.
- **The freeze** is in `builds/s7-15199111a`: agent md5 491220e41d161bc1e584df74457b924f, server
  ed74953bf4433e40f691510d1d019de2.

Next: `dump` (G2: the timed probes' PTX byte-identical on both builds), `pre`, `p1`, `p2`.

## G2 outcome (written 12-10 04:41, before `pre`)

`g2-s7.txt`. The dumps are from `out-s7-dump.log`: 6 units, all rc 0. In each, the 1533
routing line had the word made and bound, and the sums were exact (3,161,849,856 with `-r 1`).

**G2 passes.** The probed modules of `empty_tgk`, `big1533_tgk` and `mo1533_tgk` are
byte-identical on S5's variant and S7.

The dump runs' exit lines, descriptive only (one untimed run each, `-r 1`):

| map | build | deliveries | per delivery | skipped |
|---|---|---|---|---|
| 262,144 entries | S5 | 385 | 7,260 µs | |
| 262,144 entries | S7 | 754 | 702 µs | 753 |
| 64 entries | S5 | 518 | 436 µs | |
| 64 entries | S7 | 597 | 580 µs | 596 |

On the small map a skipped delivery takes longer than a full one did: it makes two launches, the
count read and the rows read. The timed passes read the application's side.

Next: `pre`, then `p1`, `p2`.

## Pre-check outcome (written 12-10 04:47, before `p1`)

`s7-pre-*`: all 7 units were rc 0, with the right builds and no override.
- The 1533 items had the routing line with the word bound, exact sums, and the exit delivery
  line.
- "no metric" is `pre`'s one sample, by design.

Descriptive only (one run each, `-r 1`):

| map | build | deliveries | per delivery | skipped |
|---|---|---|---|---|
| 262,144 entries | S5 | 383 | 7,221 µs | |
| 262,144 entries | S7 | 500 | 632 µs | 499 |
| 64 entries | S5 | 498 | 427 µs | |
| 64 entries | S7 | 505 | 586 µs | 504 |

No rule changes. Next: `p1`, `p2`.
