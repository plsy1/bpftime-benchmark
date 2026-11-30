# verifier: accounting

## verdict
For the reader side and the accounting, the revision fixed the substance of nearly every finding in this group: OPEN as left, the cumulative taken, SEQ, the room rules with PAD/CONT/one unread LOSS frame (correct at the default geometry and at the smallest Q the text allows), overshoot_after, the 2 x NSH x CAP bound, the stuck-slot marks, the copy-enqueue rule, the claim rule from 1533's code, 8-byte status words, and the declared exit class. Not fixed: R13/CC-13 (the counters-only cadence still conflicts with 'a pass on every due trigger' and the synchronize trigger, so the absent-consumer cost in 7.5, A7 and C4 (f) can be 10 times too low); the R10 declaration contradicts itself and misses QUEUE_RECORDS; map-level words (OWNERS_DIED, PRODUCERS_LIVE) are still undefined (CC-15). The new holes are in v2 machinery the state model does not contain. Two are major and both sit in the exit sequence: the unspecified second counting pass can double-count a late record against LOST_PENDING_AT_EXIT while EXIT_QUIET says 1, and the 'PENDING is 0' stop condition makes every exit with an uncommitted slot run to the 1-s deadline, with steps 3-5 undefined after it. The minor ones are on succession and death: SEQ left odd by a kill and a fold that is not idempotent; a STATE compare-and-swap that cannot carry GENERATION as the words are laid out; CLAIMS_LOST as an unlisted fourth class, with frame copies before the claim check; START skipped or waited for; LOST_WITH_OWNER double-counting. None needs a change to the writer, the switch table or a new wait.

## not fixed
### R13 / CC-13
- why: The two incompatible statements about a queue without room are still both in the text; the new table row did not say which trigger wins. 4.1's [v2] row (l.716): with no room, counters-only passes at 20 / 200 ms and 'at every 2 ms wake the thread only reads cons_pos'. Against it: 4.2 l.857-858 'A pass runs on every due trigger whatever the credit (4.1)'; 4.5 item 4 l.1108-1109 'Every application synchronize stays uncovered and triggers a pass (at most one per 2 ms)'; and the record timer's hold-off row (2 ms for 20 ms after the last pass that moved records). Under an absent consumer no pass is ever complete (PS6 l.913 needs a scan kernel; rows H/B1 make it incomplete), so SYNCS_COVERED freezes and every application synchronize stays due: llama-bench tg128 makes 9,749 per item (about 700/s), i.e. a counters-only pass every 2 ms, 10 times the cadence that 7.5 l.1977-1979 ('one switch kernel per 20 ms instead of two kernels per 2 ms'), A7 l.2185-2186 and C4 (f) l.3090-3091 ('one launch per 20 ms') state and price.
- repair: Say in 4.1 that while the queue has no room the synchronize trigger and the record timer only arm the 2 ms cons_pos read (no switch kernel), and delete or restrict 'whatever the credit' in 4.2 and 4.5 item 4 accordingly; or keep a counters-only pass per due trigger and correct 7.5, A7 and C4 (f) to 'up to one switch kernel per 2 ms while the application synchronizes', priced by C4 (a)'s idle arm (an upper bound: two kernels every 2 ms).

### R10
- why: The declaration the ledger points to contradicts itself and misses the word the revision added. 6.2 l.1525 says CONSUMED is low by at most one frame 'until the next consumer takes the claim'; 7.3 l.1887-1888 and decision 22 say the successor does not correct it. On the producer side 6.4 l.1617-1620 declares only ENQUEUED and RESERVED 'one pass behind the queue' after a kill between the prod_pos store and the word stores; QUEUE_RECORDS (word 47, new, 'never reset, never folded', written 'with ENQUEUED') has the same lag and keeps it for the life of the slot, so the slot-level line QUEUE_RECORDS = CONSUMED + records still in the queue (6.1 l.1496) is permanently off by that pass's records once the consumer reads the dead owner's frames.
- repair: Make 6.2 agree with 7.3 (low by one frame for good, per consumer death). Declare the QUEUE_RECORDS lag in 6.4 and decision 22, or let the new owner recount QUEUE_RECORDS at the fold as CONSUMED + the records of the frames between cons_pos and prod_pos (taken under the consumer claim or with the consumer's CONSUMED read after cons_pos).

### CC-15
- why: Partly open: producer words now have a writer/when table (7.2), but map-level words do not. OWNERS_DIED (new in v2, l.1846) and PRODUCERS_LIVE (l.1844) have no writer, trigger or values. Four places can turn a slot DIED (STATE lookup, both polls, the next claimer, 6.4 l.1624-1627), so OWNERS_DIED counts each death once only if it is tied to the winning compare-and-swap, and PRODUCERS_LIVE needs a decrement on DIED by someone; neither is said.
- repair: Add the map-level words to 7.2's kind table: OWNERS_DIED += 1 by whoever wins the LIVE->DIED compare-and-swap; PRODUCERS_LIVE +1 at a claim, -1 at EXITED and by the DIED winner; the same for LOST_WITH_OWNER, CLAIMS_LOST, NORING_*.

## regressions
### accounting-1 (major)
- where: 6.4 exit delivery step (4) 'A second counting pass, for EXIT_QUIET' (l.1596-1597) with step (3) (l.1594-1596) and row O2 under final (l.969)
- claim: The second counting pass is unspecified and, read as a counting pass, double-counts at the one point where the design claims exactness.
- evidence: Step (3): the counting pass rescans pending buffers once more and 'slots still pending after it are LOST_PENDING_AT_EXIT'. A counting pass runs with final, and final sets every late bit, so in step (4) row O2 issues a RESCAN of a pending buffer again. A slot whose late commit becomes visible between the two passes is then taken (compare-and-swap to 0, irreversible) and enqueued or counted DROP_EXIT_QUEUE_FULL although it is already in LOST_PENDING_AT_EXIT: line 3 of 6.1 is over by it. EXIT_QUIET can still be 1, because a late commit of a slot reserved before the close changes neither a counter sum nor a closed word's COUNT (the l.1612-1614 test). Also unsaid: whether counts that the second pass finds changed are published (then 'exact as of the counting pass' moves) or discarded (counts the agent holds and the reader never sees). C3's table (l.2947) lists 'EXIT_QUIET and the second counting pass' as not covered.
- repair: Make the second counting pass a switch kernel only (no scan kernel, job NONE, no late bits) that publishes only EXIT_QUIET; or book LOST_PENDING_AT_EXIT after the last pass that can take a record and publish that pass's counter differences.

### accounting-2 (major)
- where: 6.4 exit step (2) stop condition (l.1592-1593) against 4.5 (a slot that never commits, l.1092-1110) and PS0's exit deadline
- claim: Closing passes are repeated until PENDING is 0, which never happens with a slot that never commits or a writer still between W2 and W4 at exit; every such exit then spends the whole 1-s exit deadline, and what happens to steps (3)-(5) afterwards is not said.
- evidence: 'they are repeated until every shard is closed, no FIRST job is owed and PENDING is 0, or until the existing deadline' (1 s: MM:977, F/delivery.md 'snapshot deadline, in-call and exit 1 s'). 4.5 makes a never-committing slot a supported state (PENDING 'stays at least 1', l.1110), and R1's case (kernels still running at exit) leaves slots reserved and uncommitted. Step 2 then runs back-to-back two-kernel passes with a rescan of every pending buffer until the deadline. 'EXIT_DELIVERY = 1 only when ... the counting pass was consumed' (l.1599-1600): if steps (3)-(5) are cut by the same deadline, EXIT_DELIVERY stays 0 and the probe of 6.4 later reports the normal exit as DIED, with LOST_WITH_OWNER folded at the next claim; if they run past it, the deadline does not bound the exit. The model explores one further closing pass only (C3 table l.2947).
- repair: End step 2 when every shard is closed, nothing is owed and a rescan of each pending buffer took nothing (or the remaining slots are stuck by 4.5), not on PENDING = 0; reserve part of the deadline for steps (3)-(5) and say so.

### accounting-3 (minor)
- where: 4.2 PS5 (l.907-908), 6.2 'How a tool reads a consistent set' (l.1550-1554), 6.4 'No exit delivery' (l.1617-1620) and the fold (l.1660-1667)
- claim: SEQ added for R11 is left odd for good by a kill inside the PS5 store sequence, and the fold is not idempotent.
- evidence: PS5: SEQ odd, prod_pos, the ~40 status words, SEQ even. A kill anywhere in that sequence leaves SEQ odd; with NP = 1 and no later application process nobody changes it, so a tool following 6.2 ('retries unless both reads gave the same even value') retries for ever, and the words it would read are a mix of two passes, while 6.4 says they 'are those of the last consumed pass' except for the prod_pos window. A new owner killed during its fold ('With SEQ odd, the new owner adds its predecessor's ... words to the map-level retired totals ... and then starts its own words at zero') leaves the predecessor's words un-zeroed, and the next owner adds them to the retired totals a second time.
- repair: State that a set read with SEQ odd while STATE is DIED (by the probe) is final and torn, and that the identity cannot be read from it; make the fold idempotent (record the generation whose words were folded in a map-level word before zeroing, and skip a fold already recorded).

### accounting-4 (minor)
- where: 6.4 'STATE is changed by a compare-and-swap that carries the slot's GENERATION' (l.1627-1628) against 7.2 words 6 and 37 (l.1799, 1813, 1838)
- claim: As laid out the compare-and-swap cannot carry GENERATION, so R2's part (2) race is still open.
- evidence: STATE is word 6 with the values 0-3; GENERATION is word 37, another 8-byte word. A single-word compare-and-swap of STATE from LIVE to DIED still succeeds after a new owner claimed the slot, raised GENERATION and stored LIVE between the prober's 'lock free, holder not alive' test and its CAS: the live new owner is reported DIED. Only a word holding both, or a double-word CAS on adjacent words, closes it; the table rules out the first and the words are not adjacent.
- repair: Put the generation into word 6 (STATE in the low bits, generation above; the lookup of STATE returns both and 7.2 says so), or place STATE and GENERATION in one 16-byte aligned pair and use a 128-bit compare-and-swap.

### accounting-5 (minor)
- where: 4.2 PS5 claim check (l.903-906), A6 row 'producer claim lost' (l.2170), against section 1 (l.180-186), 6.4, 12.1 item 9 and decision 12 ('three classes')
- claim: CLAIMS_LOST opens a fourth uncounted class that the class lists omit, and the check placed after the frame copies does not stop two agents writing one queue.
- evidence: On a lost claim 'nothing is published, the agent stops enqueuing': the records of that pass and every later attempt of that live process (counted on its own device block) reach no word; CLAIMS_LOST counts passes at map level. Section 1, 6.4, 12.1 item 9 and decision 12 still say three classes. PS5 places the pass's frames into the queue before 'Then, in this order: check that this process still holds the producer claim': a claim can only be lost to a claimer whose holder_alive said 'gone' for a live holder (e.g. a pid-namespace hint mismatch, nv_gpu_device_hash_map.cpp:277-283), and that claimer writes its START frame at the same prod_pos and publishes it; the old agent's copies already in progress then overwrite published bytes. BLD-5's 'two agents then write one single-producer queue (torn frames)' remains for that case.
- repair: List the lost-claim process as a fourth declared class (bounded for records by 2 x NSH x CAP, unbounded for drops) in section 1, 6.4, 12.1 and decision 12; check the claim before the first frame copy of a pass as well as before prod_pos, and let a new owner start writing only after one claim-check period of the old one.

### accounting-6 (minor)
- where: 4.2 room rule 5 (l.833-835) against 6.4 (l.1654-1656) and 7.3 (l.1876-1878)
- claim: The START frame is both skipped and waited for, and the batch's pid depends on it.
- evidence: Rule 5: 'A fixed frame that still finds no room (several owners of one slot with no consumer in between) is skipped and counted in FRAMES_SKIPPED.' 6.4: every owner writes START 'before any other frame, and until that frame is placed it runs counters-only passes'. If START is skipped the owner's data frames follow without it, and 7.3 takes a batch's pid 'from the frame's own generation bits and the START frames the poll has walked'; the same holds for a consumer that attaches after an earlier consumer consumed that generation's START.
- repair: START is never skipped (the owner waits, counters-only, as 6.4 says; drop START from rule 5's skip); the poll falls back to OWNER_PID when a frame's generation bits equal the slot's current GENERATION.

### accounting-7 (minor)
- where: 6.4 succession, LOST_WITH_OWNER (l.1664-1666) with 6.2 IN_FLIGHT (l.1522) and OPEN (l.1516)
- claim: LOST_WITH_OWNER, 'records known to have been on the device and never delivered', adds a bound to gauges it overlaps.
- evidence: It is OPEN + PENDING, plus IN_FLIGHT_BOUND if a pass was in flight. IN_FLIGHT_BOUND is 'granted shards x CAP + the records behind LATE_RESERVE': the in-flight pass sealed the buffer whose count is in OPEN and rescans the slots that are in PENDING, so those records are counted twice. OPEN is attempts, not records: after a failed CLAMP left = COUNT(peek) can exceed CAP.
- repair: LOST_WITH_OWNER = min(OPEN, NSH x CAP) + PENDING as the known part; put the in-flight bound in a separate map-level bound word.

### accounting-8 (minor)
- where: 6.4 exit step (2) 'Taken records that fit outside FINAL_RESERVE go into the queue' (l.1593-1594) against room rule 1 (l.798-800)
- claim: Forced exit grants are not charged against LATE_RESERVE, so at exit the newest buffer's records displace older late records whose room rule 1 kept.
- evidence: Per shard one job per pass: row X's FIRST(A) runs before row O2's RESCAN of the pending buffer. FIRST(A) may fill everything outside FINAL_RESERVE, including the room rule 1 held for the pending slots; their rescan in the next closing pass then finds none and they become DROP_EXIT_QUEUE_FULL. Counted, but against keep-the-oldest (6.3) and against 'keeps its room in LATE_RESERVE until it is enqueued'.
- repair: Let a forced exit grant use avail (outside FINAL_RESERVE and LATE_RESERVE) and send what does not fit to DROP_EXIT_QUEUE_FULL, or rescan pending buffers before row X's FIRST job at exit.

### accounting-9 (minor)
- where: 4.2 room rule 6 invariant (l.836-837) with FINAL_RESERVE (l.794, 831-833)
- claim: 'avail >= 0 at every pass boundary of a live process' is false for a successor owner whose predecessor spent FINAL_RESERVE with no consumer in between.
- evidence: avail subtracts the whole 1,024 B of FINAL_RESERVE whatever was spent from it; after the predecessor's final LOSS + EXITED + pad and the successor's START (up to 584 B) the successor starts with avail as low as -584 B. Harmless (rules 2, 3, 5 need avail above positive thresholds, so nothing is taken), but the stated invariant does not hold, and the room enumeration excludes 'START frames and succession' (l.3030-3031).
- repair: State rule 6 as 'avail >= 0 from an owner's first grant on', or 'avail >= -(FINAL_RESERVE spent)'.

### accounting-10 (minor)
- where: 7.5 [v2] (l.1966-1967) and A6 'slow or absent consumer' (l.2157) against 6.2 hint-part split (l.1518) and the CLAMP attribution (l.1517)
- claim: Under an absent consumer the refusals are not all in DROP_FULL_CONSUMER, and one B1 pass books its two parts under different reasons.
- evidence: With a late slot in the other buffer the shard sits in row B1 without a grant for as long as the consumer is away; its CLAMP books over_queue (CONSUMER), while the hint part, nearly all of the loss, goes 'to the reason of the shard's last row (H: consumer, B1: pending)', i.e. DROP_FULL_PENDING. HELD_PASSES counts the same pass as 'the queue had no room'. (The split is SYNTHESIS.md's; 7.5's sentence was rewritten in v2.)
- repair: Attribute the hint part of a B1 pass without a grant to CONSUMER, as its CLAMP and HELD_PASSES do, or restate 7.5 and A6.

### accounting-11 (minor)
- where: 2.2 l.303, 6.5 l.1707-1708 and 10.1 pre-pass ('claim a producer slot, cuMemAlloc') against the identity levels of 6.1 (l.1491-1498)
- claim: A process that claimed a producer slot and then failed its buffer allocation has attempts in no identity line.
- evidence: It gets a counters-only block and every attempt is NORING; the per-owner line has no DROP_NORING term and the map-level line is 'for processes without a slot'. Whether such a process keeps or releases its claim, and whether it counts in NORING_STARTED/EXITED (2.5 speaks only of processes without a slot), is not said.
- repair: Release the claim before falling back to the counters-only block (the process is then 'without a slot' in every respect), or add DROP_NORING to the per-owner line.

# verifier: figures

## verdict
Stands with repairs; no blocker. Of the 28 findings in this group, 25 are fixed in substance (the design or the claim changed, not only the wording). F5, F6 and CC-5 are fixed only in part. F8's partial rejection holds. Every code citation the second revision added was opened and says what the text claims. All of v2_figures.py's figures recompute. Nothing in the revision touches a row of 4.3, a room rule or an exit step, so the statement that C3 need not be rerun holds. What the revision added has one major misfire: C5's drop-path rule sends a measurement equal to the design's own 0.060-0.068 ns estimate into decision 13's band and mislabels that band as 8-12% (it is 5.9-10.7%). It also has minor holes:
- region gaps in C4 (b2) and (h) and C9 rules 1 and 3;
- C4 (g) measures one in-call pass instead of the loop;
- FATBINS_UNPATCHED overcounts on the late listener path, and once more if both 6.5's and 10.1's mechanisms are built;
- CLAIMS_LOST is an undeclared fourth uncounted class that contradicts the summary;
- inconsistent B1 loss attribution, ALIGN in processes without a slot, and C9's milestone lacking the queue;
- a pinned-staging-only PASS_WORK_NS estimate, a mislabelled FIG-3 row, the PRODUCERS_REFUSED qualifier, the binomial width, and the decision 17 figures.
Each repair is local to its section.

## not fixed
### F5
- why: 3.5 (lines 650-659) prints lane-0 parts as '5.7 to 32 times' the per-thread figure. It says the lower end 'is the smallest measured ratio of a single instruction'. The atom ratio comes from F/basis.md 4.1: lane 0 on one word per warp costs 1.57 / 2.06 / 5.56 ns per warp, against all 32 lanes at 0.275 / 0.465 / 0.445 ns per thread (anchor / large / full). That gives 5.7 / 4.4 / 12.5, so the smallest measured ratio is 4.4 (large shape), not 5.7. Every lane-0 lower end therefore rests on the anchor shape, not on the stated rule: W1 0.19, call 0.09, kept 3.5 (summary line 198, A1/A2) and dropped 0.3. With 4.4 they are 0.15, 0.07, 3.44 and 0.26. Nit: the untagged upper-bound argument ('a warp-wide instruction with one active lane costs at most what it costs with 32 active lanes') sits below the one ratio FIG-1 prints for the fence, 32.4.
- repair: Either say 'smallest ratio measured at the anchor shape', or use 4.4 and reprint the lane-0 lower ends (kept 3.4-6.2, dropped 0.26-2.2) in 3.5, section 1 and A1/A2. Tag the 32x bound [inferred] and note the fence's 32.4.

### F6
- why: Both every-thread rows (line 669, with v2_figures.py REL_FORM) price 'the release form of the commit 0.02-0.03 [empty, per thread, the lane's own slot]'. The source, F/basis.md 4.3, is a different measurement: 'acquire on a CAS plus release on a store, against the relaxed forms ... 0.0199 / 0.0197 / 0.0275', a claim-and-release pair. The same table also says: 'Not isolated anywhere: one st.release.gpu against one st.relaxed.gpu.' F6 asked each part to carry its basis; this part names a measurement that does not exist.
- repair: Relabel the part as 'acquire CAS + release store against relaxed forms (a pair), an upper proxy; the release store alone was never isolated'.

### CC-5
- why: The ledger says the falsifier and the report were reconciled, but 12.1 still disagrees with C5's rules. (1) 12.1 item 3 (lines 2489-2491) makes the kept-path falsifier fire only 'each beyond the resolution of its cell'. C5's kept path (lines 3148-3153) also stops when 'Within the resolution of a threshold: treated as above it'. (2) 12.1 item 4 (2495-2496) says 'Falsifier: C5 above 0.10 ns per attempt'. C5's branch above 0.10 first takes the inline form if C2 allows it (3131-3133), and its 0.02 band moves the effective edge to 0.08 (see regressions).
- repair: Have 12.1 items 3 and 4 quote C5's regions exactly: within resolution counts as above; above 0.10 means the inline form if C2 allows it, otherwise stop.

## regressions
### figures-1 (major)
- where: 13 C5 'Drop path, every thread', lines 3124-3133; decision 13 lines 3419-3423; 12.1 item 4
- claim: The 0.02-ns band sends a measurement that equals the design's own estimate to the wrong branch, and mislabels the band's A3 figure.
- evidence: C5 reads: 'a value within 0.02 ns of a threshold counts as above it. At most 0.07 ns per attempt: A3 stands as estimated. Above 0.07 and at most 0.10: ... A3 is reported at the measured value, 8-12% below the probe alone'. The estimate is 0.060-0.068 (3.5, FIG-2). Every value in it lies within 0.02 of 0.07, so confirming the estimate lands in the decision-13 branch; 'stands as estimated' is reached only at d <= 0.05, below the estimate's low end. Recomputed with FIG-7's inputs (kept records 0.10-0.60 ms, probe alone 46.72-47.00 tok/s): d = 0.05 gives 5.9-7.9% below; 0.060-0.068 gives 6.9-9.6%; 0.08 gives 8.8-10.7%; 0.10 gives 10.7-12.5%. The '8-12%' branch therefore actually covers (0.05, 0.08], which is 5.9-10.7%. Decision 13 (a) 'Accept up to 12% below ... (C5's band up to 0.10 ns)' effectively ends at 0.08 ns / 10.7%. A measured 0.085-0.10, which (a) accepts, is sent to the inline-or-stop branch.
- repair: Write the regions so that the estimate can confirm itself. For example: d + 0.02 <= 0.09: A3 stands, restated at d; d - 0.02 > 0.10: inline form or stop; otherwise decision 13. In each branch print A3 at the measured d, not a fixed '8-12%'.

### figures-2 (minor)
- where: 13 C4 (b2), lines 3076-3080
- claim: The guard rule is written for a 2 ms period only, though (a)/(d) may change the period.
- evidence: (b2) reads: 'at most 0.5 ms: the guard does not bind at 2 ms. Above: the period is 4 x PASS_WORK_NS and section 8 is restated with it.' (d) (3085-3087) can make the default 5 ms, 10 ms or synchronize-only. Example: at a 10 ms period with PASS_WORK_NS = 0.6 ms, (b2) sets the period to 2.4 ms, shorter than what (d) chose. The guard binds only above period/4.
- repair: Read (b2) at the period that (a)/(d) leaves: PASS_WORK_NS at most a quarter of that period means the guard does not bind; above it, the period becomes max(that period, 4 x PASS_WORK_NS).

### figures-3 (minor)
- where: 13 C4 (h) lines 3103-3106; C9 rule 1 lines 3249-3254; C9 rule 3 lines 3269-3271; reading rule lines 2848-2852
- claim: Three new rules leave a region with no outcome, against the section's 'Every rule below has an outcome for every result' (line 2833) and the 'What changed' list (lines 55-56).
- evidence: The reading rule: "'Clearly at or below T' means d + r <= T; 'clearly above T' means d - r > T; anything else is 'within the resolution of T', and each rule says what happens then."
- (h): 'A loss within 2.3 points ... changes nothing; a loss clearly above 2.3% is added to A4's statement'. With r = 2.3 for this cell (table line 2846), a loss in (2.3, 4.6] matches neither branch.
- C9 rule 1: 'within the range ... or better: section 8 stands ... Clearly below that range ...'. A value between (low - r) and low matches neither.
- C9 rule 3: 'Within 2 points ...: stands. Lower by more: ...'. A kept share more than 2 points above the formula has no outcome.
- repair: Give each rule its missing branch. (h): above 2.3 and not clearly above 2.3, repeat with 6 rounds and then apply the same reading. C9 rule 1: within resolution of the low end, repeat; still within, section 8 stands. C9 rule 3: higher by more than 2 points, restate the formula's assumptions (full seals, no held pass).

### figures-4 (minor)
- where: 13 C4 (g), lines 3097-3102, against A9 lines 2202-2210 and 4.2 in-call mode lines 920-930
- claim: The in-call cell measures one pass per synchronize, a mode the design does not have, and its rule offers in-call as the default on that figure.
- evidence: C4 (g): '(one pass inside every interposed application synchronize ...) at most 0.2 ms ...: in-call delivery can be offered as the default ... at its measured price'. 4.2: 'In-call mode repeats PS1-PS6 inside the synchronize call until a pass is complete ...'. A9: 'That estimate is for one pass per call; this design repeats passes inside the call, so here it is a lower bound.' The cell therefore measures the lower bound, and the rule treats it as the price.
- repair: Run (g) with the loop of 4.2 and report passes per call and time per synchronize. Otherwise state that (g)'s figure is a lower bound and that it cannot by itself make in-call the default.

### figures-5 (minor)
- where: 6.5 'A tool's module left unprobed ...', lines 1741-1750; 10.1 line 2286 (and the frida_setup row, 2284)
- claim: FATBINS_UNPATCHED would not count fatbins, as stated ('The word counts fatbins, not attempts').
- evidence: There are two problems.
(1) The late listener path retries the fatbin. Opened: nv_attach_fatbin_record.cpp:259-270 (try_loading_ptxs throws 'PTX passes failed'; ptx_loaded is set only at :353, on success). nv_attach_impl_frida_setup.cpp:320 and :354 call try_loading_ptxs on every __cudaRegisterFunction and __cudaRegisterVar, and the wrapper (:420-434) catches each throw. A listener call 'from the late listener wrapper' therefore adds 1 per registered function and variable of one failing fatbin.
(2) The two passages specify different mechanisms for the same route. 6.5 calls the listener 'at the two silent returns of (2)'. 10.1 turns those returns 'into recorded errors', which then reach the listener at :2584 (or :270 -> :2097 / the wrapper). Built together, they count one fatbin twice.
Also, 10.1's frida_setup row cites only :625-675 (the synchronize replacements), not the wrapper.
- repair: Keep one 'reported unpatched' flag per fatbin_record and call the listener once per record, where the fatbin is finally loaded unpatched. Turn the silent returns into errors only, with no direct listener call. Add the wrapper's lines to 10.1.

### figures-6 (minor)
- where: 4.2 PS5 lines 900-906; A6 row line 2170; section 1 lines 172-174 and 180-186; 12.1 item 9 line 2525; decision 12 line 3406
- claim: A pass that finds its claim lost takes records it never enqueues, and its later attempts are in no word. This class is missing from the declared classes, and it contradicts the summary's room guarantee.
- evidence: PS5 places the pass's frames first ('Frames are placed by room rule 4 ... write a LOSS frame') and only 'Then, in this order: check that this process still holds the producer claim ...; if not, nothing is published, the agent stops enqueuing, and it adds 1 to ... CLAIMS_LOST'.
- The scan kernel has already taken those slots (commit word 0). CLAIMS_LOST counts passes, so the taken records are in no word, and the live process's later attempts are counted only on its device.
- Section 1 says 'a live process never takes a record it cannot enqueue; ... DROP_NO_ROOM counts it if it ever happens' and 'Three classes have no count'. A6 says only 'that pass publishes nothing and the agent stops'.
- The frames were written past prod_pos into a queue whose claim another agent holds. That is the two-writer hazard the claim exists to prevent.
This sits on BLD-5's ground; it is reported here as a consistency regression.
- repair: Check the claim in PS1 too, before enqueuing kernels and before writing any frame. On a lost claim, add the pass's taken records and the OPEN/PENDING gauges to a map-level word (as LOST_WITH_OWNER). Declare 'claim lost in a live process' as a fourth class in section 1, 6.4, 12.1 item 9, decision 12 and A6.

### figures-7 (minor)
- where: 6.2 row 'hint part of DROP_FULL', line 1518, against the 4.3 B1 bookkeeping (line 981), 7.2 word 24 (line 1833) and 7.5 (lines 1966-1967)
- claim: Row B1 without a grant attributes its overshoot and its hint refusals to different reasons.
- evidence: 6.2: the hint difference goes 'to the reason of the shard's last row (H: consumer, B1: pending, else burst)'. 4.3 B1: 'CLAMP success: COUNT(peek) - CAP -> over_pending with a grant, over_queue without'. HELD_PASSES counts 'B1 without a grant: the queue had no room'. With an absent consumer and one pending slot, the overshoot goes to DROP_FULL_CONSUMER while the hint refusals (nearly all of the loss) go to DROP_FULL_PENDING. That contradicts 7.5: 'every refusal is in DROP_FULL_CONSUMER'.
- repair: In the 6.2 row: B1 without a grant counts as consumer, B1 with a grant as pending.

### figures-8 (minor)
- where: 2.5 lines 459-461; 6.5 lines 1707-1708; A6 line 2161; against 6.1 line 1498, 7.2 lines 1845-1846 and 3.1 lines 534-557
- claim: The texts disagree on whether a process without a producer slot can count ALIGN.
- evidence: 2.5: 'SIZE, UNROUTED and NORING can'. 6.5: '(NORING, or SIZE / UNROUTED)'. A6: 'with that process's SIZE and UNROUTED counts'. But 6.1 has ATTEMPTS_NORING = DROP_NORING + their DROP_SIZE + DROP_ALIGN + DROP_UNROUTED, and 7.2's map words include ALIGN. 3.1 lists the size, counters-only and alignment decisions without saying which takes precedence for a counters-only process.
- repair: State the patch-time precedence (size, then alignment, then counters-only), and add ALIGN to 2.5, 6.5 and A6 (or remove it from 6.1 and 7.2).

### figures-9 (minor)
- where: 13 C9 'Cells', lines 3244-3248, against 10.5 lines 2371-2373
- claim: C9 at the first milestone reads words that the milestone does not have.
- evidence: C9: 'Before the build the shim has no queue and frees at once, so HELD_PASSES is 0 by construction; at the milestone the status words give all of these.' 10.5 defines the first milestone as 'device functions, routing, the two reader kernels and the MM kind with status words, before the queue, the polls and the claim code'. HELD_PASSES (queue room) is therefore also 0 or undefined at the milestone. Rule 1's measured pass term would also lack the queue copy and the per-pass claim calls that 6.4 puts inside PASS_WORK_NS.
- repair: Either put the queue (room rules, frames) into the first milestone, or say that HELD_PASSES and the queue and claim share of the pass term are read only at a later milestone.

### figures-10 (minor)
- where: 4.7 lines 1190-1196; section 8 branch (i) lines 2036-2040; A4 (1) lines 2118-2120; c3/v2_figures.py lines 95-102
- claim: The PASS_WORK_NS estimate silently assumes pinned staging.
- evidence: FIG-3 counts '2 launches 16-200 us'. PS3 (line 864) adds, 'With device staging (4.6) also the stream-ordered copy', a third enqueue call. 4.6 (lines 1152-1154) says which variant the board selects is unrecorded. At E = 65,536 the estimate's upper end is 0.50 ms. One more enqueue at the b5 call range (8-100 us) puts it above branch (i)'s 0.5 ms condition, which 4.7 and A4 call 'at the edge'.
- repair: Print the estimate for both variants (three enqueue calls with device staging), and state which variant branch (i) and A4 (1) assume at 65,536.

### figures-11 (minor)
- where: LEDGER-v2.md F2 entry, lines 301-302; c3/v2-figures.txt FIG-3 row 'own work or completion 2.0 ms x 4 -> one pass per 8.0 ms'
- claim: The ledger and the FIG-3 label multiply the completion time by 4, against the design's formula.
- evidence: DESIGN 4.7 line 1178: 'E / max(period, completion time of a pass, 4 x PASS_WORK_NS)', and lines 1188-1189: 'with a completion time of 8 ms, 4.1M/s'. The guard of 4.1 is on CPU work only. The ledger says 'a 2 ms completion under a 4-times rule 4.10M/s'; under the design's formula a 2 ms completion gives 16.4M/s.
- repair: Relabel the FIG-3 row 'own work 2.0 ms, or a completion time of 8 ms', and correct the ledger sentence.

### figures-12 (minor)
- where: 6.5 lines 1711-1719; A6 row line 2162
- claim: 'PRODUCERS_REFUSED on every path' is narrower than A6 states, and the cited early returns do not do what the text says.
- evidence: 6.5: 'adds 1 ... on every path that leaves extra_buffer 0, once the process is known to have a CUDA link and a stream map ... The existing pre-pass ... returns with a log line only at such places ([verified] bpf_attach_ctx_cuda.cpp:637-646, 696-700, 708-714)'.
- Opened: :637-646 return with no log line, and before the CUDA-link test at :655-675.
- :637 includes direct_run, which is bpftimetool cuda (bpf_attach_ctx.hpp:167-170).
- By 6.5's own qualifier, a 1534 pre-pass of the same shape leaves extra_buffer 0 there with PRODUCERS_REFUSED unwritten, while A6 says 'written on every such path'.
- Whether FATBINS_UNPATCHED catches the resulting throw depends on when the listener is installed, which 6.5 does not say.
- repair: Install the listener, or write the word, before the early returns. Otherwise declare direct run unsupported for type 1534 (refused at attach, with a status word).

### figures-13 (minor)
- where: 13 C8 (e) lines 3219-3220; C9 rule 2 lines 3255-3256
- claim: The 0.4-point width assumes independent passes.
- evidence: The width is '[computed: 3 x sqrt(0.01 x 0.99 / 5,000)]', which treats 5,000 passes as independent trials. Held passes come in runs (a queue without room holds consecutive passes until the consumer frees a buffer), and blocked passes come in B1, B2, O1 sequences (4.5). The effective sample is smaller and the width wider, so the 0.6% / 1.4% cut-offs can be crossed by noise.
- repair: Compute the width over episodes (runs of held or blocked passes) or over blocks of passes, or state the independence assumption beside the figure.

### figures-14 (minor)
- where: Decision 17, lines 3456-3460
- claim: Side (b)'s cost figures are selected unfavourably.
- evidence: Decision 17 says 'hand-written per-thread stores there cost 2.0 times (8 B: 0.065 against 0.032 ns) to 4.0 times'. F/basis.md 4.4 gives 8-B stores (device/registered) of 0.032/0.065 (anchor), 0.060/0.060 (large) and 0.174/0.215 (full), i.e. 1.0-2.0 times. It also says 'today's real-kernel path with word copies costs 14.6-14.75 ns per record there', while 3.5 (lines 684-689) calls the same o-word figure 'registered memory, one ring per thread, the busy word and a system fence: an upper anchor ..., not a prediction'.
- repair: In decision 17, print the shape range (1.0-2.0x for 8-B stores, about 3.5-4.0x for 32-B records) and carry the o-word caveat.

# verifier: protocol

## verdict
All 24 findings of the protocol group are fixed in substance. The table, the pass rules and the accounting changed, not only the wording; none is wrongly rejected, and not_fixed is empty.

v2_runs.py encodes every row and every bookkeeping entry of the revised 4.3, and its deviations are supersets or equivalent. Every figure that C3 and the ledger quote matches v2-output.txt. The quick layer reruns identically, the regression runs A1 to A3 reproduce the counts of recmc-output.txt, and the controls fail as stated.

Eight minor problems remain, all outside the state model, and none needs a wait or a new drop exit:
1. The new second counting pass can take records that were already declared LOST_PENDING_AT_EXIT.
2. "PENDING is 0" lets one stuck slot use up the whole exit deadline, so the counting passes never run.
3. The widened in-call loop can stall up to 1 s per call under a second writing stream with a stuck slot.
4. The copy-retry rule is not tied to PS0's query.
5. The routing rule admits a record pointer based on %SPL.
6. A successor owner's avail can start negative, against rule 6's stated invariant.
7. Two reason assignments for DROP_FULL contradict each other.
8. C3's mapping table omits the in-call loop and the bound after a failed reader.

## not fixed
## regressions
### protocol-1 (minor)
- where: 6.4 exit steps (3)-(4), lines 1594-1597 and 1612-1616; row O2, line 969; identity line 3, line 1494
- claim: The second counting pass, new in v2, has no stated job. As a counting pass it is `final`, so row O2 issues a RESCAN ("final sets it"). That RESCAN can take a slot that the first counting pass already declared LOST_PENDING_AT_EXIT. The record then counts in both ENQUEUED and LOST_PENDING_AT_EXIT, and the third identity line overshoots RESERVED by one per such record. Step 3's "rescanned a last time" is contradicted. Run without `final`, row O1 (closed word, a FREE buffer, not final) would reopen a buffer after the exit's counting pass.
- evidence: Line 1596: "a pending buffer is rescanned a last time; slots still pending after it are LOST_PENDING_AT_EXIT. (4) A second counting pass, for EXIT_QUIET". Row O2: "RESCAN of a pending buffer if late_ok (final sets it)", alternating, so the second pass rescans the other pending buffer. A late commit between the two counting passes is exactly the after-main class that EXIT_QUIET exists for. The model has no second counting pass (C3 not-covered row, line 2947).
- repair: Run the second counting pass as a switch kernel only: final rows, an empty late mask, no job; it harvests and sums the counters. Or set LOST_PENDING_AT_EXIT from PENDING after the last exit pass, and say which counting pass the identity is exact for.

### protocol-2 (minor)
- where: 6.4 step (2), lines 1590-1600; 4.5 item 5, line 1110
- claim: Step 2 repeats closing passes "until every shard is closed, no FIRST job is owed and PENDING is 0, or until the existing deadline". With a slot that never commits (4.5: retired for the life of the process), PENDING never reaches 0, so step 2 always runs to the deadline. That deadline is the single deadline of the whole exit delivery, so no time is left for steps 3-4. Then EXIT_DELIVERY = 0 (line 1599 needs the counting pass consumed), EXIT_QUIET = 0, the last counter sums and closed-word COUNTs are never read, and LOST_PENDING_AT_EXIT is never set. That contradicts 4.5 item 5 ("the slot is LOST_PENDING_AT_EXIT at exit"). The wording was already in SYNTHESIS.md and the rewrite kept it, although the revision now has a stuck-slot classification it could use here.
- evidence: MM:939-943: one try_lock_for(200 ms), then deliver_locked(exit, now_ns() + 1000000000) for the whole exit. The model stops after one extra closing pass (exit_extra = 1), and C3 lists "more than one further closing pass" as not covered.
- repair: End step 2 once the word is closed, nothing is owed, and one round of rescans took nothing (or once PENDING counts only non-stuck slots). Reserve part of the exit deadline for the two counting passes.

### protocol-3 (minor)
- where: 4.2 In-call mode, lines 920-930 (the IL-9 answer); 4.5 "Meanwhile", lines 1081-1091
- claim: The loop can run to the 1 s deadline in every synchronize call when a slot is stuck and a second stream keeps writing during the call. The continue conditions added for IL-9 (a) (B1 with a grant; O1) keep firing in the 4.5 cycle B1, B1, B2, O1. No pass is complete: the word is closed, or a slot is pending, and even a slot classified stuck needs row E with COUNT(peek) = 0, which continuous writes prevent. So the stop condition (every incomplete shard held for credit or waiting for a writer) never holds. Each cycle also closes the shard for one pass period. SYNTHESIS.md's loop stopped at the first B1. IL-9 (b)'s wait of 1 s per call comes back through another cause; with no stuck slot, repeated row S under continuous writes already did this before.
- evidence: Lines 922-926 list the continue and stop conditions; the cycle is at lines 1084-1088. A5 and 5.6 row 6 allow writes from two streams. A9 prices in-call delivery per pass or per call (lines 2202-2209), never as a stall of up to 1 s. The model has no in-call loop.
- repair: Cap the passes of one call, for example one B1, B1, B2, O1 cycle plus one pass per shard. Or stop once every shard has been sealed or closed by a pass enqueued after the synchronize and each pending buffer has been rescanned once.

### protocol-4 (minor)
- where: 4.2 PS4, lines 877-883, against PS0 lines 763-773 and PS5 line 886
- claim: The copy retry of the IL-10 answer is not tied to the in-flight test. PS0 ends an in-flight pass on the first successful query and then reads staging. The text does not say when the failed copy is enqueued again, nor how often it is retried before READER_STATE = failed (copy). If the retry waits for a later trigger, the query succeeds once the two kernels are done, and the agent reads host staging that the copy never wrote: pass p-1's header and tags. PS5's "check the header's pass number" has no action for a mismatch. The taken records are then either delivered twice or skipped and overwritten by the next scan (the IL-10 outcome), caught only afterwards by UNACCOUNTED_MAX.
- evidence: Line 773: "staging is read exactly once, when a later query succeeds". Line 879: "only the copy is enqueued again". Line 886: "Per shard: check the header's pass number." The model has no copy task.
- repair: Let the in-flight mark record that the copy is still owed. PS0 enqueues the copy before it queries, and only a query after a successful copy enqueue ends the pass. A header whose pass number is not the pass's own is a counted fault, never consumed. State the retry bound.

### protocol-5 (minor)
- where: 3.1 "where the record lies", lines 541-552; 10.2 item 1, lines 2297-2301; against C2, lines 2905-2906
- claim: The routing condition admits a record pointer based on %SPL. 3.1 routes "a frame slot at an offset that is a multiple of 8" and defines a frame slot by stack_slot(): "%SP or %SPL plus a constant". %SPL is the depot's local address, and W3's `ld.u64 [ptr + 8k]` is a generic load, so a passed-through %SPL-based pointer reads the wrong memory. BLD-1's repair said "Route only when the base is %SP"; C2 checks for %SP; 3.1 and 10.2 do not restrict the base.
- evidence: RT:375-377: "base %SP (the frame's generic address) or %SPL (its local address) plus a constant". 3.2 W3 has no state space on the load. Every dump that was read shows param3 as %SP plus a constant, so this is a hole in the rule as worded, not a known tool.
- repair: Route only when stack_slot() returns base %SP (has_frame() confirmed) and the offset is a multiple of 8. A %SPL base goes to the ALIGN refusal, or is converted with cvta.local in the routed block.

### protocol-6 (minor)
- where: 4.2 room rules 5-6, lines 825-837; 6.4 succession, lines 1654-1656; C3 room, lines 3030-3031
- claim: Rule 6's invariant "avail >= 0 at every pass boundary of a live process" is false for a successor owner when no consumer ran between the owners. The predecessor's final LOSS and EXITED frames (plus a pad) and the successor's START frame lie in FINAL_RESERVE, up to 584 B by rule 5's own sum. The successor's avail subtracts the full 1,024 B again, so it starts as low as -584 B. Grants are not affected (none are given), but the statement is an invariant. For a later owner the START frame can find no room: rule 5 says such a frame is "skipped and counted in FRAMES_SKIPPED", while 6.4 says the owner "runs counters-only passes until that frame is placed", which is never if it was skipped.
- evidence: [computed] Before the exit, used <= Q - 1,024. Then 176 + 80 + 248 + 80 B are added, so used <= Q - 440 and the successor's avail = Q - used - 1,024 >= -584. The room enumeration leaves out START frames and succession.
- repair: State rule 6 for an owner whose predecessor's fixed frames have been consumed, or subtract only the unspent part of FINAL_RESERVE. Say that a START frame waits for room and is never skipped.

### protocol-7 (minor)
- where: 6.2, rows "overshoot part" and "hint part", lines 1517-1518; 7.2 HELD_PASSES, line 1833
- claim: The reason given to the hint part of DROP_FULL disagrees with the reason the same rows give their CLAMP. Row B1 without a grant is "held for credit" (HELD_PASSES) and its CLAMP books over_queue (CONSUMER), yet the hint refusals after it go to "B1: pending". Row R's CLAMP books PENDING, yet its hint refusals go to "else burst". Under overload the hint part is "nearly all" of DROP_FULL, so this rule decides the reason split.
- evidence: Line 1517: "at a CLAMP over_queue in row H and in row B1 without a grant, over_pending in row B1 with a grant and in row R". Line 1518: "(H: consumer, B1: pending, else burst)".
- repair: Split the hint part by the row's own reason: H and B1 without a grant go to CONSUMER; B1 with a grant and R go to PENDING; otherwise BURST.

### protocol-8 (minor)
- where: 13 C3, mapping table lines 2940-2947 and lines 2949-2955; 4.3 model note, lines 1016-1019
- claim: Three revised rules are neither in the model nor in C3's "not covered" list. (1) The in-call loop's continue and stop conditions (4.2, the IL-9 answer). (2) The bound after a failed reader, 2 x NSH x CAP: the model's in_flight_bound kind checks only the per-pass bound, and "READER_STATE after two launch errors" is listed as a superset that checks no bound. (3) Room rule 3's "a shard with an owed FIRST job is not granted": the model grants it, which is harmless because row R comes first. Separately, "reproduces recmc-output.txt state for state" overstates what was checked.
- evidence: recmc.py line 461: BOUND = (CAP if g or f) + pending. v2_runs.py lines 785-796 compare only the (states, transitions) counts and one depth, not state sets. The mapping table has no in-call row.
- repair: Add the in-call loop, the failed-reader bound and the owed-shard grant to the "not covered" row (or model them). Write "with the same state and transition counts" in place of "state for state".

