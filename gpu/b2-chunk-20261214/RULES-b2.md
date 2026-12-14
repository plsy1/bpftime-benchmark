# B2: the last drops of the record stream at high volume (2026-12-14)

Written before any build or run of this step. User 12-14: "先解决丢8%的问题吧", after B1 was kept
(`gpu/b1-bulk-20261214`): mul_mat_vec_q tg still drops 5.5-8.2% of about 766k records per token;
the delivery thread is held to about a fifth of a core by the pass guard (no pass sooner than 4 x
the last pass's CPU work), and its samples are `enqueue_slots` 34% and `memcpy` 21%.

## Cause read from B1's profile, and the step

- B1's chunk is as large as the room allows (up to 8.9M entries, about 214 MB at the cap): the
  `memcpy` streams the whole chunk, then the header walk streams it again from DRAM, so each
  record's bytes cross memory twice more than needed. B2 caps a chunk at 64 KiB of entries, so the
  header walk finds them in cache. One line in `enqueue_slots`; nothing else changes (queue format,
  consumer, guard, device code).
- If B2 still drops, the guard is the remaining limit; changing it is a policy choice (how much
  host CPU delivery may take) and goes to the user with B2's numbers, not into this step.

## Checks

1. The B1 unit test (bulk vs per-record, now with chunks cut at 64 KiB: the test's S and n already
   cross several chunks only at small sizes, so the test adds a case with a 1 KiB cap through a
   test-only parameter) and the suites as B1 (27/27 + the new case, 81/81 + 1/1, nv_attach with
   only `[ptx-failure]`).
2. Pass libraries byte-identical to B1's (no device change).
3. mmvq tg ladder at 262,144 and at the cap (`-r 2`), with the delivery thread's CPU series and the
   user-space profile at the cap.
4. Timed passes b2a, b2b (`-r 5`), the B1 item set with B2 as the build and `@b1` references:
   tg base, base-aa, port-ropek, port-ropek@b1, port-mmvq, port-mmvq@b1, neut-mmvq; pp base,
   base-aa, port-ropek, port-ropek@b1.

## Keep rule (written before the runs)

No item slower than its `@b1` reference beyond the resolution in both passes, except: a port-mmvq
item may be slower by at most the price of the records it delivers beyond its reference, at B1's
fitted 8.95 ns per record delivered (per token: 8.95 ns x the extra records per token), plus the
resolution.

## Predictions

- Per record about half of B1's; drops at 262,144 and at the cap under 1%; the delivery thread
  still about 20% of a core (the guard) or less.
- port-ropek: no change beyond resolution.
- port-mmvq: overhead on the fitted line (4.27 ms + 8.95 ns per record delivered), about 41%.
