# Ledger of revision 2: one entry per finding (2026-11-30)

`DESIGN-v2.md` is `SYNTHESIS.md` after two revisions. This ledger has one entry for each of the
78 findings in `../refute-findings.md` (lenses F, MM, BLD, R, IL, CC; the seventh lens, the
state explorer, returned its findings through the model in `../c3/` and they are the readings
named in IL-1, IL-2, IL-5, IL-8).

Who decided what. The first revision took 47 findings: IL-1 to IL-11, R1 to R4, R7 to R18,
MM-1 to MM-9, F1, CC-1, CC-2, CC-6, CC-13, CC-14, CC-15, CC-18, BLD-1, BLD-3, BLD-4. The second
revision took the other 31: F2 to F12, BLD-2, BLD-5 to BLD-9, R5, R6, CC-3, CC-4, CC-5, CC-7 to
CC-12, CC-16, CC-17, CC-19. Its entries are marked "(second revision)"; where it has something
to add to an entry of the first, the addition is marked the same way and the first revision's
text is left as it stood. Each entry gives the verdict, the reviser's own check (what was
opened or run; not the reviewer's word), and where `DESIGN-v2.md` answers it. Totals: 76
accepted, 2 accepted in part (R10, F8), 0 rejected.

Model runs cited as V..., VC..., A... are in `../c3/v2-output.txt` (made by `../c3/v2_runs.py`,
31 runs, 771 s, every run "as listed"); "room" is the arithmetic section of the same output.
Every model figure quoted here and in `DESIGN-v2.md` was checked mechanically against that file
after the last run. Figures cited as FIG-n are in `../c3/v2-figures.txt` (made by
`../c3/v2_figures.py`: arithmetic on cited inputs, no measurement). The second revision ran
nothing else: it changed no row of the switch table, no room rule and no step of the exit
delivery, so the model runs were not repeated (DESIGN-v2.md, C3, "After the second revision").
Line numbers of SYNTHESIS.md are those the findings use. `T` = `W/step0b/c5-guarantees/docs/text`.

Same defect under several ids (named in each entry): IL-1 = MM-9 = CC-18 (row O1); IL-2 = R7;
IL-3 = R15 = CC-18 (self-check); IL-4 and CC-18 (hold); IL-7 = R17 (2) = CC-18 (X before R);
IL-8 (a) and CC-18 (row R's job kind); IL-5, IL-6, R4, CC-2 (room rules; F1 is the PAD part);
IL-10 = R12; R13 = CC-13; R8 and CC-1 (stuck slot); R17 (1) = MM-5 (3) = CC-6 (CLAMP in row R,
"every state"); BLD-1 = CC-14 (2); BLD-4 (a) = CC-14 (3); BLD-4 (b) = R18. From the second
revision's share: R5 = CC-7 (`dropped_after`); F2 and CC-19 (6) (the budget's hidden
conditions; IL-11 is the guard's definition); F6 (e) and CC-12 (the summary quotes the
non-default cost row); F3 and CC-19 (1) (19M/s); CC-9 and 12.3 (the in-call price); BLD-2 with
BLD-4 (b) = R18 (a fatbin left unprobed without a status word: different words, one family);
CC-3 (2) and CC-16 (5) (the threshold on blocked passes); CC-10 (C4, C6) and BLD-8 (the same
checks, from the harness side); CC-5 and CC-10 (C5's rules).

---

## Interleavings (IL)

**IL-1** (row O1 lacks `lap[it]++`). **Accepted.** Same defect as MM-9 and CC-18.
- Check: SYNTHESIS.md line 485 against 480 and 505: the row writes LAP = lap + 1 into the word and
  leaves `lap[it]`. Run A2 (the text as printed, on the patched model with every new switch off)
  gives CHAIN_FAULT at depth 34 and a liveness failure, as the reviewer's model did; control VC2
  (every v2 rule except this one) gives CHAIN_FAULT at depth 39 and the liveness failure.
- Answer: 4.3, bookkeeping of row O1 ("the offer of `it`, as row S offers O").

**IL-2** (OPEN published as the peek). **Accepted.** Same defect as R7.
- Check: lines 778 and 199 (the header holds the peek). Control VC5 (every v2 rule but this one):
  ATT_overstated at depth 6, ID1_complete at depth 11. I found one more case the finding does not
  name: with OPEN repaired, a quiet pass that takes row R on a closed word still published too
  little, because row R did not harvest (run A4 on the unmodified model: 480 such transitions;
  control VC6: ID1_quiet at depth 19).
- Answer: 4.3 step 4 (`left`) and row R's harvest; 6.2 (row OPEN, "When the words are exact"). The
  identity is now checked at every quiet pass, complete or not (model kind ID1_quiet).

**IL-3** (UNACCOUNTED_MAX cannot be computed). **Accepted.** Same defect as R15 and CC-18.
- Check: 5.7 line 727 (`done` reset at each seal), 2.4 lines 197-199 (no `done` in the header),
  4.3 step 4 (the header is written before the scan). The reviser's scenario in v2-output.txt
  gives differences 0, 0, 0 with the new word; control VC3 (in-flight rule removed) fires
  SELFCHECK at depth 12, so the check can fail.
- Answer: 4.4 (`taken`), 2.4 (staging header), 6.2 (self-check, also what it cannot see).

**IL-4** (`hold` reset only by row S). **Accepted.** Named in CC-18 as well.
- Check: rows as printed; recmc-output.txt's cycle scenario with the reset in S: closed 6 of 12
  periods in every pattern. Scenario in v2-output.txt with the reset at the close: 4, 3 and 6 of
  12. The finding's second remark (`hold` also grows without a grant) is kept as the rule and
  stated in row B1.
- Answer: 4.3 (bookkeeping of B1, B2, X, O1); 4.5 ("Meanwhile": one period out of three or four,
  one out of two under overload).

**IL-5** (rows R and O2 issue jobs whatever the credit). **Accepted.** Family of R4 and CC-2.
- Check: `late_ok` occurs at lines 426, 431, 481, 483, 485 only; recmc-output.txt T3, T3b, T4 give
  co_take. The byte figure recomputed: 786,528 - 168 - (48 + 32,768 x 24) = -120.
- Answer: 4.3 (row O2 under `late_ok`; row R's job runs only in a pass with a scan kernel; "What a
  job needs"); 4.2 room rules 1 and 2 and the scan-kernel rule (an owed job keeps 3 HDR + n REC
  reserved; "room" prints avail 248 B after the reviewer's case instead of -120).

**IL-6** (no room rule for LOSS frames). **Accepted.** Family of R4 and CC-2.
- Check: P5 lines 446-448 has no condition; recomputed (1,581,056 - 1,024 - 2 x (524,336 + 168))
  / 168 = 3,160 passes.
- Answer: 4.2 room rule 5 (at most one unread LOSS frame of an owner at the end of the queue;
  FINAL_RESERVE for the final frames only; FRAMES_SKIPPED); 7.5; a build test over 10,000 passes
  in 13. "room" asserts the rule in every enumerated state.

**IL-7** (row X before row R). **Accepted.** Same as R17 (2); named in CC-18.
- Check: lines 478-479 against 495-496; recmc-output.txt M3 has "row X seals while an earlier
  FIRST job is unscanned" 1,503 times; run A3 reproduces it; in V3 and V3b (v2 rules) the line is
  absent. The scenario "exit over an owed FIRST job" prints both orders.
- Answer: 4.3 (row order: R first; row X's overshoot by the state of the other buffer); 6.4 (the
  exit sequence repeats closing passes until closed and nothing owed).

**IL-8** (row R and `scan_pass` unspecified). **Accepted.** (a) is named in CC-18.
- Check: step 1 (line 467) against row R (479); recmc-output.txt T6 (job words left untouched):
  LIVENESS.
- Answer: 4.3 step 1 (owed = FIRST only), step 4 (`job_pass` = `pass` in every row), row X (no job
  when `n` = 0); 4.4 (unconditional `scan_pass` store; a job is run only if `job_pass` equals the
  kernel's pass).

**IL-9** (in-call loop conditions). **Accepted.**
- Check: lines 456-459 against rows B1, B2 walked by hand on the printed table: a B1 pass seals
  nothing, takes nothing and repeats no job, so the loop ended there.
- Answer: 4.2, "In-call mode" (continue after a granted B1, after O1; row R once per call); PS4
  (two scan launch errors in a row: READER_STATE = failed).

**IL-10** (failed enqueue of the staging copy). **Accepted.** Same as R12.
- Check: P3-P4 (lines 430-440) name three failures, not this one; with `scan_pass` = `job_pass`
  row R cannot fire. Not in the state model (it has no copy task).
- Answer: 4.2 PS4 (the pass stays in flight, only the copy is retried); 5.6 row 11a; build test.

**IL-11** (the guard's "duration" undefined). **Accepted**, with the first of the two offered
repairs in a narrower form.
- Check: line 399; LAST_PASS_NS had no definition in 7.2. Recomputed: 10 ms x 4 = 40 ms, 0.54
  passes per 21.6 ms token.
- Answer: 4.1 (guard on the pass's own CPU work, PASS_WORK_NS; why device time is not in it);
  7.2 words 35 and 45. Touches F2: its condition becomes "own CPU work at most 0.5 ms".
- (second revision) With the guard on CPU work only, F2's one condition splits in two: a pass
  must complete within the period (PS0) and its own work must stay at or below 0.5 ms. The
  budget is written with both in 4.7; I agree with the narrower guard and left its text.

## Reader side and accounting (R)

**R1** (a normal exit is not exact). **Accepted.**
- Check: 6.4 lines 813-814 against A9 lines 1091-1092. The model reaches the class: run V3 ends
  26,149 transitions with attempts counted after the counting pass was launched, 25,786 of them
  with the published ATTEMPTS below the attempts made. The `pt_exitfast` row the reviewer cites I
  did not open.
- Answer: 6.4 ("What EXIT_DELIVERY = 1 does and does not say", EXIT_QUIET as evidence); 6.2;
  section 1; A6; 12.1 item 9; decision 12.

**R2** (who sees a kill). **Accepted**; part (3) in its smaller form.
- Check: lines 815-817 and 939-940 (probe in the batch poll and at the next claim only); C8's
  rule may leave stage one with the old symbol and the status keys.
- Answer: 6.4 (probe in the lookup of STATE, in both polls, at the next claim; change of STATE by
  compare-and-swap on GENERATION); 7.3; 7.2 (LAST_PASS_NS a time stamp); 2.5 (NORING_STARTED,
  NORING_EXITED). The table of claims for processes without a slot is decision 10 (ii). The
  liveness rule itself is quoted from BLD-5 ("lock free and holder not alive") and left to it.
- (second revision) The rule is spelled from the 1533 code in 6.4 ("The claim, as 1533's code
  has it"); see BLD-5.

**R3** (reclaimed slot). **Accepted.** Its part (c), the fault words, is also in CC-15.
- Check: 7.2: words 7-21 include CONSUMED (10, consumer-written), OPEN (11), PENDING (12); words
  31-34 are outside the fold; the frame header (lines 217-224) has no generation.
- Answer: 6.4 last bullet (fold by name; maxima and sums for the fault words; LOST_WITH_OWNER;
  QUEUE_RECORDS and CONSUMED belong to the slot; START frame by every owner; claim check before
  `prod_pos`); 2.4 (generation in `flags`); 7.3, 7.4 (order key with generation).

**R4** (P1 budgets data frames only). **Accepted.** Family of IL-5, IL-6, CC-2; adds to F1.
- Check: P1 line 421 takes 1,024 B once; P5 writes a LOSS frame per pass; a buffer can need three
  headers (DENSE, SPARSE, a later LATE) where the grant held two.
- Answer: 4.2 room rules 1-7 (G = 3 HDR + CAP REC; FINAL_RESERVE apart; DROP_NO_ROOM as the
  counted fallback). "room" enumerates the rules on narrowed queues: no rule broken, smallest
  avail 0 B.

**R5** (`dropped_after`). **Accepted** (second revision). Same defect as CC-7.
- Check: SYNTHESIS.md 3.2 (after the buffer is full an attempt leaves at W1 through F1 and never
  touches the word) against line 224, 6.3 and the batch struct: two meanings for one field. My
  arithmetic for A3: 24,510,464 attempts per token over 10.7-10.9 laps, less 32,768 kept, is
  2.22-2.26 million refusals per lap, of which the field holds only the overshoot.
- Answer: the field is renamed `overshoot_after` and defined once, in 2.4 (what it counts, how
  the agent computes it from two staging headers, which frame carries it, what happens to a lap
  that writes no frame, and that it is not the lap's refusals); 4.2 PS5; 6.2 (two rows: "exactly
  placed" withdrawn); 6.3 rewritten (what places loss: LOSS frames per pass interval, per
  producer; closed-word attempts in LOSS frames only); 7.3 (struct comment); 9 item 7; decision
  4. The reviewer's optional per-shard refusal count per data frame is not taken: the 48-B
  header has no room, and a 56-B header is decision 22. His point (4), the LOSS frame's place,
  was met by the first revision's room rule 5.

**R6** (unchanged loaders; the shim shows no loss). **Accepted** (second revision).
- Check: [opened] `W/proto/rec/pt_loader_rec.c:35, 268, 309-314, 412-427` (it selects its map by
  type 1527, sleeps otherwise, and dumps keys 0 .. max_entries - 1 of the other maps);
  `kernelretsnoop.c:89-111` (map by name; it works) and `:42-55` (its callback prints and
  flushes per record); `nv_gpu_ringbuf_map.cpp:95-102` (today's warning when drops grew).
- Answer: 7.3 ("The old symbol as a shim: what an unmodified loader really gets": which loaders
  run unchanged, what the callback carries and what it drops, what is shown of loss: a warning
  line per call when a DROP word advanced, lines for STATE frames and a DIED producer, the
  liveness probe); 7.1 (both rows); 7.4 (late records unmarked through the shim); A6 (new row);
  12.2; decision 6 (shim or EINVAL; the harness loader's one-line change is the user's to
  allow); a build test in 13. "Unchanged loaders" is withdrawn for `pt_loader_rec`.

**R7.** **Accepted.** Same defect as IL-2; see there.

**R8** (SYNCS_COVERED can stop; STUCK_SLOTS not computable). **Accepted.** Subject of CC-1.
- Check: P6 with 4.5 (never complete again); the definition at line 894 cannot be met; the hook
  has one counter for five functions ([opened] `probed_launch_activity.hpp:68-77`).
- Answer: 4.5 ("A stuck slot": two marks for context synchronizes; why SYNCS_COVERED stays sound
  under a wrong classification); 4.2 PS6; A9 ((c) stated); 7.2 words 27, 46; C7 (count by
  function). I used "a context synchronize that began after the sealing pass was consumed", not
  the reviewer's "returned": a kernel launched while the call was in progress is not covered by
  it. New and outside the model; needs a change of the hook (open point for section 10).

**R9** (PAD cannot fill a short tail). **Accepted.**
- Check: 48-B header, 8-byte alignment: tails of 8-40 B exist. The cited ring-buffer code I did
  not open.
- Answer: 4.2 room rule 4; 2.4 (PAD = its first 8 bytes).

**R10** (CONSUMED and ENQUEUED around a death). **Accepted in part.**
- Check: 7.3 lines 934-936 and line 786 (two stores on the consumer side); P5 (prod_pos, then the
  words).
- Answer: declared, with the order of the stores fixed: 6.2 (row CONSUMED), 6.4 ("one pass behind
  the queue"), 7.3 (REPLAY flag). Not taken: a cumulative record count in every frame header; it
  would make the header 56 B and change every byte formula the figures use. Open point.
- (second revision) The untaken part is now decision 22 (48-B or 56-B frame header), with
  what each option leaves inexact. I agree with not taking it into stage one.

**R11** (no consistent set of status words). **Accepted.**
- Check: 7.2 lines 910-912: one increment of DELIVERIES after the stores, so equal values around
  a read do not exclude a pass in between.
- Answer: 6.2 ("How a tool reads a consistent set"); 7.2 word 42 (SEQ); 4.2 PS5.

**R12.** **Accepted.** Same as IL-10; see there.

**R13** (two statements about a queue without room). **Accepted.** Same as CC-13.
- Check: lines 408-409 against 426-428 and the table at 396.
- Answer: 4.1 (new table row: counters-only passes at 20 / 200 ms, the 2 ms wake reads `cons_pos`
  only; the paragraph after the table). The cost is an [estimate]; C4 (f) has its rule.
- (second revision) I changed one number in the first revision's C4 (f): its lowest threshold,
  0.5%, is below the 0.6% the llama-bench method resolves (CC-5), so the bands are now "not
  clearly above 1%", "clearly above 1% and not clearly above 2%", "clearly above 2%".

**R14** (IN_FLIGHT_BOUND after a failed reader). **Accepted.**
- Check: line 439; by the table the buffer a failed pass opened takes CAP more records.
- Answer: 4.2 PS4; 6.2 (row IN_FLIGHT); 6.4; 7.2 word 39; A6. The kill bound is tightened to
  2 x NSH x CAP with its argument (both reviewers who looked at it call 3 x loose).

**R15.** **Accepted.** Same defect as IL-3; see there.

**R16** (SPARSE record tails). **Accepted.**
- Check: line 227 (S bytes per record) against line 510 (w words copied).
- Answer: 4.2 PS5; 2.4 (frame comment); 7.3 (valid length; the old symbol passes 8 x words).

**R17** (CLAMP in row R; X before R). **Accepted.** (1) = MM-5 (3) = part of CC-6; (2) = IL-7.
- Check: line 479 has no action; control VC6 (row R without CLAMP and harvest: ID1_quiet); run V6b,
  where the CLAMP of row R fires 384 times with no violation.
- Answer: 4.3 (row R); 2.3 ("what lowers COUNT").

**R18** (PRODUCERS_REFUSED on every early return). **Accepted.** Same as BLD-4 (b).
- Check: [opened] `bpf_attach_ctx_cuda.cpp:637-646, 696-700, 708-714`: log line and return.
- Answer: 6.5; A6.

## Memory model (MM)

**MM-1** (the lap bits check the commit word only). **Accepted.**
- Check: the test of 4.4 (line 509) compares lap, words and index; no payload word enters any
  fault counter. The reviewer's execution passes that test.
- Answer: 5.4 ("The limits of the lap bits, stated"); 2.3; 5.6 row 16a; 5.8; R.2 row; 12.1 item
  1; section 1 ("Not claimed"). The trailer check and the per-slot claim are options of decision
  15, not taken.

**MM-2** (`.exch.u64` is not a form). **Accepted.**
- Check: `T/ptx-isa.txt` L26537 (`.exch ... .type2`) and L26551 (`.type2 = { .b32, .b64,
  .b128 }`). I did not run ptxas (outside this task's limits); that the `.b64` form assembles is
  the reviewer's run.
- Answer: 4.3 step 3; 2.2; 5.2 (row seal); R.2 row; C2 (what is left: its SASS).

**MM-3** (strong reset of `done`). **Accepted.**
- Check: P6 (L7187: `red` is not a read), P64 (L7593: "overlap and are morally strong"), P40
  (L7443), opened.
- Answer: 2.4 (forms of every reader-state word); 4.3, 4.4; 5.2 (row "reader state": required
  for `done`, uniform elsewhere).

**MM-4** (tags more generous than the basis; readings left out). **Accepted**, all seven parts.
- Check: `F/basis.md` steps 3, 4, 6; `T/cpg-asynchronous-execution.txt` L556.
- Answer: (a) 5.3 first use, 2.2; (b) 5.2 staging row; (c) 5.3 link (b); (d) 4.6; (e) 5.6 row 8,
  A9; (f) 5.2 rows scan acquire, take, counters; (g) 5.6 row 8, 5.8; all in 5.8 and 12.1 item 10.
  An init kernel that would remove (a) is offered (11.2, decision 15), not taken.

**MM-5** (graph clause; overshoot wording; "every state"). **Accepted.** (3) = R17 (1) = part of
CC-6.
- Check: L7499 in `T` and L7159 in the 13.2.2 copy.
- Answer: P92 defined at the top; 5.3, 5.5, 5.6 row 8, A9; 5.5 reworded; 2.3.

**MM-6** (C1's rules). **Accepted.**
- Check: followed the chain with the claim: release compare-and-swap, direct read by the claim
  (P44), no P47 or P48 in it.
- Answer: 13 C1; 12.1 item 2; decision 15.

**MM-7** ("P2 before P3"). **Accepted.**
- Check: P2 and P3 in `F/basis.md` are L7113 and L7159, not the pass steps.
- Answer: pass steps relabelled PS0-PS6 (4.2, the word list, a note at R.1); A9's citation.

**MM-8** (P26 is a condition on the whole program). **Accepted.**
- Check: L7385; `F/basis.md` step 2 (the JIT's two 32-bit accesses).
- Answer: 5.1 (the precondition, stated as not checked); 5.8; 12.1 item 10.

**MM-9.** **Accepted.** Same defect as IL-1; see there.

## Figures (F)

**F1** (the grant test ignores the PAD). **Accepted.** R4 and CC-2 add to it (the frames and
headers the grant test left out besides the PAD); R9 is the PAD's own size.
- Check: "room" recomputes the reviewer's state: PAD 481,056 + frame 524,336 = 1,005,392 against
  881,056 B free. Under the new rules the frame is split after 30,063 records with no pad;
  524,384 B are written.
- Answer: 4.2 room rule 4 (split at a record boundary; WRAP charged in rules 2 and 3); rule 6;
  section 1.

**F2** (branch (i) and the 4-times guard). **Accepted** (second revision). CC-19 (6) is the same
point from the tags' side; IL-11 defined the guard.
- Check: recomputed `E` / max(period, ...) (FIG-3): own work 0.6 ms gives 13.65M/s, 1.0 ms
  8.19M/s, a 2 ms completion under a 4-times rule 4.10M/s, as the reviewer has it [v3: wrong
  as stated: the guard multiplies own CPU work, not the completion time; 4.10M/s is own work
  of 2.0 ms or a completion time of 8 ms, and a 2 ms completion gives 16.4M/s (FIG-16 in
  `../c3/v3-figures.txt`; verification item figures-11)]. After IL-11
  the guard reads CPU work only, so two rules cap the rate, not one: PS0 (completion) and the
  guard (4 x PASS_WORK_NS). PASS_WORK_NS is unmeasured; I built an [estimate] from the launch
  and copy figures of `F/delivery.md` b5 (FIG-3): 0.15-0.35 ms at the default, 0.28-0.50 ms at
  `E` = 65,536, 0.37-0.60 ms for 56-B records.
- Answer: 4.7 (the formula with both terms; both conditions of `E` / 2 ms; the estimate); 8
  ("How many passes complete": branch (i) with both conditions); A2, A3, A4, A7; C4 (b) (a rule
  on the achieved period with contiguous regions) and (b2) (a rule on PASS_WORK_NS); decision 2
  (c); R.2 row. The reviewer's "80% within 2 ms" test is replaced, as he asks.

**F3** (19M/s as a capacity). **Accepted** (second revision). CC-19 (1) names the same figure.
- Check: [opened] `R/rec-current-20261128/README.md:166` (15,711,207,424 delivered, 0 dropped,
  both passes) and `analysis-llama.txt`, tg `rec-t` (the poll thread used 594 / 621 s of CPU in
  802 / 844 s; polls of 720,896 rings took about 30 ms): 15.71e9 / 802-844 s = 18.6-19.6M/s,
  which is what the slowed application produced.
- Answer: 7.1 (row: "at least 19M/s ... a lower bound"); 2.6 (label of the 65,536 row); A2
  (at twice the floor it is unknown which binds), A4 (three conditions; the backlog as a
  function of the consumer), A7 ("`E` >= 38,000" withdrawn); decision 2 (c); C8 (d) (the batch
  poll beside a running tg128) and (e) (the queue size from it); 12.1 item 18; section 1.

**F4** (A4's queue). **Accepted** (second revision), recomputed under the first revision's room
rules.
- Check: [opened] `F/shardload.md` C.0, C.1d, D.5 (45 launches per run, median 718 us from start
  to start, any 1 ms holds two launches and any 10 ms nineteen: so some 2 ms holds four, and no
  2 ms more than four). FIG-8: 28.7M/s is 3.5 launches per 2 ms; with G = 3 HDR + CAP REC and
  WRAP, grants stop above 3,152,504 B used at `QB` = 3 (below the 3.81 MB backlog) and above
  4,725,368 B at `QB` = 4; 11,044,032 B = 10.53 MiB. My stepping at `QB` = 3 holds one pass and
  refuses 49,114 records (7.0%); the reviewer's gave about 9,400 (1.3%). The difference is where
  in the period the hold falls; both are printed.
- Answer: 8 A4; 2.6 (new row); C4 (h) (a p32 cell); C8 (e).

**F5** (the 32-times rule). **Accepted** (second revision).
- Check: FIG-1 from `F/basis.md` 4.1, 4.3, 4.4 and the C4 cost summary ([opened]
  `.../run-20261116-002008-full/cost/summary.md:8-48`): fence 32.4, 8-B store 7.3, atom on a
  per-warp word 5.7, 32-B record 2.0.
- Answer: 3.5 (the rule stated as an upper bound with the four ratios; lane-0 parts printed as
  5.7 to 32 times; the lane-0 drop "at most 2.2 ns"); C5 ("Drop path, lane 0").

**F6** (cost table rows). **Accepted** (second revision), all six parts. Its (e) is also CC-12.
- Check: every row rebuilt as the sum of its parts (FIG-2). [opened] the C4 summary's w32 and l8
  tables (`nosys` 3.22-4.51; `ar32` 29.63-29.91 at 48 warps per counter, 33.16-33.60 from 384)
  and `analysis-llama.txt` p32 `o-word` (14.75 / 14.60 ns per record).
- Answer: 3.5 rebuilt: kept every thread 1.1-1.6 (`NSH` = 1) and 0.4-1.5 (`NSH` = 8), kept lane 0
  3.5-6.2 (the upper end 10 withdrawn: it added the counter atomic twice), dropped 0.060-0.068
  and "at most 2.2"; each part with its basis; the like-for-like pairs; the `o-word` anchor; the
  small-launch figure as "not in any row". Section 1 and A3/A4 quote the default rows. One
  figure differs from the reviewer's: with the completer's system-fence share taken out of the
  48-warp `ar32` figure the pair is about +0.2 ns per lane, not +0.11; both are printed.

**F7** ("1.3 buffers"). **Accepted** (second revision).
- Check: FIG-9 under room rule 3: 1,581,056 - 1,024 - 248 - 786,576 = 793,208 B; / 524,336 =
  1.51 (the first revision's "room" prints the same).
- Answer: 12.1 item 14.

**F8** (byte cap). **Accepted in part** (second revision): the figure as he gives it, the cap by
another repair.
- Check: 5 x 13,005 x 1,032 + 8,192 = 67,113,992 > 67,108,864; 13,004 fits (FIG-9). His repair
  "add the staging copy to the cap when the device variant is selected" cannot be done where
  the cap is applied: the server sizes the map before any application process exists (2.1: no
  CUDA call), and the variant is a board fact read in the application.
- Answer: 2.1 (the cap counts staging twice in every case; 10,836 entries for 1,032-B slots;
  13,005 and 13,004 explained). Because that is a choice (it costs entries where the cap binds
  and staging is pinned), the alternatives are in decision 2: count once and let the device
  variant exceed the cap, or a server setting that names the variant.

**F9** ("2.4-2.9 per token"). **Accepted** (second revision).
- Check: `F/delivery.md` a3 (5 x 128 + 1 tokens); 1,842-1,845 / 641 = 2.87-2.88 (FIG-4).
- Answer: 4.1; 8 (branch (ii) is 2.9 per token; A2 12% and 25%; A3 0.4%).

**F10** (720,896). **Accepted** (second revision).
- Check: [opened] `R/rec-current-20261128/README.md:218` ("at the largest launch (4,194,304)").
- Answer: 5.5 (2^22); 12.4.

**F11** (labels of two comparisons). **Accepted** (second revision).
- Check: [opened] README:159 ("pp base") and `analysis-llama.txt` pp `none-w` (2,429.92 /
  2,450.68). The back-computation of SYNTHESIS.md gives exactly these two when each pass is
  paired with itself (FIG-5); its 2,433-2,448 came from crossing the passes.
- Answer: 8 (the list of today's figures; A1's zero point; A2's sentence on the drop).

**F12** (references). **Accepted** (second revision), all six.
- Check: (a) [opened] `R/step0-checks-20261115/README.md:103` and `e6-drain/README.md:134-135`;
  (b) `F/external.md` 11.2 items 6 and 7; (c) `R/map-model-proto-20261116/README.md:148`; (d)
  the headings of `F/DIGEST.md` and `F/consumers.md:125, 432, 448`; (e) the table of
  `F/consumers.md` 3.1 and README:50; (f) my recount over the stated file set: 187.
- Answer: 7.1; 2.4; 4.1; 7.6 and 10.3; 2.1; 4.4 and 12.4.

## Completeness (CC)

**CC-1** (one never-committed slot). **Accepted.** Subject of R8.
- Check: P6, 4.5, the trigger table, 6.2, line 894, read together as the finding does.
- Answer: 4.5 (the five consequences listed; back-off of rescans; the stuck slot); the self-check
  and the identity no longer depend on complete passes (6.2); 12.1 item 8; decision 9. The
  finding's "with no launch since" is not part of the definition.

**CC-2** (missing room rules). **Accepted.** Family of IL-5, IL-6, R4.
- Check: `late_ok` used five times and set once; see IL-5, IL-6.
- Answer: 4.2 room rules (rule 2 defines `late_ok`).

**CC-3** (no check for the combination, the late-slot rate, closed mode). **Accepted** (second
revision); the combination partly as "unknown until built".
- Check: C4 (no writers), C5 (no reader) and C6 (no application) against BRIEF section 7.
  Whether the reviewer's combined check can run before a build: `F/delivery.md` c9 and BLD-8
  show how the override writer reaches a borrowed block (`map_info`), and nothing shows that a
  separate preload shim can learn that address.
- Answer: 13 C9 (new: before the build if a ten-minute trial shows the shim sees the block's
  allocation, otherwise at the first milestone of the build, with the same cells and rules);
  its rule 2 gives the threshold on BLOCKED_PASSES its basis and chooses between the two
  remedies, and says why "scan the previous pass's buffer first" is not one of them under the
  present kernel order (the interleaving reviewer's remark); 8 ("Closed mode, priced", FIG-10);
  12.1 item 8; 12.3; R.2 row. BLOCKED_PASSES itself was defined by the first revision (7.2).

**CC-4** (tokens/s without the pass cost). **Accepted** (second revision).
- Check: A1-A4 recomputed with and without a term of 2% (tg128) or 1% (pp512) (FIG-5 to FIG-8);
  the cost judge's check D1 opened in `panel.json` ("the term missing from every design's
  tokens/s").
- Answer: 8 (its second paragraph defines "writer only" and the pass term; every tokens/s
  figure is printed in both forms and neither is called a prediction); section 1; decision 13
  (asks about both figures); 12.1 item 17; R.2 (new row); C9 rule 1.

**CC-5** (C5's thresholds against its resolution). **Accepted** (second revision).
- Check: [opened] the bracketed resolutions in `analysis-llama.txt` (FIG-12): p32 0.19-1.26 ns
  per attempt, pp512 lane 0 4.95-5.54 ns per record, tg128 every thread 0.02, tg128 lane 0
  0.67, pp512 every thread 0.12-0.17; `R/probe-cost-20261117/README.md:214` (0.012 between two
  forms). Both thresholds of the `NSH` rule were below the resolution of the cells it named.
- Answer: 13 (the table of resolutions and the reading rule with its three outcomes); C5 (the
  `NSH` and `acq_rel` rules are read on cells where the method resolves them; every rule has
  its "within resolution" outcome; the inline form needs 0.012, not 0.006); C4 (a), (f); 12.1
  item 3 ("falsifier" and "report" reconciled: the rule stops the build).

**CC-6** (COUNT width, "every state", R.1 reason 5). **Accepted.** Its "every state" part and the
CLAMP in row R are R17 (1) and MM-5 (3).
- Check: recomputed 2^48 / 2.49e9 = 31.4 h, 2^44 gives 7,065 s, 2^58 gives 1.158e8 s = 3.67
  years. Runs VW2 and VW3: the wrap still reaches a wrong record when hints are unrestricted.
- Answer: 2.3 (LAP 4 bits, BUF 1 bit, COUNT 58; what lowers COUNT and when nothing does); 4.3
  (CLAMP in row R); 5.7; R.1 note on reason (5); 12.1 item 15.

**CC-7** (`dropped_after`). **Accepted** (second revision). Same defect as R5; see there. His
"about two orders of magnitude" for A3 is my 2.2 million refusals per lap against an overshoot
bounded by 5.5.

**CC-8** (the batch poll "if C8 allows it"). **Accepted** (second revision), by its first repair.
- Check: SYNTHESIS.md's C8 rule against 7.3 and decisions 4-6: with the shim alone a late
  record has no flag, LOSS and STATE frames do not exist for the tool, and producer and shard
  are lost.
- Answer: 11.1 (everything in the list ships without condition; the batch poll is in it); C8
  rewritten (it sizes, with one outcome per region, and decides nothing about what ships);
  decisions 4, 5, 6 (each says what the old symbol alone does not give); 7.1; 9 item 9.

**CC-9** (the in-call price). **Accepted** (second revision). 12.3 held the same concession.
- Check: [opened] `consumer-first.md:802-803` (0.4-1.0 ms per synchronize, 4-10 s per item of
  about 14 s) and `R/map-model-proto-20261116/README.md:38, 221`; FIG-11 (3.9-9.7 s, 28-69%).
- Answer: A9 (floor and estimate, the estimate as a lower bound because this design repeats
  passes in the call); decisions 11 and 12 (b); C4 (g) (the in-call cell with the cost judge's
  rule of 0.2 ms per synchronize); 12.3.

**CC-10** (checks not decidable). **Accepted** (second revision for C4 and C6; the first revision
did C3 and C1). BLD-8 is the same checks seen from the harness.
- Check: each rule walked for a result that matches no branch.
- Answer: C4 (rules on the achieved period with contiguous regions; the record count at which
  they are read is named; (d) has an outcome when no period meets the limits; (h) is the p32
  cell); C6 (what a passing control means); C5 (iv) (the claim cell C1's fallback needs); C2
  (an outcome where it said "report").

**CC-11** (record timer and A1). **Accepted** (second revision); a change of the design.
- Check: walked the trigger table on RoPE-K's 9.4 ms gaps: one empty pass disarmed the 2 ms
  timer, the next pass came about 200 ms later, 21 launches against a buffer of two.
- Answer: 4.1 (the timer keeps 2 ms for a hold-off of 20 ms after the last pass that moved
  records; the paragraph on what it covers and what not); A1 (k, and what can produce a pass
  in a gap); C4 (c) returns k and states memory for k + 1 launches; C4 (a) has an idle arm that
  prices the idle passes the hold-off adds; C7; decisions 11 and 19. Outside the state model,
  which allows a pass at any time.

**CC-12** (summary against body). **Accepted.** Its three points were answered by the first
revision in section 1 (three uncounted classes; the CPU-side drop statement; "cumulative counts
and a few gauges"). (second revision) The cost line, which is F6 (e): section 1 now quotes the
rows of the default configuration and says that the pass term is not in any figure; I read the
summary against sections 3.5, 6.4, 8, 11.1 and 14 after the last edit.

**CC-13.** **Accepted.** Same as R13; see there.

**CC-14** (three unclassified attempt classes). **Accepted.** (2) = BLD-1; (3) = BLD-4 (a).
- Check: 3.1 lines 296-301 route "size at most S"; the scan's `1 <= w` at line 509.
- Answer: 3.1 (size 0 is SIZE; where the record lies; a refused map), 3.3, 3.4, A6.

**CC-15** (undefined terms; mismatches). **Accepted.** Two of its items are other findings: the
fault words erased at succession are R3 (c), and the staging header without `done` is IL-3 = R15.
- Check: grep of the terms it lists.
- Answer: 7.2 (table of kinds, writers and values; STATE without "reader failed"; map-level
  words); 2.4 (reader-state table; `late`, `exit_lost` dropped; staging header with `done` and
  `taken`); 6.1 (levels of the identity); the word list and the note on the two families of
  check names at the top.
- (second revision) What was still undefined is in the word list at the top: `final`, late
  slot, writer only, pass term, achieved period, resolution.

**CC-16** (items raised by the sources with no answer). **Accepted** (second revision): eight
dispositions.
- Check: [opened] `switched-buffers.md:885-912` (K3, K7), `consumer-first.md:981-992` (T0),
  `MM:828-845` (the capture scope every delivery call runs under), `F/shardload.md` E.7 (one
  stream id for the three census kernels).
- Answer: R.2, the numbered list after "Dropped without replacement": (1) bytes-per-pass budget:
  later (4.7, 11.2); (2) gapless sequence: adopted as a frame number with FRAME_GAPS (2.4,
  7.2), which takes the pass number out of the frame: that trade is listed in decision 22; (3) capture scope of the staging copy: adopted (4.2 PS3); (4) T0: adopted as C7's first
  step; (5) K7's threshold: C9 rule 2, with the basis of its 1%; (6) payload-free in-call pass:
  later (11.2); (7) second-stream check: not possible for unhooked graph launches, a stated
  condition (5.5); (8) the buildability judge's drop-path rule: decision 13 (b) and C5.

**CC-17** (choices missing from section 14). **Accepted** (second revision).
- Check: section 9 items 1 and 2, 12.2, 6.5 and A1 read against section 14.
- Answer: decisions 17 (payload placement, with the figures of both sides), 18 (one shard or
  eight, and the tie-break), 19 (A1's zero drops), 20 (one consumer), 21 (fail closed; the
  unpatched routes), and 22 (the frame header), which two repairs turned up. The first revision
  had extended 9, 10, 12 and 15 and added 16.

**CC-18** (table against prose). **Accepted.** Its items are IL-1, IL-8 (a), IL-4, IL-7, IL-3.
- Check and answer: see those entries; 4.3 as a whole.

**CC-19** (untagged estimates). **Accepted.** Its (3) and (4) were done by the first revision
("closing a full open buffer costs nothing" restricted to the full case, 4.3; "two to four"
restated with its cases, 4.5). (second revision) (1) 7.1: the poll figures are today's
ring-walking poll, tagged as a guide, with the loaded figure as a lower bound (F3); (2) A5's
cost tagged [estimate] and listed in 12.3; (5) "follows its seal by microseconds" tagged
[estimate] in 12.1 item 8; (6) A2 and A7 print their assumptions beside the figures (every seal
full, no pass held or skipped, both conditions of branch (i)); that is F2.

## Buildability (BLD)

**BLD-1** (8-byte loads from an unaligned record). **Accepted.** Same as CC-14 (2).
- Check: L5672 (P93); [opened] `RT:379-417` (`stack_slot`, `has_frame`), `TR:575-577` (today's
  byte copy). The clang output and the dumps are the reviewer's.
- Answer: 3.1 ("where the record lies": decided at patch time, counted refusal in counter row 5),
  3.2 W3, 3.3, 2.2, A6. The function that would deliver such records is decision 16.

**BLD-2** (unpatched fatbins without a status word). **Accepted** (second revision). Family of
BLD-4 (b) = R18, which is the other way a fatbin stays unprobed without a word.
- Check: [opened] `nv_attach_impl.cpp:1054-1055` (the pass runs only with a 1530-1533 map
  today), `:1188-1196, 1218-1226` (a per-kernel pass failure returns with a log line and records
  no error), `:1250-1264` ("PTX passes failed", the fatbin unpatched), `:2089-2100, 2580-2606`
  (the four "its kernels run unpatched" sites); `probed_launch_activity.hpp:68-93` (the
  synchronize listener, the precedent for a call from the attach side into the runtime). The
  list of throw sites in the routing pass and the late listener wrapper are the reviewer's.
- Answer: 6.5 (new bullet: the routes; one listener; the map-level word FATBINS_UNPATCHED; what
  the word does and does not count); 7.2; A6 (new row); 10.1; decision 21 (with "log only" as
  the option not recommended); a build test. The throw rule of 3.1 that the first revision
  added is one of these routes and is covered by PRODUCERS_REFUSED.

**BLD-3** (the in-flight state and `deliver_locked`). **Accepted.**
- Check: [opened] `MM:664-682, 875-879, 973, 977`.
- Answer: 4.2 PS0; 10.2 item 6.

**BLD-4** (a zero `extra_buffer` can reach the trampoline). **Accepted.** (a) = CC-14 (3); (b) =
R18.
- Check: [opened] `TR:534-537` (printf and return 1 for a type other than 1527).
- Answer: 3.1 (throw rule), 3.4 (defensive return without printf, not counted, unreachable by
  construction), 6.5.

**BLD-5** (the claim rule). **Accepted** (second revision).
- Check: [opened] `nv_gpu_device_hash_map.cpp:59-63` (what the locks are), `:277-300`
  (`holder_alive`), `:509-541` (the fork handler), `:985-1004` (a free lock with a live holder
  is given back), `:1056-1069` (`still_holds_claim`), `:728-735` (`lock_base`); `MM:749-762`
  (the check before each delivery).
- Answer: 6.4 ("The claim, as 1533's code has it": DIED only on "lock free and holder not
  alive"; the per-pass check and CLAIMS_LOST; the fork handler; the consumer's claim); 4.2 PS5;
  2.4 (segment table); 10.1 (the 1533 file and a new shared file); 10.5 (it is counted in the
  size); A6 (new row); a build test. The three system calls per pass are an [estimate] that no
  first check replaces (12.3).

**BLD-6** ("one branch before the 1527 test"). **Accepted** (second revision).
- Check: [opened] `TR:533-537`: the function already branches on "not 1527", prints and
  returns 1.
- Answer: 3.4 (the 1534 case inside that branch; override files of earlier rounds must be
  regenerated); 9 item 11; 10.2 fact 12.

**BLD-7** (status word storage). **Accepted** (second revision).
- Check: [opened] `nv_gpu_model_maps.hpp:126-134` and `MM:92-94, 101-110` (a slot one whole value
  wide per status word); `P/runtime/src/bpf_map/map_common_def.hpp:206-214` (a per-thread buffer
  for a lookup result, used by the per-CPU array at `per_cpu_array_map.cpp:196`); FIG-9 (4,096
  B per slot header at `S` = 64, 65,536 B at 1,024).
- Answer: 7.2 (8-byte words in the segment, a per-thread value-sized buffer for the lookup);
  2.4 (segment table); 10.1; 10.2 fact 9; a build test. The first revision's words 40-47 and
  the second's 48 stay within 64.

**BLD-8** (checks not possible as worded). **Accepted** (second revision). CC-10 names the same
checks.
- Check: [opened] `MM:118-124` (`elem_update` returns EPERM), `MM:1015-1018, 1282-1293` (the three
  delivery settings), `RT:1319-1328` (a helper-25 block is copied byte for byte); the take to 0
  is 4.4.
- Answer: 13 C5 (the harness paragraph: nothing pre-filled, the drop path forced in the
  override, the borrowed map's delivery slowed in every arm); C4 (the refill kernel and its
  control arm); C2 (the call-shape bullet without the wrong reason).

**BLD-9** (file list). **Accepted** (second revision).
- Check: [opened] `bpf_attach_ctx.cpp:196` (the pre-pass call), `map_handler.hpp:404-405` (the two
  accessors), `bpf_attach_ctx_cuda.cpp:676-690` (the reference that keeps a map alive) and `:780`
  (`create_map_basic_info` copies the declared `max_entries`), the `devhash/` directory (a
  Makefile and generated text).
- Answer: 10.1 (rows for these files and for the work the first revision added: the two marks
  in the synchronize hook, the liveness probe in the lookup, PRODUCERS_REFUSED on every early
  return, `stack_slot` on param3; the listener; the component README; the harness loader);
  10.2 (item 1 corrected; four more facts); 10.5 (size restated as an [estimate] without a line
  count: 0.9-1.2 of the 1533 round).

---

## The first revision's open points, one by one (second revision)

1. *The room rules and the stuck-slot definition are new and unreviewed.* Unchanged by me. Still
   so: 12.1 items 1 and 16; item 19 adds the second revision's own unreviewed additions. Two
   reader-side falsifiers were added: FRAME_GAPS (7.2) and C8 (c).
2. *R10's cumulative record count per frame header.* Decision 22.
3. *10.1 and 11.1.* Done (BLD-9; CC-8).
4. *Figures that depend on the new definitions.* F2 uses PASS_WORK_NS and has two conditions;
   F4 uses G and WRAP; F7 is 1.51; the `[v2]` note in 2.1 on the 8,192 B stands.
5. *Sentences carried unchanged.* All changed now: F9 (4.1), F10 (5.5), F12 (b) (2.4), F12 (c)
   (4.1), R5 / CC-7 (2.4, PS5, 6.2, 6.3, 7.3), CC-9 (A9), BLD-6 (3.4), BLD-7 (7.2).
6. *Check text added to section 13.* C4 (f) is kept with one threshold changed (see R13); the
   C7 item on context synchronizes is kept; the paragraph of build tests is kept and extended.
7. *Which synchronize calls are context synchronizes.* Still unknown; C7 asks the census first
   and then the logged run.
8. *`c3/recmc-output.txt` ends inside run P2.* Unchanged (a protected file); the v2 runs replace
   the missing ones.
9. *Not opened by the first reviser.* I opened the claim code in `nv_gpu_device_hash_map.cpp`
   (BLD-5) and the `pt_exitfast` row (`R/map-model-proto-20261116/README.md:110`: "24,576 of
   73,728 exits delivered, in both modes; status: 0 synchronizations, 0 launches noted after
   the last one": it says what R1 says it says). The ptxas run and the clang output and PTX
   dumps remain the reviewers' (12.4, "Still untraced by a reviser").
10. *BLD-2.* Done.
11. *1531 and 1533 deliveries wait while a stream pass is in flight.* 12.1 item 13 already says
    that one delivery thread serves all kinds; no change.

## The pass for contradictions (second revision)

Besides the superseded figures (grepped: every old cost range, 2.4-2.9, 13,005, 720,896, "1.3
buffers", 38,000, `dropped_after`, "if C8 allows it", "unchanged loaders"), the unmarked prose
of SYNTHESIS.md was read against the revised body. Found and corrected, each marked `[v2b]`:
3.1's opening ("no stack-slot resolution ... is needed", against the alignment rule below it);
section 9 item 3 ("looks again every pass ... never declares it dead", against the rescan
back-off and the stuck-slot classification), item 8 and decision 5 (the order key without the
generation), item 10 (no word of the alignment refusal), item 2 (the proxy figure); A6's row
and R.2's row "never a throw" (against the throw rule for a refused map); the take's count of
compiled forms in 4.4 (176, now 187); 11.2's rules for the inline form (0.006, below the
method's resolution) and for more buffers ("C4 branch (b)"); the build test "DIED within one
poll". Left as they are and checked consistent: 2.2, 3.2, 3.3, 5.6, 7.5, 10.3, 10.4, 11.3,
R.1.

## What the second revision ran and wrote

`../c3/v2_figures.py` and its output `../c3/v2-figures.txt` (arithmetic, under a second on one
core, exit status 0); `grep` counts of the compiled atomic forms over the file set of 12.4. No
model run, nothing on the GPU, no build, no git command that changes a ref. `DESIGN-v2.md` and
this ledger were edited in place; SYNTHESIS.md, `refute-findings.md`, the facts, the six
designs and every file that was in `c3/` before were not touched (their sha256 sums were taken
before the first edit and compared after the last).

## Verification round

Three verifiers (accounting, figures, protocol) checked the second revision against the 78
findings and reported 6 findings still not fixed and 33 regressions
(`../verify-findings.md`). This section has one entry per item, 39 in all. Each was checked
against `DESIGN-v2.md` as it stood before this round (a copy was kept for the diff), and where
an item cites code or a source I opened it. In `DESIGN-v2.md` every change of this round is
marked `[v3]`. Totals: 39 accepted, of which 5 in part (accounting-5, accounting-7, accounting-8,
figures-12, R10: the part not taken is said in the entry), 0 rejected. Repairs made once for
defects reported twice: the exit's second counting pass (accounting-1 = protocol-1), the exit's
stop condition (accounting-2 = protocol-2), the lost claim (accounting-5 = figures-6), the
reason of DROP_FULL's hint part (accounting-10 = figures-7 = protocol-7), a successor owner's
`avail` and its START frame (accounting-9 = protocol-6, with accounting-6). Two choices went to
the user: decisions 23 and 24; decision 13 got a sub-choice on where C5's band ends.

Run in this round, on the CPU only: `../c3/v3_runs.py` (imports `../c3/v2_runs.py` unchanged;
output `../c3/v3-output.txt`, 495 s, exit status 0: the regression run A1 again 235,142 states
and 573,585 transitions; the four exit runs with more closing passes, no violation; the room
enumeration unchanged) and `../c3/v3_figures.py` (output `../c3/v3-figures.txt`, FIG-13 to
FIG-19). The files that were in `../c3/` before were not changed (sha256 of each before the
first run and after the last). No build, nothing on the GPU, no git command.

### Not fixed (from the second revision)

**R13 / CC-13** (counters-only cadence against "a pass on every due trigger"). **Accepted.**
- Check: 4.1's row said counters-only passes at 20 / 200 ms with a `cons_pos` read every 2 ms;
  4.2 still said "A pass runs on every due trigger whatever the credit" and 4.5 item 4 "every
  application synchronize ... triggers a pass (at most one per 2 ms)". With an absent consumer
  no pass is complete, so every synchronize stays due: up to one switch kernel per 2 ms against
  7.5's, A7's and C4 (f)'s "one per 20 ms". I also found the row's condition too narrow: "no late
  room" does not describe the usual absent-consumer state (room for the late test, empty late
  set); "a pass would have no scan kernel" does.
- Answer: 4.1 table (the row overrides the synchronize trigger and the record timer; its
  condition is "no grant possible and an empty late mask") and the paragraph after it; 4.2 (a
  due trigger runs a pass only when it would have a scan kernel); 4.5 item 4; 11.1; 12.1 item
  8; decision 9; R.2 row "reader side, all". 7.5, A7 and C4 (f) now agree as they stood.

**R10** (CONSUMED's declaration; QUEUE_RECORDS's lag). **Accepted in part.**
- Check: 6.2 said CONSUMED is low "until the next consumer takes the claim"; 7.3 and decision
  22 say the successor does not correct it: a contradiction. QUEUE_RECORDS (word 47) is written
  with ENQUEUED after `prod_pos` and is never folded or reset, so a kill between the two stores
  leaves the slot line of 6.1 off for good. Not taken: the recount by a new owner. The consumer
  stores `cons_pos` and then adds to CONSUMED, so whichever order the new owner reads them in,
  a frame being consumed is counted twice or not at all; and a consumer that died between its
  stores leaves CONSUMED low anyway. The 56-B header of decision 22 (b) would allow it.
- Answer: 6.2 row CONSUMED ("for good"); 6.4 "No exit delivery" (QUEUE_RECORDS declared);
  decision 22 (both declarations, and what (b) would add).

**CC-15** (writers of the map-level words). **Accepted.**
- Check: 7.2 named PRODUCERS_LIVE, OWNERS_DIED and the other map-level words with no writer,
  trigger or values; four places can turn a slot DIED, so a count tied to anything but the
  winning compare-and-swap counts a death several times.
- Answer: 7.2, new rows of the kind table for every map-level word (OWNERS_DIED by the winner
  of LIVE to DIED; PRODUCERS_LIVE + 1 at a claim, - 1 at EXITED and by that winner; the NORING
  words, PRODUCERS_REFUSED, FATBINS_UNPATCHED, CLAIMS_LOST, LOST_WITH_CLAIM, LOST_WITH_OWNER and
  the retired totals as lookup sums of the slot banks); 6.4 (each death counted once).

**F5** ("5.7" as the smallest measured lane-0 ratio). **Accepted.**
- Check: `F/basis.md` 4.1: lane 0 on one word per warp 1.57 / 2.06 / 5.56 ns per warp, all 32
  lanes 0.275 / 0.465 / 0.445 ns per thread: 5.71 / 4.43 / 12.49 (FIG-13). The smallest is 4.4
  (large shape); the fence's lane-0 ratio is 32.4, above the "at most 32" bound.
- Answer: 3.5, the rule paragraph (the lower end is the anchor-shape ratio; with 4.4 the lower
  ends would be W1 0.15, call 0.07, kept 3.4, dropped 0.26; the bound tagged [inferred]; the
  fence's 32.4 noted) and the dropped lane-0 row. I took the verifier's first option, the
  relabel, rather than reprinting section 1, A1 and A2: both options were offered, the lower
  ends rest on no measurement of these instructions either way, and the relabel changes no
  figure that other sections print.

**F6** (the release part priced by a measurement of a pair). **Accepted.**
- Check: `F/basis.md` 4.3: 0.0199 / 0.0197 / 0.0275 is "acquire on a CAS plus release on a
  store, against the relaxed forms"; the same table says one `st.release.gpu` against one
  `st.relaxed.gpu` was "not isolated anywhere".
- Answer: 3.5, row "kept, every thread, `NSH` = 1" (the part relabelled as a pair used as an
  upper proxy; the `NSH` = 8 row refers to it).

**CC-5** (12.1 against C5's rules). **Accepted.**
- Check: 12.1 item 3 fired "beyond the resolution" while C5's kept path treats a value within
  resolution as above; item 4 said "C5 above 0.10" while C5 first takes the inline form.
- Answer: 12.1 item 3 (C5's kept-path regions quoted, within resolution counting as above);
  item 4 (C5's corrected drop-path regions: clearly above 0.10 is the inline form or a stop;
  neither that nor clearly at or below 0.09, decision 13).

### Regressions: accounting

**accounting-1** (the second counting pass can take a record booked lost). **Accepted.** Same
defect as protocol-1; one repair.
- Check: 6.4 step (4) said only "A second counting pass, for EXIT_QUIET"; a counting pass has
  `final`, `final` sets every late bit, and row O2 then issues a RESCAN, so a slot committed
  between the two counting passes is taken although step (3) booked it in
  LOST_PENDING_AT_EXIT: the third identity line goes over by one per such record, with
  EXIT_QUIET possibly 1. Whether its counts are published was not said.
- Answer: 6.4 step (4): a switch kernel alone with `final` rows, an empty late mask and no scan
  kernel; it sets only EXIT_QUIET, every other word stays as of the counting pass, and the
  attempts it found are the declared after-exit class (EXIT_QUIET = 0). I chose this over
  protocol-1's other reading ("it harvests and sums the counters" and publishes them), because
  publishing moves the point of exactness that sections 6.2, 6.4, A6, A9, 12.1 and decision 12
  state, and the identity lines would then need the seals a row X of that pass might make.
  Every statement of what `final` does got the exception: the definitions, 4.2 (scan-kernel
  rule), 4.3 (row O2, "what a job needs").

**accounting-2** (closing passes "until PENDING is 0"). **Accepted.** Same defect as
protocol-2; one repair.
- Check: 4.5 makes a slot that never commits a supported state (PENDING stays at least 1), so
  step 2 ran every such exit to the single exit deadline ([verified] `MM:939-943`: a
  `try_lock_for` of 200 ms, then `deliver_locked(exit, now + 1 s)`), leaving no time for steps
  3-5; EXIT_DELIVERY then stays 0 and the normal exit is later reported DIED.
- Answer: 6.4 step (2): repeated until every shard is closed, no FIRST job is owed and every
  pending buffer has been rescanned once without a take since the last take; the closing passes
  may use the deadline up to its last 0.2 s [estimate, FIG-18], which is kept for the counting
  passes; what the reader sees when the deadline still cuts the sequence (the exit reads as a
  kill; or EXIT_QUIET 0). 4.5 item 5. C3 reran the four exit runs with up to 7 or 8 further
  closing passes, a superset of the new rule in those bounds (6 or 8 passes, plus one for a
  closing pass whose scan kernel did not launch; V3bk, which allows any number of failed
  launches, covers the schedules with at most one) (C3, "After the verification round";
  `../c3/v3_runs.py` derives the bounds). No violation; V3k: 5,849,144 states, 106,933
  transitions ending an exit with attempts counted after the counting pass, none with ATTEMPTS
  published above the attempts made.

**accounting-3** (SEQ odd for good; the fold not idempotent). **Accepted**, with a stronger
repair than the one proposed.
- Check: PS5 raises SEQ, stores `prod_pos` and some forty words, lowers SEQ; a kill inside
  leaves SEQ odd and, with `NP` = 1 and no later process, a tool following 6.2 retries for
  ever. The fold adds the predecessor's words to the totals and then zeroes them, so a kill in
  between makes the next owner add them again. The proposed marker ("record the generation
  folded before zeroing") still leaves a kill during the adds, which several map-level words
  take one by one, to double some of them.
- Answer: 6.2 (a tool that reads SEQ odd twice looks up STATE; with DIED the set is final and
  may be torn); 6.4 (the retired totals in two banks per slot with a selector word and
  WORDS_GEN: the bank flip is one store, so a kill at any point leaves a state the next owner's
  same steps turn into the right totals; the lookup sums the banks over the slots); 2.4
  (the slot header holds 528 B more); 7.2.

**accounting-4** (a compare-and-swap that cannot carry GENERATION). **Accepted.**
- Check: STATE is word 6 with values 0-3, GENERATION word 37; a one-word compare-and-swap of
  STATE succeeds after a new owner stored LIVE again.
- Answer: 7.2 word 6 (state in bits 1-0, GENERATION in bits 63-8; word 37 repeats it) and the
  kind row for words 6 and 37; 6.4 (every change of STATE is a 64-bit compare-and-swap on word
  6); 7.3 ("by the compare-and-swap on word 6").

**accounting-5** (CLAIMS_LOST as an undeclared fourth class; the check after the frame
copies). **Accepted in part.** Same defect as figures-6; one repair.
- Check: PS5 placed the pass's frames before the claim check; on a lost claim the records the
  scan took reach no word; section 1, 6.4, 12.1 item 9 and decision 12 said three classes. The
  claim moves only when a claimer's `holder_alive()` says "gone" for a live holder ([verified]
  `nv_gpu_device_hash_map.cpp:278-282`: a pid-namespace hint that does not match returns false).
  Not taken: "let a new owner start writing only after one claim-check period of the old one"
  as a repair: no document bounds how long the old agent's thread can stand still between its
  check and the end of its copy, so a waiting period narrows the window and cannot close it.
- Answer: 4.2 PS1 and PS5 (the claim checked in PS1, before the first frame copy and before
  `prod_pos`; a lost claim adds the pass's records and the known part to LOST_WITH_CLAIM);
  6.4 "the claim" (the fourth declared class, its bounds, and the window that remains);
  section 1 (four classes; the exception to "never takes a record it cannot enqueue"); A6;
  12.1 item 9; decision 12; decision 24 (the waiting period, as the user's choice).

**accounting-6** (START both skipped and waited for). **Accepted.** Merged with the second half
of protocol-6.
- Check: room rule 5 skipped "a fixed frame that still finds no room", 6.4 made the owner wait
  for its START frame, and 7.3 takes a batch's pid from START frames walked, which a consumer
  that attached later has not walked.
- Answer: 4.2 room rule 5 (LOSS and EXITED frames may be skipped, a START frame never); 6.4;
  7.3 (OWNER_PID when the frame's generation bits are the current generation's, else pid 0,
  "not known").

**accounting-7** (LOST_WITH_OWNER counts twice). **Accepted in part.**
- Check: OPEN counts attempts (after a failed CLAMP `left` can exceed CAP), and IN_FLIGHT_BOUND
  covers the records OPEN and PENDING already count. Not taken: a separate map-level bound
  word. The bound is a function of the geometry per death, so OWNERS_DIED x 2 x `NSH` x `CAP`
  gives it from words that exist.
- Answer: 6.4 (LOST_WITH_OWNER = min(OPEN, `NSH` x CAP) + PENDING, the verifier's formula: the
  per-shard `left` dies with the owner, so with `NSH` = 8 this is an upper bound of the known
  records and exact with `NSH` = 1; the rest of the kill term bounded through OWNERS_DIED;
  FIG-19). A lost claim's LOST_WITH_CLAIM uses the per-shard `left`, which the live agent
  still holds.

**accounting-8** (forced exit grants take the room of older pending records). **Accepted in
part.**
- Check: one job per shard per pass; at exit row X's FIRST(A) runs before row O2's RESCAN of
  the pending buffer, and "taken records that fit outside FINAL_RESERVE" let it fill
  LATE_RESERVE, so the older records became DROP_EXIT_QUEUE_FULL: counted, but against keep
  the oldest. Not taken: "rescan pending buffers before row X's FIRST job", which changes the
  row order of 4.3 and would need a model substitution.
- Answer: 6.4 step (2) (records of an owed job or a rescan within their buffer's share of
  LATE_RESERVE, row X's within `avail`). The model's `exit_nofit` lets any staged record fail to
  fit, a superset of any charging rule (C3 "not covered" row says so).

**accounting-9** (`avail` >= 0 false for a successor owner). **Accepted.** Same as the first
half of protocol-6.
- Check: [computed] a predecessor's final LOSS (176 B), EXITED (80 B) and pad (up to 248 B) and
  the successor's START (80 B) lie in FINAL_RESERVE, and `avail` subtracts the whole 1,024 B:
  as low as -584 B. Harmless (no grant or late bit below a positive bound), but the stated
  invariant was false.
- Answer: 4.2 room rule 6 (from an owner's first grant on; why the earlier state takes
  nothing); FIG-19. The room enumeration has no succession; it was rerun unchanged (C3).

**accounting-10** (B1 without a grant booked to PENDING). **Accepted.** Same defect as
figures-7 and protocol-7; one repair.
- Check: 6.2 sent the hint part "to the reason of the shard's last row (H: consumer, B1:
  pending, else burst)", while row B1 without a grant books its CLAMP to `over_queue` and
  counts in HELD_PASSES; row R books its CLAMP to `over_pending` and its hint part went to
  burst.
- Answer: 6.2 row "hint part" (the reason the row gives its own overshoot or CLAMP: H and B1
  without a grant CONSUMER; B1 with a grant, B2 and R PENDING; S and X as their overshoot; E,
  O1, O2 BURST); 7.5 (and what stays DROP_CLOSED).

**accounting-11** (a process that claimed a slot and then failed its allocation). **Accepted.**
- Check: 2.2 and 6.5 gave it a counters-only block; the per-owner line has no DROP_NORING term
  and the map-level line is for processes without a slot.
- Answer: 2.2 (the lock is given back before any word of the slot is written; GENERATION,
  STATE and the fold come only once the block exists); 6.5; 10.1 (pre-pass row).

### Regressions: figures

**figures-1** (C5's band sends the estimate to decision 13 and is mislabelled). **Accepted.**
- Check: [computed, FIG-14, with FIG-7's inputs] the estimate 0.060-0.068 lies within 0.02 of
  0.07, so it confirmed itself only below 0.05; the band printed "8-12%" covered measured values
  0.05-0.08, 5.9-10.7%; 0.10 gives 10.7-12.6%, 0.12 gives 12.5-14.3%.
- Answer: 13 C5 "Drop path, every thread" (clearly at or below 0.09: A3 stands at d; clearly
  above 0.10: inline or stop; between: decision 13; A3 printed at d in every branch); decision
  13 restated with the figures, and where the band ends added as its sub-choice (a1) / (a2);
  12.1 item 4; R.2 item 8; C9 rule 1.

**figures-2** (C4 (b2) read at 2 ms only). **Accepted.**
- Check: (d) can leave 5 ms, 10 ms or synchronize-only; (b2) then set the period to
  4 x PASS_WORK_NS, possibly shorter than (d)'s.
- Answer: C4 (b2) (a quarter of the period (a) or (d) leaves; max of the two).

**figures-3** (rules without an outcome in a region). **Accepted.**
- Check: C4 (h) at r = 2.3 had nothing for a loss in (2.3, 4.6]; C9 rule 1 nothing between the
  low end less r and the low end; C9 rule 3 nothing for a share more than 2 points higher.
- Answer: C4 (h) (repeat with 6 rounds, then report); C9 rule 1 (repeat; still within:
  stands); C9 rule 3 (assumptions checked, section 8 restated).

**figures-4** (C4 (g) measures one pass per call). **Accepted.**
- Check: 4.2's in-call mode repeats passes; A9 called the one-pass estimate a lower bound.
- Answer: C4 (g) (the shim runs the loop of 4.2, at most four passes per call; passes per call
  reported).

**figures-5** (FATBINS_UNPATCHED would not count fatbins). **Accepted.**
- Check: [verified] `nv_attach_fatbin_record.cpp:259-270, 353` (`try_loading_ptxs` throws
  "PTX passes failed", `ptx_loaded` set only on success), `nv_attach_impl_frida_setup.cpp:320,
  354` (called at every `__cudaRegisterFunction` and `__cudaRegisterVar`), `:420-434` (the
  wrapper catches each throw): one report per registered symbol. 6.5's direct listener call at
  the silent returns plus 10.1's recorded errors reach `:2584` too: two reports.
- Answer: 6.5 (one "reported unpatched" flag per fatbin record; the silent returns become
  errors only; when the listener must be set); 10.1 (a row with the wrapper's lines; the
  `nv_attach_impl.cpp` row).

**figures-6** (the claim-lost class). **Accepted.** Same defect as accounting-5; see there.
Its repair (check in PS1, add the taken records and gauges to a map-level word, declare a
fourth class in section 1, 6.4, 12.1 item 9, decision 12 and A6) was taken whole.

**figures-7** (B1's two parts under different reasons). **Accepted.** Same defect as
accounting-10; see there.

**figures-8** (ALIGN in processes without a slot). **Accepted.**
- Check: 2.5 "SIZE, UNROUTED and NORING can", 6.5 and A6 without ALIGN, against 6.1's
  ATTEMPTS_NORING and 7.2's map words with ALIGN; 3.1 gave no order of the patch-time tests.
- Answer: 3.1 (size, then where the record lies, then counters-only); 2.5; 6.5; A6.

**figures-9** (C9 at the first milestone reads words it lacks). **Accepted.**
- Check: 10.5's first milestone comes before the queue and the claim code, so HELD_PASSES is 0
  there and the pass term lacks the queue copy and the claim checks.
- Answer: 13 C9 "Cells" (both read at the milestone that adds the queue and the claim code,
  rule 1 read again there); 10.5.

**figures-10** (PASS_WORK_NS assumes pinned staging). **Accepted.**
- Check: PS3 adds the stream-ordered copy with device staging, a third enqueue; [estimate,
  FIG-15] 0.16-0.45 / 0.29-0.60 / 0.38-0.70 ms instead of 0.15-0.35 / 0.28-0.50 / 0.37-0.60.
- Answer: 4.7 (both variants; branch (i) and A4 (1) assume pinned staging).

**figures-11** (FIG-3's label and the ledger multiply a completion time by 4). **Accepted.**
- Check: 4.7's formula takes max(period, completion time, 4 x PASS_WORK_NS); `v2-figures.txt`
  lines 23 and 27 read "own work or completion 2.0 ms x 4"; the F2 entry above said "a 2 ms
  completion under a 4-times rule 4.10M/s".
- Answer: FIG-16 in `../c3/v3-figures.txt` (the relabelled row; `v2-figures.txt` itself is not
  changed); 4.7 (a note at the 4.1M/s figure); the F2 entry above, corrected and marked [v3].

**figures-12** (PRODUCERS_REFUSED "on every path"; the direct run). **Accepted in part.**
- Check: [verified] `bpf_attach_ctx_cuda.cpp:637-646` return with no log line, before the
  CUDA-link test at `:655-675`; `:637` includes `direct_run`, set for `bpftimetool cuda`
  (`P/runtime/include/bpf_attach_ctx.hpp:168-174`). The part not decided here: whether type
  1534 is refused or supported in the direct run, which is a scope choice.
- Answer: 6.5 (the 1534 pre-pass finds a stream map and a CUDA link before any test that can
  refuse; the returns before that are those with no map table or no CUDA link, in which no
  probe runs; the listener set before the first fatbin, stated as a requirement on the build);
  A6; 10.1; decision 23.

**figures-13** (the 0.4-point width assumes independent passes). **Accepted.**
- Check: held passes come in runs and blocked passes in B1, B2, O1 sequences; the width
  3 x sqrt(0.01 x 0.99 / 5,000) treats 5,000 passes as independent trials.
- Answer: C8 (e) (w over blocks of 500 consecutive passes, at least 10 blocks, never below 0.4;
  the cut-offs read as 1% - w and 1% + w; the block length tagged [estimate]); C9 rule 2.

**figures-14** (decision 17's side (b) figures). **Accepted.**
- Check: [computed, FIG-17, from `F/basis.md` 4.4] 8-B stores 2.03 / 1.00 / 1.24 times, 32-B
  records 4.00 / 3.96 / 3.47 times (anchor / large / full); the 14.6-14.75 ns is the o-word
  upper anchor of 3.5.
- Answer: decision 17 (1.0-2.0 and 3.5-4.0 times, with the shapes; the o-word caveat).

### Regressions: protocol

**protocol-1** (the second counting pass). **Accepted.** Same defect as accounting-1; see there.

**protocol-2** (one stuck slot uses up the exit deadline). **Accepted.** Same defect as
accounting-2; see there. Its second repair ("once PENDING counts only non-stuck slots") is
covered: a round of rescans that takes nothing ends step 2 whether or not the slot has been
classified stuck.

**protocol-3** (the in-call loop can stall up to 1 s per call). **Accepted.**
- Check: with a stuck slot and a second stream writing, the cycle B1, B1, B2, O1 keeps firing
  the continue conditions (B1 with a grant, O1), and no shard ever waits only for credit or a
  writer, so the loop ran to the 1 s deadline in every call.
- Answer: 4.2 "In-call mode" (it also ends once every shard was sealed, closed, idle or held in
  a pass of this call and every buffer pending at the call's start was rescanned; at most four
  passes [inferred]); A9; C4 (g); 11.1; C3 "not covered".

**protocol-4** (the copy retry is not tied to PS0's query). **Accepted.**
- Check: PS4 said "only the copy is enqueued again" without saying when; PS0 ends a pass at the
  first successful query, which succeeds once the two kernels are done, so staging could be
  read unwritten; PS5's "check the header's pass number" had no action.
- Answer: PS0 (an owed copy is enqueued before the query, and only a query after it ends the
  pass); PS4 (the mark records the owed copy; a second failure in a row is READER_STATE =
  failed (copy)); PS5 (a header of another pass is never consumed: READER_STATE 4); 6.4 and
  7.2 (word 30).

**protocol-5** (a record pointer based on `%SPL`). **Accepted.**
- Check: [verified] `RT:375-386`: `stack_slot()` accepts base `%SP` or `%SPL`; W3's loads are
  generic.
- Answer: 3.1 (routed only with base `%SP`; a `%SPL` base is an ALIGN refusal); 10.2 item 1.

**protocol-6** (a successor's `avail`; START skipped or waited for). **Accepted.** Same
defects as accounting-9 and accounting-6; see there.

**protocol-7** (two reason assignments for DROP_FULL). **Accepted.** Same defect as
accounting-10; see there. The one rule also covers row R (PENDING), which this item named.

**protocol-8** (C3's mapping table omits rules; "state for state"). **Accepted.**
- Check: the model has no in-call loop; its in-flight-bound kind checks only the per-pass
  bound; it may grant a shard with an owed job; `v2_runs.py` (lines 785-796) compares state and
  transition counts and one depth, not state sets.
- Answer: 13 C3 "not covered" row (the three rules and every other rule of this round outside
  the model); "with the same state and transition counts"; 4.3's model note (the owed-shard
  grant).

### The pass for contradictions (verification round)

Driven by grep over the whole file for the terms the repairs touch ("three classes", "counting
pass", "whatever the credit", "every due trigger", "per 20 ms", "8-12%", "up to 12%",
"skipped", "state for state", "seen by no reviewer", "PENDING is 0", "every path", "smallest
measured", "IN_FLIGHT_BOUND", "hint part", "SIZE / UNROUTED"), and by reading section 1, the
tables of 4.3, 6.2, 7.2, A6 and C3, and sections 8, 12, 13 and 14 against the repaired text.
Found and corrected, each marked `[v3]`: the dropped lane-0 row of 3.5 ("0.3 by the smallest
measured ratio"); section 1's "the one counted drop on the CPU side" (LOST_WITH_CLAIM is a
second); 12.1 item 1 ("seen by no reviewer", which the verifiers now have) and item 8 (a pass
per synchronize only while a scan kernel can run); decision 9 (the same); PS0's "staging is
read exactly once, when a later query succeeds" (after an owed copy); 6.4's "adds ... to the
map-level retired totals" (the slot's bank); C9 rule 1's "more than 12%" (decision 13's band);
4.1's "the second row of the table" (the third since the record timer's row); a
case-insensitive grep then found 7.2's row for FRAMES_SKIPPED ("a LOSS or STATE frame"; now
LOSS or EXITED, START never skipped); 12.4 had no list of what this round opened and still
named the frida listener wrapper as untraced (a `[v3]` paragraph added); the section 13 intro
said C3 "has been run twice"; C5's middle branch did not say what decision 13's sub-choice (a2)
does there. Left as they
are and checked consistent with the repairs: 7.5's, A7's and C4 (f)'s "one switch kernel per
20 ms"; 6.2's "exact as of the counting pass's switch kernel"; A6 "process exits"; A9; 5.6
rows 14 and 18; 9 item 5; R.2's "8. ... C5 says what it means in ns" (with its v3 bracket).
