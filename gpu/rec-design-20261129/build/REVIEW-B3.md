# Independent review of B1-B3 (2026-12-02)

One reviewer (a fresh agent given the code, STAGE1.md, SPEC and PLAN.md, not the
implementer's conclusions), read-only, `git diff 004216068 8c97d3a50` in
bpftime-proto-70f7. It regenerated both PTX headers with the Makefile's command: byte
identical to the committed ones.

**Verdict:** no correctness bug in the protocol code (nothing loses, duplicates or tears a
record, miscounts an attempt, or reuses a buffer early). Nine findings: test gaps, spec
deviations, nits.

Checked and sound (reviewer's words, condensed): writer W1-W4, F1, F2 and the commit word's
masks; every seal, close and harvest is one acq_rel exchange whose old value gives every
count; the CLAMP keeps bits 5-0 and only the reader lowers COUNT; ID1 and reserved = copied +
pending hold for every row; COUNT's 58 bits cannot overflow under the hint and the CLAMP; the
row table matches STAGE1 section 4; the quiet test, reuse and 4-bit LAP repetition are safe
(a buffer is offered only when FREE, so no stale commit word exists); the payload's release
and acquire pair at .gpu scope, the reuse chain runs through the exchange and W2; the scan's
ballot counting is equivalent to per-lane adds; layout fields do not overlap; the
fingerprint in the PTX equals the host's.

| # | finding | kind | applied |
|---|---|---|---|
| F1 | text test accepted any number of weak stores: done's store of 0 made weak (SPEC 5.2 forbids) survives | test gap | weak stores pinned per kernel (switch 20, scan 4) |
| F2 | exchanges counted `>= 1`: one of the three as load + store survives | test gap | pinned `== 3` |
| F3 | orders checked by count, not position: the scan copying before its acquire survives; W4 before W3 was caught only through the STALL build | test gap | text order checks in the scan and in emit |
| F4 | exit rescans of row C and the both-pending alternation never exercised; pending at exit checked only with a stall | test gap | r-exit-pending (stalls in both buffers, one released between the exit passes); pending at exit checked everywhere |
| F5 | SH_LEFT, SH_JOB_EP, SH_EPOCH and whether LAP advances never checked | test gap | per-pass mirror of open buffer, laps, epochs, the COUNT left open |
| F6 | scan is one thread per slot without a stride (SPEC 4.4 strides): a smaller launch leaves slots untaken for good; full-mask ballot assumes whole warps | spec deviation | stride loop; ballot over the warp's existing lanes; r-wide scans with one block of 80 |
| F7 | staging header shows n and done after the row, not "as read in the quiet test"; fault counts lag one pass | spec wording | STAGE1 section 4 step 3 and the layout header say so |
| F8 | reader module carries no fingerprint; reader-only constants not in it | nit | `bpftime_rec_reader_layout_fp`, checked by the text test and every GPU run; SH_N1, SH_DONE1, STG_HDR_OFF, stall words added |
| F9 | the late commit had no dependency on the stalled writer's kernel | nit | the test synchronizes every writer lane before it |

Not settled by the reviewer: whether a full-mask `vote.sync` in a partial warp is defined
(moot now: the mask covers the existing lanes).
