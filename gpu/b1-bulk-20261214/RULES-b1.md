# B1: the record stream's consume step copies runs of slots (2026-12-14)

Written before any build or run of this step. User 12-14: "做批量交付", after the diagnosis
`gpu/rsd-20261214`: the delivery thread copies every record by itself (`write_entry`, about 11 ns
each) and the 4x pass guard holds it to about a fifth of a core, a ceiling of about 17-18M
records per second; mul_mat_vec_q at tg produces about 33M per second and half is dropped.

## The change (bpftime, `nv_gpu_record_stream_agent.*` only)

- A staging slot (tag word + S payload) and a queue entry (header word + S payload) have the same
  size and layout. The consume step finds runs of consecutive written slots (tag non-zero), cut
  by the queue's wrap and by the room, copies each run with one `memcpy`, then writes each
  entry's header word over the tag (`make_entry_header` from the tag's words, as before) and
  zeroes the payload past the record's words only when a record is shorter than S.
- The enqueue becomes a pure function of (staging slots, count, S, epoch, late, queue, QE, prod,
  room) that returns taken / enqueued / no room, used by `consume`, so a unit test can compare it
  with the per-record form byte by byte. Room is computed once per pass, as the per-record form
  effectively did (it loaded the consumer position once). Unchanged: the queue format, the
  consumer, the pass schedule (the 4x guard stays), the device code (the patched PTX is the same
  bytes).

## Checks (in this order; each must hold before the next)

1. Unit test: the bulk and the per-record form (kept in the test as the reference) give
   byte-identical queues and equal counts over random tag patterns (gaps, short records, the
   wrap, room running out mid-run, exiting with exit_keep).
2. Suites as R2: record stream 26/26, other GPU 81/81 + 1/1, nv_attach with only `[ptx-failure]`
   failing (pre-existing); plus the new test.
3. Patched PTX of the block_sched objects (`nb/bpf/bs-ropek`, `bs-mmvq`) identical to R2's
   (no device change).
4. The `rsd` ladder on the new build: drops and passes at 262,144 and at the cap, delivery
   thread CPU at the cap (prof2).
5. Timed, `nb/run_nb.sh` on the new build (B1), passes b1a and b1b, items: tg base, base-aa,
   port-ropek, port-mmvq, neut-mmvq; pp base, base-aa, port-ropek. Keep rule: no item slower than
   R2's (the nb passes n1/n2) beyond the resolution in both passes; the comparison with R2 is
   across rounds, so a run of R2 port-ropek tg and pp is added to each pass (`@r2`).

## Predictions

- Per record about 1-3 ns instead of about 11 (one copy of 24 B and a header store): the
  ceiling rises above the 33M per second produced, so mmvq drops fall to about 0 at the cap and
  at 262,144 (at 262,144 one buffer per 5 ms is 52M per second); the delivery thread under 10% of
  a core.
- port-ropek unchanged within resolution (its records are few).
- port-mmvq: overhead not predicted (more records delivered may cost more memory traffic; it was
  31.7% with half dropped). If drops reach 0 it becomes an equal-output comparison with Neutrino
  (62.8% in n1/n2; neut-mmvq is in the passes again).

## Addendum A1 (after checks 1-4 of the first form, before any timed pass)

- First form (bpftime dcebfb4fc, frozen `builds/b1-dcebfb4fc`): checks 1-3 pass (unit test, suites
  27/27, 81/81 + 1/1, nv_attach 127/128 with only `[ptx-failure]`; patched PTX of bs-ropek and
  bs-mmvq identical to R2). Check 4: mmvq drops 54.3 -> 13.8% at 262,144 and 48.8 -> 5.7% at the
  cap, enqueued 100.8M -> 185.6M; the delivery thread still at about 20% of a core (the guard);
  its samples are `enqueue_slots` 35% and `memcpy` 21.5% of the process. Prediction "drops about
  0" missed.
- `enqueue_slots` reads every staging tag twice (run search, then the copy) from pinned staging.
  Second form: copy a chunk (bounded by room and wrap) at once, then walk the copied entries in the
  queue (written slots kept, gaps closed by moving the following run down), so staging is read
  only by the bulk copy. Same reference test (byte-identical queues and counts), same suites.
- Check 4 again on the second form; the timed passes (check 5) run on whichever form drops
  fewer records at the cap, the other reported.

## Addendum A2 (after check 4 of the second form, before any timed pass)

- Second form (bpftime 83daa3cf2, frozen `builds/b1b-83daa3cf2`): unit test (now: entries handed
  over byte-identical, nothing written past the room; the test's room kept within QE, as in
  consume) and suites as before (27/27, 81/81 + 1/1, nv_attach 127/128 with only
  `[ptx-failure]`). Check 4: drops 3.5% at 262,144 (first form 13.8%), 5.7% at the cap (same);
  enqueued 190.0M / 185.7M of 196.8M; delivery thread still about 20% of a core.
- The timed passes run the second form (fewer drops; equal at the cap). Items per pass: tg base,
  base-aa, port-ropek, port-mmvq (cap, as in the nb round), port-mmvq-s (E 262,144), neut-mmvq,
  port-ropek@r2; pp base, base-aa, port-ropek, port-ropek@r2. Passes b1a and b1b, `-r 5`.
