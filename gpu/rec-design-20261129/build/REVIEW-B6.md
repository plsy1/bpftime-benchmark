# Independent review of B4-B6 (2026-12-03)

One reviewer (a fresh agent given the code, STAGE1.md, SPEC, PLAN.md and the repository's
host-safety invariants, not the implementer's conclusions), read-only,
`git diff 51bb82858 dbd4ed154` in bpftime-proto-70f7: the map object and CPU side (B4), the
agent's blocks and delivery (B5), the routing pass and the trampoline (B6).

**Verdict:** two bugs, two spec deviations, nits and test gaps; no loss, duplication or
tearing in the protocol's use, no wrong count in a single-owner run.

Checked and sound (reviewer's words, condensed): the queue's orders (entries before the
release of prod_pos, the consumer's acquire and its release of cons_pos after each callback,
a stale cons_pos only makes the room check stricter); status words with relaxed stores then a
release increment of DELIVERIES; the futex wait (sequence, registration, seq_cst fence,
re-check) against the producer's publish, fence and load; claims and their orders, epoch
seeding; the area's alignment in every process; the agent's accounting (differences of the
device's cumulative counts, reserve, the room rule, exit_keep, LOST and exit drops, ATTEMPTS
summed over owners, UNACCOUNTED_MAX); lock order; the exit handler's bounds; fork children;
map lifetime; the routing pass (only helper-25 blocks with a constant fd of a 1534 map change,
argument order, return register, immediates, refusal order and throw rule, the frame checks
with negative offsets); the trampoline's sm_61 add, shard and return.

| # | finding | kind | applied |
|---|---|---|---|
| 1 | a counters-only process's failed reader wrote the owner's READER_STATE and DELIVERIES; its passes, and a refused claimant, bumped DELIVERIES | bug | a counters-only failure stays in its process; only the owner publishes DELIVERIES |
| 2 | after a failure found in the consume step, the drain loop and the exit passes still launched passes (STAGE1 4: no further pass) | spec deviation | launch() refuses a failed map; the loop and the exit passes check after every consume |
| 3 | one old synchronize kept 5 ms passes for good while the shard was held (no pass can be complete), and any open COUNT kept the 20 ms cadence | spec deviation (cost) | a synchronize triggers only until a pass was launched after it; the record timer needs records waiting or moved and room for a seal; "changed" is a change of the COUNT left, not a non-zero one |
| 4 | a later map registered under another context than the delivery's had its reader launched in the wrong context (fails) | bug (edge) | refused before its claim: what can refuse a map (context, reader module, staging pointers, probed with 4 KiB) is settled before the claim |
| 5 | two consumer threads of one process could hand the same entries over twice | risk | the process's threads walk one at a time (a mutex); documented: a callback must not poll |
| 6 | refused-after-claim kept has_buffers (a spurious warning) and overwrote a previous owner's EXIT_DELIVERY; no try/catch in the delivery thread; `new reg` outside the try | nits | refusals before the claim; has_buffers cleared on refusal; the thread catches everything; the allocation inside the try |
| 7 | staging read after a successful query without an acquire fence | hardening | an acquire fence at the start of the consume step |
| 8 | a call block without its return load stays for the trampoline (UNROUTED) | not settled | left as it is (1533 needs the same load); to watch in B7 |

Test gaps named and filled: counters-only ALIGN and UNROUTED words (the second process now
counts all four rows); failure paths (a reader failing in its consume step: READER_STATE, no
further launch; a counters-only process failing: the owner's words untouched); HELD_PASSES 0
with a pending buffer; the room rule's boundaries (a CPU test of `grants`); the idle cadence
(at most 15 passes in a second, measured 4-6); DELIVERIES only the owner's passes; one process
owning two maps; a map registered under another context; two consumer threads of one process.
