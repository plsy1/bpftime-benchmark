# c3: exhaustive exploration of the control-word state machine

This directory holds the check that `designs/SYNTHESIS.md` calls C3 (section 13, lines 1498-1508),
written and run for the adversarial review of 2026-11-30: an explicit-state model checker of the
state machine of sections 2.3, 2.4, 3.2, 4.2, 4.3, 4.4 and 4.5. It runs on the CPU only. Nothing
here builds bpftime, touches the GPU or changes a git ref.

The findings of the review are not in this file; they were returned to the review workflow. This
file says what the model is, how to run it and how to read its output.

## Files

| file | what it is |
|---|---|
| `recmc.py` | the model: state layout, the writer / reader / CPU steps, the ghost state, the invariants |
| `recmc_runs.py` | breadth-first search, traces, the liveness continuation, scripted scenarios, the named runs |
| `xcheck.py` | differential check against the earlier model (below) on matched bounds: twelve cases, among them four in which a LAP value repeats (`recmc.py` keeps `rs.lap` modulo 2^LAP_BITS, the earlier model at full width) |
| `recmc-output.txt` | output of `recmc_runs.py all` |
| `xcheck-output.txt` | output of `xcheck.py` |
| `c3model.py`, `run_c3.py`, `__pycache__/` | an earlier, unfinished model that was already in this directory when this review started (no README, no output). Not edited. Used only as a second implementation to compare with |
| `inherited-cheap-runs.txt`, `inherited-cheap-runs.time` | output of a few named runs of `run_c3.py`, unmodified, made at the start of this review (its `expect` lists were stale in three runs; the traces are what matters) |
| `inherited-lap-runs.txt` | output of `run_c3.py P1-lap-repeat-switch P2-lap-repeat-reopen`, unmodified. Both runs stop at that model's own cap of 5 million states before a LAP value repeats, so they are NOT a cross-check of the LAP-repeat runs; the cross-check that counts is the last four cases of `xcheck-output.txt` |

`recmc.py` was written from the text of SYNTHESIS.md. It is not blind to the earlier model: that
file was read first, and the driver has the same shape (breadth-first search with parent pointers,
a deterministic continuation for liveness). The state machine, the row selection, the readings and
the ghost state were written independently; `xcheck.py` shows that the two agree.

## How to run

```
cd /home/jetson/src/bpftime-gpu-work/proto/recdesign/c3
ps -eo pid,pcpu,args | grep -E 'llama|bench'        # nothing may be measuring: the search takes one core
python3 -I -B recmc_runs.py list                    # the named runs
python3 -I -B recmc_runs.py scenarios M1-closure-111
python3 -I -B recmc_runs.py all  > recmc-output.txt # about 14 minutes here; the peak resident set is printed per run
python3 -I -B xcheck.py          > xcheck-output.txt # 4 minutes
python3 -I -B run_c3.py P1-lap-repeat-switch P2-lap-repeat-reopen > inherited-lap-runs.txt   # the earlier model, unmodified
```

`-I` is the isolated mode the brief asks for; `-B` keeps Python from rewriting `__pycache__`
(the earlier model's files are left as they were). Python 3.12, standard library only.
Every run stops by itself; a run that reaches its state cap says `STATE CAP HIT: NOT EXHAUSTIVE`
and is reported as such in the summary.

## What is modelled

Atomics are sequentially consistent: each step below is one atomic transition and the search
visits every interleaving of the steps.

- **Writers** (3.2): `W1` hint load, `F1` / `F2` counter add, `W2` add on the reservation word,
  `W3` one step per payload word, `W4` commit. The hint has three modes: `sc` (W1 reads the
  current word), `stale` (W1 may also say "go" on a full or closed word: a relaxed load has no
  freshness; every attempt then behaves like a new thread on a fresh stream, the case 5.5 says
  it gives no bound for), `stale1` (as `stale`, but not for a writer whose own add already wrote
  COUNT >= CAP or met a closed word since the reader last opened a buffer: the first statement of
  5.5). A writer may stop for ever between any two steps,
  because every prefix of every interleaving is a state of the search; for the liveness check
  writer 0 is the one that stays stopped.
- **Reader**, per pass: `LAUNCH` (the CPU's choices of 4.2 P1-P4: grant or not, `late_ok`,
  `final`, scan kernel launched or not; then the switch thread's steps 1 and 2 and the peek of
  step 3), `ACT` (the exchange or the CLAMP compare-and-swap of the selected row, a separate
  atomic step after the peek), then per slot below `n[job_buf]` the scan steps `LOAD`, `COPY`
  (per payload word), `CAS` (the take), `ADD` (`done`), interleaved with each other and with the
  writers; then `CONSUME` (4.2 P5 / P6), which may be delayed for any time (a pass left in
  flight); no pass starts before it.
- **Exit** (6.4): closing passes with `final`, then a counting pass.
- The row of 4.3 is selected as the table is printed: rows in table order, each with its own
  condition, first match. A state in which no row matches raises an error (none was reached).

Narrowed parameters: `NSH` = 1, two buffers, `CAP` = 2, three writers with 1-2 attempts each
(more in the wrap runs), the reservation word as `COUNT | LAP | CLOSED | BUF` with COUNT on top so
that a carry out of COUNT leaves the word (2.3), COUNT 3 bits (2 in two runs), LAP 2 bits (1 or 0
in three runs), BUF one bit, one or two payload words.

**Any number of passes.** The state carries no pass number, epoch or full-width lap. `job_pass`
and `scan_pass` are reduced to "the scan of the last job ran" (their only use, 4.3 step 1),
`rs.lap[b]` is kept modulo 2^LAP_BITS (the only bits the text uses), `hold` saturates at 2 (only
`< 2` and `>= 2` are tested). The reachable set is therefore finite and a run with
`max_pass=None` explores every interleaving with **every** number of passes for the given
attempts ("closure" in the output). Runs with `max_pass=k` are bounded as in the task text.

Ghost state (never read by the protocol): which attempt reserved each slot in the buffer's
current lap, whether it was taken, whether a commit word or a slot holder belongs to an earlier lap
of its buffer, which taken records sit unconsumed in staging, which attempts were delivered, how
many attempts performed their counting operation. Dead values are normalized (a taken payload, a
consumed staging slot); a read of a dead value is itself a violation (`dead_read`,
`stale_tag_read`), so nothing can hide behind the normalization.

## Invariants (violation kinds)

Numbers are those of the review task. Each kind's rule and line are printed with its
counterexample; the list is `KINDS` in `recmc.py`.

| task invariant | kinds |
|---|---|
| (1) one writer per (buffer, lap, slot) | `dup_slot`, `stale_store` |
| (2) taken at most once per lap; a taken record is what its writer stored | `double_take`, `torn_record`, `foreign_record`, `other_lap_commit`, `dead_read`, `TAKE_FAULT`, `CHAIN_FAULT`, `duplicate_delivery`, `bad_record_delivered`, `done_gt_n` |
| (3) a buffer is offered only when every slot of its last lap was taken | `early_offer`, `dirty_offer`, `stale_store`, `take_not_retired` |
| (4) every attempt in exactly one count; the identities | `D1`, `D2`, `D3` (device words, every state), `ID3` (line 761, at every consume), `ID1_complete` (line 759 at a complete pass with no attempt counted since its launch), `ID1_exit`, `ATT_overstated` |
| (5) nothing lost between take and consume | `staging_overwritten`, `staging_unread`, `stale_tag_read`, `taken_record_lost`, `in_flight_bound` |
| (6) liveness with one writer stopped for ever | `LIVENESS` (the continuation in `recmc_runs.Live`): at every pass boundary at which all writers but writer 0 have finished, passes with credit must deliver every committed record and reopen the word within 12 passes; then one fresh attempt before each of 24 passes gives the steady cycle, printed as `attempt result/row` |
| (7) COUNT wrap, LAP repeat | `count_wrap` and everything above in the W and P runs |
| also | `A9_cover` (a pass that is complete by P6 left a record that was committed before its launch), `co_take` (a counters-only pass took a record), `D5` |

`past=(...)` in a run's settings lists kinds that are counted and explored past instead of
cutting the search at the violating transition; their transition counts are printed.

## Readings

Where the text does not decide, a switch selects the reading. The default of every switch is the
text as printed.

| switch | printed text (default) | other value |
|---|---|---|
| `o1` | row O1 (line 485) names no `lap[it]++`, `it` ACTIVE | `as_s`: as row S (line 480) |
| `open_gauge` | OPEN is the switch thread's peek (line 778; the header carries "a peek", line 199) | `post`: the COUNT the row's action left in the open word |
| `r_kind` | row R for "the last FIRST job" (line 479) | `any`: any job kind (step 1, line 467) |
| `r_refresh` | row R "the same job again" refreshes `job_pass` (True) | False: the job words are left untouched |
| `o2_late` | row O2's job has no "if late_ok" (line 486) | True: it has |
| `hold_reset` | `hold` is reset in row S only (line 480) | `B2`, `O1`: also there |
| `co_scan` | a counters-only pass (line 425) enqueues both kernels (line 430) | False: the switch kernel only |

Further decisions that had to be taken, all in `recmc.py`:
- the zeroed block (2.2) must decode as "both buffers FREE, buffer 0 open": FREE is the value 0.
  No row tests the state of the open buffer, so ACTIVE is never read;
- A, "the open buffer", is taken from the BUF bit of the peeked word; `rs.open` (2.4) is written
  by no row of the table;
- a row that names no job publishes job NONE (4.3 step 4);
- the 64 counter threads' sums are taken at the instant of the peek;
- row O2's "alternating" is "the buffer other than the last job's";
- a closed word keeps no BUF / LAP bits;
- "sealed in this pass" in P6 means rows S, B2, X;
- at exit the counting pass is a `final` pass like the closing ones; the tags of its job are
  consumed; LOST_PENDING_AT_EXIT is PENDING after it, and PENDING is not counted a second time;
- epochs are not in the state: the order of FIRST frames (7.4) is not checked by `recmc.py` (the
  earlier model has a `frame_order` check; it reported nothing in the matched runs).

## Runs

`python3 -I -B recmc_runs.py list` prints one line per run. Groups:

- `scenarios`: scripted traces (a hand trace; row O1 as printed against repaired; the close / scan
  / reopen cycle of 4.5 for each `hold_reset`; two lanes that never commit; the inputs of the
  6.2 self-check; a COUNT wrap with CLAMP running between the adds).
- `T*`: the text as printed, then one reading repaired at a time (C3's own rule: "any other
  [counterexample] is fixed and the exploration rerun").
- `M*`: all readings repaired; invariants (1)-(6); closure over any number of passes. In the
  liveness check the writer that stays stopped is writer 0; `M11` gives it two attempts, so that
  it may stop in a later lap.
- `W*`: COUNT (fresh hints, unrestricted stale hints, stale hints limited by 5.5's first
  statement; 3 and 2 bits; with and without the reader).
- `P*`: LAP (repeat through SWITCH and through REOPEN, 0 bits, and the controls without the
  quiet test).
- `C*`: controls that must fail (they do), and two mutations that a sequentially consistent
  search cannot tell from the design.

## Reading the output

Each run prints its settings, the number of states and transitions, the depth, whether the search
was exhaustive, the largest COUNT any add produced, a coverage list (how many transitions executed
each branch, including each row of 4.3; rows that never fired are named), the liveness result
where it ran, and for every violation kind the shortest trace with the rule it violates and the
state before the violating step. `RESULT` compares the kinds found with the kinds listed for the
run in `recmc_runs.py`; the lists were written after the first results and serve as a regression
check, not as a prediction. The file ends with a summary table.

## What this search cannot show

- Sequential consistency: the two composed links of 5.3 (check C1), visibility of a late commit,
  and everything else the PTX memory model allows beyond interleaving are outside it. The runs
  `C5-plain-store-take`, `C6-no-lap-compare` and `P3-no-lap-bits` show which parts of the design
  it cannot distinguish from their absence.
- `NSH` = 1: the grant mask is one bit. Round-robin grants over 8 shards, one credit shared by
  several shards and one scan kernel serving all shards are not modelled.
- Credit is a nondeterministic bit per pass, an over-approximation of 4.2 P1 (only the consumer
  frees room). Queue bytes, frames, PAD and LATE_RESERVE are not modelled.
- `T`, the scan's thread count, is one thread per slot; a strided scan with fewer threads is a
  subset of these interleavings.
- Bounds: three writers. The largest exhaustive runs are `M8-closure-122` (writers (1,2,2), any
  number of passes: 18,913,435 states, 96-bit digests, no traces) and `M4-closure-121`
  (2,058,277 states, exact). Writers (2,2,2) were not run: the state count grows about ninefold
  per added attempt.
