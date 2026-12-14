# B2: consume chunks cut at 64 KiB; the record stream delivers everything (2026-12-14)

Rules: `RULES-b2.md` (keep rule and its exception written before the runs). bpftime
`proto/map-model-70f7bc1f` ab730e285, frozen `builds/b2-ab730e285`; reference B1
(`builds/b1b-83daa3cf2`, `gpu/b1-bulk-20261214`).

## Change

B1's chunk was as large as the room allowed (up to 8.9M entries, about 214 MB at the cap): the
copy streamed it from DRAM and the header walk streamed it again. B2 cuts each chunk at 64 KiB of
entries (`ENQUEUE_CHUNK_BYTES`), so the walk finds the entries in cache. One line in
`enqueue_slots`; queue format, consumer, guard and device code unchanged.

## Checks

| Check | Result |
|---|---|
| unit test (B1's, now also with chunks cut at 1 KiB and at 1-200 B, i.e. one slot) | entries handed over byte-identical to the per-record form, counts equal, nothing past the room (40,011 assertions) |
| suites | record stream 27/27 (the B1 case extended, no new case), other GPU 81/81 + 1/1, nv_attach 127/128 (only `[ptx-failure]`) |
| pass libraries | byte-identical to B1's (no device change) |

mmvq tg ladder (`-r 2`, 196,849,664 attempts per run):

| Build | E 262,144 | E 8,947,848 (cap) | Passes at the cap |
|---|---:|---:|---:|
| R2 | 54.3% dropped | 48.8% | 96 |
| B1 | 3.5% | 5.7% | 115 |
| **B2** | **0.3%** | **0 (every record)** | 1,155 |

The delivery thread stays at about 18% of a core; its samples are now `memcpy` 26% and
`enqueue_slots` 22% of the process (`out/perf-gen-b2-ecap.txt`).

## Timed passes (`-r 5`, graphs off; `analysis.txt`)

| Item | b2a | b2b |
|---|---:|---:|
| mmvq tg, **B2** | **41.25%, every record** | **40.95%, every record** |
| mmvq tg, B1 (same pass) | 39.51%, 8.2% dropped | 39.36%, 8.3% dropped |
| mmvq tg, **Neutrino** (same pass) | **63.53%, every record** | **62.90%, every record** |
| rope_norm tg, B2 / B1 | 0.80 / 1.10% | 0.96 / 0.59% |
| rope_norm pp, B2 / B1 | 1.94 / 1.11% | 2.11 / 2.64% |
| resolution tg / pp | 0.38 / 0.05% | 0.16 / 0.08% |

mul_mat_vec_q is now an equal-output comparison: both systems deliver all 490,975,232 records
per process; Neutrino costs 62.9-63.5%, ours 41.0-41.3%. That is the overhead the B1 fit predicted
for full delivery (4.27 ms per token + 8.95 ns per record delivered: 11.13 ms per token, 41.1%);
B2's extra time per token is 11.15 / 11.03 ms.

## Against the keep rule

- rope_norm tg and pp: B2 slower than B1 beyond the resolution in one pass each (tg b2b, pp b2a)
  and faster in the other; passes by the rule.
- port-mmvq: the exception allows B2 to be slower than B1 by the records it adds at 8.95 ns each
  plus the resolution: 0.62 / 0.60 ms per token. B2 is slower by 0.78 / 0.71 ms, **over the
  allowance by 0.16 / 0.11 ms in both passes, so B2 fails the rule as written.** Where the gap
  comes from: B2's own points lie on the fitted line (11.15 / 11.03 ms against 11.13); B1's
  reference points in these passes lie 0.19-0.23 ms below it (10.37 / 10.33 against 10.56), so
  the difference is mostly the reference running fast, read from the fit, not shown separately.
  Keeping B2 is the user's decision.

## Predictions against the result

| Prediction | Result |
|---|---|
| drops at 262,144 and the cap under 1% | held: 0.3% and 0 |
| delivery thread about 20% or less | held: about 18% |
| per record about half of B1's | not measured directly; passes per run 10x, the guard's wait shrinks with the work |
| port-ropek no change beyond resolution | held by the rule (each direction once) |
| port-mmvq on the fitted line, about 41% | held: 41.0-41.3% |

## Decision

Kept (user 12-14: "保留 B2"). bpftime ab730e285 + 53d845356; build-cuda and builds/b2-ab730e285
are B2.
