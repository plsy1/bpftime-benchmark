# c3s1: check C3 of STAGE1.md (2026-12-02), the six-row table in an explicit-state model

`s1mc.py` is an explicit-state model checker of the reduced stage one (STAGE1.md sections 3-8),
written from STAGE1.md and the SPEC passages it keeps unchanged, independently of `../c3/` (which
models SYNTHESIS.md's nine-row table). `s1_runs.py` holds the runs; `s1-output.txt` their output.
CPU only.

```
cd /home/jetson/src/bpftime-gpu-work/proto/recdesign/c3s1
bash -c 'ulimit -v 6000000; timeout 5400 python3 -I -B s1_runs.py' > s1-output.txt 2>&1
python3 -I -B s1_runs.py base-111 ctl-noquiet          # single runs by name
```

## What is modelled

Every step is one sequentially consistent atomic transition; the search visits every
interleaving, and every prefix is a reachable state (a writer may stop for ever anywhere).

- **Writer** (SPEC 3.2 with one shard): W1 hint load; F1 / F2 counter adds; W2 the add on the
  reservation word (closed, overshoot, or a slot); W3 one step per payload word; W4 the commit
  word. `hint='stale'` lets W1 say "go" on a full or closed word.
- **Reader** (STAGE1 section 4): LAUNCH (grant only by the room rule `QE - used - reserve >= CAP`;
  `late_ok` 0 or 1 whenever a buffer is pending, a superset of "pending and due"; `final` at exit;
  the scan kernel only with grant, `late_ok` or `final`), the quiet test and the peek; ACT (the
  row's exchange or CLAMP compare-and-swap, a separate step after the peek); SCAN (per slot LOAD,
  COPY per word, CAS, ADD, all interleaved); CONSUME (the agent copies taken records into the
  queue; it may wait for any time and no pass starts before it).
- **Rows** X, S, E, H, B, C exactly as STAGE1's table, with their bookkeeping.
- **Queue**: `QE` entries (default 2 `CAP`), a live consumer that may take one entry at any time,
  or an absent one.
- **Exit**: closing passes with `final` (row X, then row C), until a pass takes nothing or
  `exit_max` passes; then the counting pass as one atomic step; writers may go on afterwards.
- **Reader failure**: a scan launch may fail; no further pass.
- Not modelled: epochs and the order key, the status words' publication, claims and processes,
  timers (their choices are nondeterministic), the queue entry's encoding, memory-model behaviour
  beyond interleaving (STAGE1 rests that on SPEC 5).

## Invariants (violation kinds)

- `dup_slot` one writer per (buffer, lap, slot); `stale_store` a writer stores into a slot that was
  offered again; `early_offer` / `dirty_offer` a buffer is offered only when every slot reserved
  in its last lap was taken and its commit words are 0.
- `double_take`, `torn_record`, `dead_read`, `TAKE_FAULT`, `CHAIN_FAULT`, `take_not_retired`,
  `done_gt_n`, `duplicate_delivery`: a record is taken once, whole, from a sealed buffer, and
  delivered once.
- `D1` (every state): attempts that did their counting operation = word COUNT + reserved + over +
  closed_cur + FULL + CLOSED counters. `ID3` (no pass in flight): reserved = enqueued + pending +
  exit drops. `ID1_exit`, `ID3_exit`: both close exactly at the exit's counting pass.
- `DROP_NO_ROOM` outside exit a taken record always finds a queue entry; `queue_overflow`.
- `closed_mirror`, `open_mirror`: the reader state mirrors the word's low bits.
- `taken_record_lost`: a pass started before the previous one was consumed.
- Liveness (runs with a live consumer): every state whose writers have all finished can reach a
  drained state (no pending record, nothing reserved in the open buffer), or the reader ended or
  failed.

## Controls (each must fail)

`ctl-noquiet` (a buffer freed without `done == n`), `ctl-s-closed` (row S sets `closed`, the
review's finding M1), `ctl-plain-clamp` (CLAMP without compare), `ctl-plain-seal` (the seal as a
read, then a later write), `ctl-no-room` (grant whatever the room), `ctl-no-inflight` (a pass before
the previous one was consumed).
