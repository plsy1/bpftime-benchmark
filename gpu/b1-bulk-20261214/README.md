# B1: bulk delivery in the record stream's consume step (2026-12-14)

Rules: `RULES-b1.md` (A1 and A2 written before the timed passes). bpftime
`proto/map-model-70f7bc1f`: dcebfb4fc (first form), 83daa3cf2 (second form, timed); frozen
`builds/b1-dcebfb4fc`, `builds/b1b-83daa3cf2`. Cause it addresses: `gpu/rsd-20261214` (one copy
per record under the 4x pass guard held delivery to about 17M records per second).

## Change

The consume step no longer calls `write_entry` per record. Staging slots and queue entries have
the same layout (8-B word + S payload), so `enqueue_slots` copies each chunk of slots (bounded by
the room and the queue's wrap) with one `memcpy`, then walks the copied entries in the queue:
the header replaces the tag, a short record's tail is zeroed, unwritten slots are closed up by
moving the next run down. First form: search runs in staging, then copy (read staging tags twice);
second form: copy, then compact (staging read only by the copy). Queue format, consumer, pass
schedule and device code unchanged.

## Checks

| Check | Result |
|---|---|
| 1 unit test: bulk vs the per-record form (reference kept in the test), 400 random patterns (gaps, short records, wrap, room running out) | entries handed over byte-identical, counts equal, nothing written past the room (43,095 assertions) |
| 2 suites | record stream 27/27, other GPU 81/81 + `[cuda-no-device]` 1/1, nv_attach 127/128 (only `[ptx-failure]`, pre-existing); both forms |
| 3 patched PTX of bs-ropek and bs-mmvq | identical to R2 (sha256, `out/dump-sha256.txt`); pass libraries byte-identical to R2's |
| 4 mmvq tg drops, one run each | below |
| 5 timed passes b1a, b1b | below |

Check 4 (`-r 2`, 196.8M attempts per run):

| Build | E 262,144 | E 8,947,848 (cap) | Delivery thread |
|---|---|---|---|
| R2 | 54.3% dropped | 48.8% | 20.3% of a core |
| B1 first form | 13.8% | 5.7% | about 20% |
| B1 second form | 3.5% | 5.7% | about 20% |

The delivery thread is still held to about a fifth of a core by the 4x guard; its samples are
now `enqueue_slots` 34% and `memcpy` 21% of the process (`out/perf-gen-b1b-ecap.txt`).

## Timed passes (second form, `-r 5`, graphs off; `analysis.txt`)

| Item | b1a | b1b | Reference |
|---|---:|---:|---|
| rope_norm tg, B1 | 1.04% | 1.07% | R2 in the same pass: 0.79 / 0.87% (resolution 0.06 / 0.31%) |
| rope_norm pp, B1 | 2.45% | 2.48% | R2 in the same pass: 2.57 / 2.30% (resolution 0.06 / 0.45%) |
| mmvq tg, B1 at the cap | 39.50%, 8.0% dropped | 39.48%, 8.2% dropped | R2 (nb n1/n2): 31.6 / 31.9%, 52% dropped |
| mmvq tg, B1 at 262,144 | 40.45%, 6.2% dropped | 40.67%, 5.5% dropped | |
| mmvq tg, Neutrino | 62.88%, all | 63.18%, all | nb n1/n2: 62.9 / 62.7% |

- mmvq: B1 delivers about 704k records per token against R2's 366k and costs 26.3 ms per token
  against 23.3: about 3.0 ms for 338k more records, about 9 ns per extra record delivered. On the
  Orin the copies share DRAM with the GPU; where the 9 ns go is not separated.
- rope_norm tg: B1 0.20-0.25 points above R2 in both passes, beyond the resolution in b1a only.
  Not established: R2 itself moved from 0.55-0.62% (nb n1/n2) to 0.79-0.87% here, a shift of
  the same size.

## Cost per record delivered (a fit across both builds, after the passes)

Extra time per token over the tg base (15.93 ms) against records delivered per token, mmvq tg,
all 15 runs of R2 and B1 (both forms; the rsd and B1 ladders, nb n1/n2, b1a/b1b):

| Run | Delivered per token | Extra ms per token | Fit |
|---|---:|---:|---:|
| R2, E 32,768 | 124,442 | 5.46 | 5.39 |
| R2, E 262,144 | 349,806 | 7.36 | 7.40 |
| R2, cap | 392,058 | 7.76 | 7.78 |
| R2, nb n1 / n2 | 366,267 / 366,403 | 7.53 / 7.55 | 7.55 |
| B1 first form, E 262,144 | 660,119 | 10.20 | 10.18 |
| B1 second form, E 262,144 | 739,190 | 10.91 | 10.89 |
| B1, b1a / b1b at the cap | 704,465 / 703,491 | 10.53 / 10.51 | 10.58 / 10.57 |

(all 15 rows in the script output; largest residual 0.14 ms.) One line fits every build: about
**4.27 ms per token for the 766k attempts plus 8.95 ns per record delivered**. B1 is not slower
per record; it pays the same price per record for about twice the records. rope_norm pp, where
both builds deliver every record, costs the same (2.45 / 2.48% against 2.57 / 2.30%).
Extrapolated to full delivery (an estimate, not a run): about 11.1 ms per token, about 41% against
Neutrino's 63% with every record.

## Against the keep rule (check 5)

The rule: no item slower than R2 beyond the resolution in both passes. **B1 fails it on
port-mmvq** (39.5% against R2's 31.7%, from the nb passes), and the rule as written has no
exception for records that R2 dropped and B1 delivers (S10's acceptance round had such an
exception, written before its runs; this one does not). rope_norm tg passes by the letter (beyond
resolution in one pass only). Keeping B1 is the user's decision; by the fit above, the 8 points
are the price of the extra records at the same cost per record, not a slower path.

## Predictions against the result

| Prediction | Result |
|---|---|
| 1-3 ns per record, drops about 0 at the cap and 262,144 | missed: 5.5-8.2% still dropped; delivery still guard-bound |
| delivery thread under 10% of a core | missed: about 20% (the guard sets the duty, not the work) |
| port-ropek unchanged | pp unchanged; tg 0.2-0.25 points above R2 in both passes |
| port-mmvq overhead not predicted | 39.5-40.7% |

## Decision

Kept (user 12-14, after the fit: "保留 B1"). bpftime 8dac5b074 adds the implementation note
(`runtime/src/bpf_map/gpu/README.md`, "Record stream bulk consume") and a CLAUDE.md rule.
`build-cuda` is B1; frozen `builds/b1b-83daa3cf2`.
