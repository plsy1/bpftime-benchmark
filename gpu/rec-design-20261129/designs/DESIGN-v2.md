# Bounded record rings for GPU probes: synthesized design, revision 2 (2026-11-30)

[v2b] This file is `SYNTHESIS.md` after the two revisions that follow the adversarial review
(seven lenses, 78 findings, `W/proto/recdesign/refute-findings.md`; the seventh lens left a state
model in `W/proto/recdesign/c3/`). The first revision repaired the protocol and the accounting
(sections 1-7 and what they touch in 8, 12, 13, 14). The second repaired the figures and the
cost table (3.5, 4.7, 8), the consumer side (7), the fit with the code (6.5, 10), the first
checks (13), stage one (11) and the list of the user's decisions (14). A paragraph, table row or
code block that the first revision changed or added starts with `[v2]`; one that the second
changed or added starts with `[v2b]`, also where the first had marked it before, and where the
second changed one sentence of a longer `[v2]` passage the mark stands at that sentence. In a
`[v2]` passage "this revision" is the first, and "I" is its author.
`LEDGER-v2.md`, beside this file, has one entry per finding: verdict, the reviser's own check,
and where the answer is. Nothing was built, nothing was run on the GPU, no git ref was touched.
The only programs run were, on the CPU, the state model and the room arithmetic of
`c3/v2_runs.py` (first revision) and the figure arithmetic of `c3/v2_figures.py` (second).

[v3] A third pass, the verification round: three verifiers checked the second revision
(`W/proto/recdesign/verify-findings.md`: 6 findings still open, 33 regressions). A paragraph,
row or code block this round changed or added starts with `[v3]`, or carries it at the changed
sentence. `LEDGER-v2.md` has a section "Verification round" with one entry per item. The
programs run, on the CPU only: `c3/v3_runs.py` (the state model of C3 with more closing passes
at exit, and the room arithmetic again; output `c3/v3-output.txt`) and `c3/v3_figures.py`
(arithmetic; `c3/v3-figures.txt`, labels FIG-13 to FIG-19). No file that was in `c3/` before
was changed; FIG-1 to FIG-12 are still those of `c3/v2-figures.txt`.

## What changed against the synthesis

[v3] The short list; `LEDGER-v2.md` has every finding and every item of the verification round.
(1) = first revision, (2) = second, (3) = verification round. Repairs that change behaviour:
- Switch table (4.3): row O1 offers its buffer as row S does; row R stands before row X, clamps
  and harvests; `hold` is cleared at a close; only a FIRST job can be owed. (1)
- Reservation word: COUNT 58 bits, LAP 4, BUF 1; the seal is `exch.b64`. (1)
- Queue: seven room rules with DROP_NO_ROOM as the counted fallback (1); a START frame waits and
  is never skipped, and rule 6 holds from an owner's first grant on (3).
- Accounting: OPEN is what the row left in the word; a cumulative `taken`; SEQ; a generation in
  every frame (1). The hint part of DROP_FULL takes its row's reason (row B1 without a grant:
  CONSUMER); LOST_WITH_OWNER is min(OPEN, `NSH` x CAP) + PENDING (3).
- Death and claims: the STATE lookup probes the claim; DIED needs "lock free and holder not
  alive" (1, 2). STATE and GENERATION share one word; the fold is idempotent (two banks per
  slot); the claim is checked in PS1 and before the first frame copy, and a lost claim is a
  declared class with LOST_WITH_CLAIM; the map-level words have writers (3).
- Exit (6.4): closing passes end after a round of rescans without a take, 0.2 s of the deadline
  kept for the counting passes; the second counting pass is a switch kernel alone that sets
  only EXIT_QUIET; exit records are charged to their own room, older records first (3).
- Cadence: while no scan kernel can run, triggers only read `cons_pos` (one switch kernel per
  20 ms); the in-call loop ends after at most four passes; a failed staging copy is enqueued
  again by PS0 before its query; a staging header of another pass is READER_STATE 4 (3).
- Stuck slot from two context-synchronize marks; rescans back off; unaligned or empty records
  are counted refusals (1); only a `%SP`-based frame slot is routed (3).
- Record timer with a 20 ms hold-off; the 1534 case inside the trampoline's non-1527 branch;
  8-byte status words; one attach listener for unpatched fatbins (2), once per fatbin (3);
  FRAME_GAPS; the batch poll in stage one; the byte cap counts staging twice (2).
Claims withdrawn:
- "Nothing is dropped on the CPU side"; "a normal exit is exact" (as of the counting pass);
  "one class without a count" (three (1), four (3)); the lap bits as a net for the payload.
- `dropped_after` as each lap's refusals (it is the overshoot only, `overshoot_after`). (2)
- Cost ranges 5-10 and 0.7-1.8 ns per kept record (now 3.5-6.2 and 1.1-1.6); "32 times" as a
  rule (2); 5.7 as "the smallest measured ratio" (4.4 at the large shape) (3).
- Tokens/s as the expected speed (all writer only; A3 7-10% below the probe alone); `E` / 2 ms
  without its two conditions; 19M/s as a capacity; A4 with `QB` = 3; 13,005; 720,896 (2).
- CONSUMED low "until the next consumer" (for good); PRODUCERS_REFUSED "on every path" without
  its precondition; C5's band as "8-12%" (it reaches 12.5-14.3% at its measured edge);
  decision 17's "2.0 to 4.0 times" (1.0-2.0 and 3.5-4.0); PASS_WORK_NS for pinned staging
  only (3).
Decisions: 16 added by (1); 17-22 by (2); 23 the direct run and 24 a successor's waiting period
by (3); 2, 4-7, 9-13, 15 restated by (1, 2), 12, 13, 17, 22 by (3). Checks: C3 run on the
repaired rules, its exit runs repeated with up to 7 or 8 further closing passes (3); C4-C8 with
an outcome for every result (2), the gaps in C4 (b2), (g), (h), C5's drop path and C8 (e) and
C9's rules closed (3); C9 new (2).

[v2b] One recommended design, synthesized from six designs (`switched-buffers.md`, `chunk-pool.md`,
`single-ring.md`, `host-payload.md`, `lane-slot-owned.md`, `consumer-first.md`, all read completely
by the author of SYNTHESIS.md; for the two revisions they were consulted only where a finding
pointed into them) and four judgements (correctness, cost, buildability, reader side). Design
only. SYNTHESIS.md was the only file its author wrote; the revisions wrote `DESIGN-v2.md`,
`LEDGER-v2.md`, `c3/v2_runs.py` with `c3/v2-output.txt`, and `c3/v2_figures.py` with
`c3/v2-figures.txt`.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`P` = `/home/jetson/src/bpftime-proto-70f7` (tip 004216068), `F` = `W/proto/recdesign/facts`.
`MM` = `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp`,
`RT` = `P/attach/nv_attach_impl/nv_thread_local_routing.cpp`,
`TR` = `P/attach/nv_attach_impl/trampoline/default_trampoline.cu`,
`MH` = `P/runtime/src/handler/map_handler.cpp`.
Quote numbers (P1-P91, G1-G18, D1-D9, X1-X2) are those of `F/basis.md` section 1.

[v2] `T` = `W/step0b/c5-guarantees/docs/text` (the saved document copies `F/basis.md` quotes
from). Two clauses this revision needs are not in the quote bank; they are quoted here from `T`
and I opened both lines, and the same sentences in the 13.2.2 copy
(`W/step0b/c5-guarantees/docs/v13.2.2/text/ptx-isa.txt` L7159 and L5451):
- [v2] P92 [ptx-isa L7499] "Start of a CUDA graph synchronizes with start of all source nodes in the
  graph. Completion of all sink nodes in a CUDA graph synchronizes with completion of the graph.
  Completion of a graph node synchronizes with start of all nodes with a direct dependency."
- [v2] P93 [ptx-isa L5672] "The address must be naturally aligned to a multiple of the access size. If
  an address is not properly aligned, the resulting behavior is undefined."

Tags. [computed] = my arithmetic on cited figures, formula given. [estimate] = a figure nobody
measured. [inferred] = a derivation from quoted text. [reading] = the text supports the step but
does not say it. [verified] = I opened the cited line for this document. A figure taken from a
design or a judgement whose source I did not open is listed in section 12.4.

[v2] In paragraphs marked `[v2]`, [verified] means opened for this revision (12.4 lists the
lines). Two families of checks share names: "C4" or "C5" followed by a variant in backticks
(`nosys`, `ar32`), "C5 claim n" and "the C5 table" are step 0b's checks
(`R/step0b-checks-20261116`); C1-C9 otherwise are this document's first checks (section 13).

[v2b] In paragraphs marked `[v2b]`, [verified] means opened for the second revision, and
[computed] with "FIG-n" means a labelled block of `c3/v2-figures.txt`, which
`c3/v2_figures.py` prints from the cited inputs. Section 13 has one more check, C9. 12.4 says
what each reviser opened and what was taken from a reviewer.

Words used here, each defined once:
- **stream map**: the new declared map type (1534).
- **producer**: one application process with an agent. It owns one device block, one staging
  buffer and one queue.
- **shard**: one reservation word with two buffers in the device block.
- **lap**: one use of a buffer, from the reader operation that offers it to writers until the
  reader operation that takes it away again.
- **seal**: the reader's atomic operation on the reservation word that ends a lap.
- **take**: the reader's atomic operation on one slot's commit word that moves the slot's record
  out and counts it.
- **pass**: one run of the reader: a switch kernel, a scan kernel, then CPU work of the agent thread.
- **credit**: free bytes in the producer's queue, read by the agent before a pass.
- **attempt**: one helper-25 call.
- [v2] **pass step** PS0-PS6: the CPU steps of a pass (4.2). SYNTHESIS.md wrote P0-P6.
- [v2] **job**: what the switch thread asks the scan kernel of the same pass to do on one shard:
  FIRST (the first scan of a buffer just sealed) or RESCAN (another look at a sealed buffer that
  still has uncommitted slots). An **owed job** is a FIRST job whose scan kernel did not run.
- [v2] **counters-only pass**: a pass without a scan kernel; it takes no record.
- [v2] **closing pass**, **counting pass**: the passes of an exit delivery (6.4): closing passes
  close every shard and scan what is left; the counting pass after them collects the last counts.
  [v3] The **second counting pass** after that is a switch kernel alone: it takes nothing and
  only tells whether anything was counted since the counting pass (EXIT_QUIET).
- [v2] **fixed frame**: a LOSS or STATE frame (at most 256 B); **data frame**: DENSE or SPARSE.
- [v2] **room rules**: the seven rules of 4.2 PS1 that say what a pass may put into the queue.
- [v2] **pending slot**: reserved in a sealed lap and not yet taken. **Stuck slot**: a pending
  slot that is still uncommitted after an application context synchronize that began after its
  buffer's sealing pass was consumed (4.5).
- [v2] **quiet pass**: a consumed pass during which no attempt was counted on the device.
- [v2] **due**: a pending buffer is due when it is to be rescanned in this pass (4.5); the **late
  set** is the shards with a due buffer or an owed job, and a shard's **late bit** (`late_ok` in
  4.3) says that its rescan or owed job may run in this pass (4.2 room rule 2).
- [v2b] **`final`**: the pass parameter that marks a pass of the exit delivery (6.4); it forces
  the grants and sets every late bit. [v3] One exception: the second counting pass has `final`,
  an empty late mask and no scan kernel.
- [v2b] **late slot**: a slot that its buffer's first scan found reserved and not committed.
- [v2b] **writer only**: said of a tokens/s figure that contains the probe's zero point and the
  writer's cost and nothing of the delivery passes. **Pass term**: what the delivery passes cost
  the application (section 8); nobody has measured it.
- [v2b] **achieved period**: the median time between two consecutive completed passes (C4).
- [v2b] **resolution** of a timed cell: the smallest difference the two-pass method of
  `R/rec-current-20261128` showed it can tell on that cell (table in section 13).

What is whose. The base protocol is `switched-buffers` (the one design in which the correctness
judge found no interleaving that loses, tears, duplicates or miscounts). The reader's contract is
`consumer-first` (the reader-side and buildability judges' first choice). Three parts are **this
synthesis's own combination and were seen by no judge**: lap bits inside the reservation word
(2.3), the take by compare-and-swap with a per-buffer count of takes (4.4), and "quiet" defined as
that count equal to the sealed count (4.5). They are marked where they appear and are in both
protocol checks (C3, C6).

---

## 1 Summary

- **Writer** (helper 25, routed, per lane, no warp collective, no loop, no wait): one strong load
  of the shard's reservation word as a hint; one `atom.acq_rel.gpu.global.add.u64` on it, which
  returns the open buffer, its lap bits and the slot index in one read-modify-write; plain 8-byte
  stores of the record; one `st.release.gpu` of the slot's commit word. A full or closed word seen
  by the hint costs one `red` on a counter sharded by (SM, lane) and nothing else.
- [v2] **Reservation word**: `count` in bits 63-6, `lap` in bits 5-2, `closed` in bit 1, buffer
  index in bit 0. A carry out of `count` leaves the word, so no overflow can change which buffer
  is selected.
- [v2] **Reader** (two kernels on the agent's existing delivery stream): the switch kernel seals a
  shard with one exchange on the reservation word (`atom.acq_rel.gpu.global.exch.b64`; the old
  `count` is the lap's exact attempt count) and offers the other buffer in the same step; the
  scan kernel acquires every commit word below the sealed count, copies committed records to
  staging and takes each with a compare-and-swap. A reserved, uncommitted slot is skipped and
  looked at again in later passes; the reader never waits. A buffer is offered to writers again
  only when every slot reserved in its last lap was taken. The switch table of 4.3 is complete
  in this revision (every row's bookkeeping, the row order, which row may issue which job).
- [v2] **Hand-over**: scan kernel -> staging -> agent thread after a successful query of its own
  stream -> a single-producer, single-consumer queue in the shared segment -> the tool. The tool
  never reads memory the GPU writes. What a pass may put into the queue is fixed by seven room
  rules (4.2): a shard is sealed only if the queue has room for a whole buffer in its worst
  framing, room stays reserved for every record still on the device in a sealed buffer, a frame
  is split at the queue end, and at most one unread LOSS frame of a producer lies at the end of
  the queue. From these it follows [inferred; arithmetic enumerated, C3] that a live process
  never takes a record it cannot enqueue [v3: while it holds its producer claim; a pass that
  finds the claim gone publishes nothing, and what it took is the fourth class below]; a
  must-be-zero status word, DROP_NO_ROOM, counts it if it ever happens. The one counted drop
  on the CPU side is at exit, where the delivery is forced (DROP_EXIT_QUEUE_FULL) [v3: besides
  LOST_WITH_CLAIM, the records of a process whose claim was taken]. A slow or absent consumer becomes counted drops at the writer, at the
  dropped-attempt price, for as long as it stays away.
- [v2] **Accounting**: every attempt performs exactly one atomic count (the reservation word, or
  one counter). The terms are cumulative counts and a few gauges and flags (7.2 says which),
  readable with plain `bpf_map_lookup_elem` on the map and repeated in band. The ATTEMPTS
  identity is exact after every consumed pass during which no attempt was counted. [v3] Four
  classes have no count and are declared (6.4): a killed process; a pass that fails or never
  completes in a live process; the attempts of application kernels that run after the counting
  pass of a normal exit; and a live process whose producer claim another process took (a
  liveness test that found the live holder dead), from the pass that finds the claim gone. The
  first two are visible to a plain status lookup (STATE, whose lookup probes the owner's claim,
  and READER_STATE); the third shows only as EXIT_QUIET = 0; the fourth as CLAIMS_LOST, with
  the records it held in LOST_WITH_CLAIM; a killed process without a producer slot is seen only
  after the fact (2.5). Each is bounded for stored records, unbounded for drops, with no time
  window claimed.
  [v2b] In band, loss is placed per pass interval and per producer by LOSS frames; the one
  per-lap figure, `overshoot_after`, is the overshoot part only (2.4, 6.3). A fatbin that was
  left unprobed makes no attempt and shows as PRODUCERS_REFUSED or FATBINS_UNPATCHED (6.5).
- **Memory** for A1 (16-B records, one shard, one producer): 3.78 MiB in all at the default
  (two launches per buffer, one missed pass tolerated); 1.91 MiB if a pass completes in every gap
  between two launches, which also needs the server floor lowered from 32,768 to 16,384 entries
  [computed, 2.6].
  Today's map for that run is 204.0 MiB, and kernelretsnoop's declaration at the same grid would
  be 8,268 MiB ([verified] `R/rec-current-20261128/README.md:194, 217`).
- [v2b] **Expected cost of the writer** [estimate, 3.5: each figure is a sum of parts that were
  measured separately; nothing was measured in this combination], for the default configuration
  (one shard): kept record 3.5-6.2 ns for one record per warp leader and 1.1-1.6 ns per record
  when every thread writes (today 87.7-92.0 and 54 ns, [verified]
  `R/rec-current-20261128/README.md:161, 112`); dropped attempt 0.060-0.068 ns when every thread
  attempts (today 8.8-16.4 ns on rms_norm p32, [verified] same file `:134-135`) and at most
  2.2 ns for a warp leader's attempt (today's lane-0 drop was never measured). **What the
  delivery passes cost the application is a separate term that nobody has measured**; section 8
  prints every tokens/s figure as "writer only" and, beside it, the figure at the limit C4
  accepts for the passes (2% on tg128, 1% on pp512).
- [v2b] **Not claimed**: zero drops on A1 without a completed pass per launch gap (C4, C7;
  decision 19); A3 at the probe-alone speed (writer only 7-10% below it [estimate], 9-11% with
  the pass term at C4's limit); any tokens/s figure as a prediction of the whole (the pass term
  is unmeasured; C9 is the first measurement of writer, reader and application together); the
  consumer's capacity under load (the 19M records/s of today's run is what the slowed
  application produced, a lower bound); any drain inside a launch; any latency bound; a count
  after a kill, after a failed reader, [v3: after a lost producer claim,] or of attempts made
  after the exit's counting pass; a
  run-time check of the payload against the inferred reuse chain (the lap bits check the commit
  word only, 5.4); loss shown to an unmodified loader through the old poll symbol other than as
  a log line (7.3); records through a standard libbpf consumer in stage one.
- [v2b] **Stage one** is in 11.1, stated without conditions (the batch poll is part of it; C8
  sizes it and no longer decides whether it ships); what was rejected and how every break found
  by the judges was answered is in the section "Rejected, and why" (R.1, R.2) after section 12;
  the user's decisions are 1-24 in section 14 [v3: 23 and 24 added by the verification round].

---

## 2 Layout

### 2.1 Declaration and derived geometry

```c
struct { __uint(type, 1534);                 /* GPU record stream */
         __uint(key_size, 4);                 /* status key, 7.2 */
         __type(value, struct my_record);     /* S = value_size: largest record, multiple of 8, 8..1024 */
         __uint(max_entries, 32768);          /* records per buffer, all shards together, per producer */
         /* optional: __uint(map_extra, ...)   NSH | NP << 8 | QB << 16 */
} events SEC(".maps");
bpf_perf_event_output(NULL, &events, 0, &rec, sizeof(rec));   /* unchanged call form, F/consumers.md 3.1 */
```

`map_extra` reaches the handler ([verified] `P/runtime/syscall-server/syscall_context.cpp:911`).
`map_flags` is not used for geometry: its low bits have uapi meanings (buildability judge).
Everything below is computed by the syscall server at map creation from the declaration and two
server-side settings, with no CUDA call and no hardware query (the rule 1530-1533 follow,
`F/delivery.md` c2).

| name | meaning | rule | default |
|---|---|---|---|
| `S` | payload bytes per slot | `value_size` | from the declaration |
| `SLOT` | slot bytes | `8 + S` (commit word + payload) | |
| `NSH` | shards per producer | 1 or 8, from `map_extra` | 1, provisional (9, axis 2; decided by C5) |
| `E` | effective entries | `max(max_entries, BPFTIME_GPU_REC_MIN_ENTRIES)`, below 2^24, limited by the byte cap below | floor 32,768 |
| `CAP` | slots per buffer per shard | `E` if `NSH` = 1; `ceil(E * 3 / 16)` if `NSH` = 8 (1.5 times the even spread, the per-launch maximum measured on p32, `F/shardload.md` C.1a) | |
| `QB` | queue size in worst-case buffers | `map_extra`, 2..16 | 2 (decision 11; rule in C8) |
| `Q` | queue bytes | `max(262,144, QB * NSH * CAP * SLOT + 8,192)` | |
| `NP` | producer slots | `map_extra`, 1..16 | 1 (decision 10) |

[v2b] Byte cap. `BPFTIME_GPU_REC_MAX_MB` (default 64) limits `2*NSH*CAP*SLOT` (device buffers)
+ `2*NSH*CAP*SLOT` (staging, counted twice) + `NP*Q` (queues). Staging is counted twice because
the device-staging variant of 4.6 holds it once in device memory and once in pinned memory, and
the server sizes the map before any application process, and so before the board fact that
selects the variant, exists; with pinned staging the map then uses one staging size less than
the cap allowed (the alternatives are in decision 2). A declaration whose own `max_entries` exceeds
the cap makes map creation fail
with `E2BIG`; nothing is halved silently. A declaration that fits but whose floor does not gets
the largest `E` that fits, and status word GEOMETRY reports it. Why a byte cap and not only an
entry floor: migrated declarations carry per-thread meanings (16, 256 and 4 entries in the
surveyed tools, `F/consumers.md` 3.1; 44 in gpu_ext's warp-leader setting, [verified]
`R/rec-current-20261128/README.md:50`) and kernelretsnoop declares a 1,024-B value for a 56-B
record; 32,768 slots of 1,032 B would be 161.28 MiB in all [computed, 2.6], and the cap gives
10,836 entries there [computed, FIG-9: the largest `E` with 6 x `E` x 1,032 + 8,192 <=
67,108,864 B]. (SYNTHESIS.md printed 13,005 from "64 MiB / (5 x 1,032 B)", which left out the
8,192 B of `Q` and is 5,128 B over its own cap; with five buffers the figure is 13,004, and
five buffers left the device-staging variant up to one staging size above the cap.)

`max_entries` therefore means: how many records one buffer holds between two seals, for the whole
device and one producer. Nothing in the geometry reads the launch grid.

[v2] The room rules of 4.2 take three things out of `Q` that the formula above holds in its
8,192 B: FINAL_RESERVE (1,024 B), one queue-end crossing (WRAP, at most 1,072 B at `S` = 1,024)
and three frame headers (144 B) per worst-case buffer. That is covered for `QB` x `NSH` up to 42
buffers [computed: (8,192 - 1,024 - 1,072) / 144 = 42.3]; above that (`NSH` = 8 with `QB` of 6
or more) the queue holds slightly fewer than `QB` worst-case buffers, which moves the point at
which shards are held and nothing else.

### 2.2 Device block (one `cuMemAlloc` per stream map and producer process)

Zeroed on a private stream that is synchronized before the address is published, as 1531 does
(`MM:1419-1437`, cited by four designs). All offsets are functions of (`S`, `NSH`, `CAP`) in one
shared header, `gpu_recstream_layout.h` (the `gpu_devhash_layout.h` rule, `F/delivery.md` c5).

[v2] That every control word starts from this fill is a [reading], not a documented step (5.3,
first use).

| part | offset | size | written by | read by | access form |
|---|---|---|---|---|---|
| header: version, geometry, `counters_only` flag; fault counts TAKE_FAULT, CHAIN_FAULT, TAG_MISMATCH | 0 | 128 B | CPU once before publication; scan kernel (`red`) | switch kernel | strong, `.gpu` |
| [v2] reservation words `W[s]` | 128 + 128 s | 8 B, one per 128-B line | writers (`atom.acq_rel.gpu.global.add.u64`), switch kernel (`atom.acq_rel.gpu.global.exch.b64`, `atom.relaxed.gpu.global.cas.b64`) | writers and switch kernel (`ld.relaxed.gpu.global.u64`) | every access strong, 64-bit, `.gpu`, one address |
| [v2] reader state `rs[s]` (2.4) | 128 + 128 NSH + 256 s | 256 B | switch kernel (`st.relaxed.gpu`); scan kernel (`red` on `done` and `taken`, one `st.relaxed.gpu` of `scan_pass`) | switch and scan kernels (`ld.relaxed.gpu`) | every access strong, 64-bit, `.gpu`: the forms are spelled in 2.4 and required for `done` (5.2) |
| counters `ctr[r][c]`, r < 8, c = (`%smid` & 7) << 5 \| `%laneid` | after `rs` | 8 x 256 x 8 = 16,384 B | writers (`red.relaxed.gpu.add`), trampoline (generic `atom.add`) | switch kernel (`ld.relaxed.gpu`) | strong, `.gpu` |
| buffers `BUF[s][b]`, b in {0, 1} | after the counters | `NSH * 2 * CAP * SLOT` | writers (payload plain, commit word `st.release.gpu`), scan kernel (take) | scan kernel (commit word `ld.acquire.gpu`, payload plain) | 4.4, 5.2 |

[v2] Counter rows r: 0 FULL (seen by the hint), 1 CLOSED (seen by the hint), 2 SIZE, 3 UNROUTED,
4 NORING, 5 ALIGN (3.1), 6-7 spare. The counter shard is (SM, lane) whatever `NSH` is (the 1531
form, `TR:265-277`).

A process that has no producer slot, or whose buffer allocation failed, gets a **counters-only
block**: header, one closed reservation word, `rs`, counters (16,896 B [computed: 128 + 384 +
16,384]). Its routed calls are only a count in row 4 (3.3). [v3] A process whose buffer
allocation fails after it took a producer slot's lock gives the lock back before it writes any
word of the slot (GENERATION, STATE and the fold of 6.4 are written only once the block
exists), so it is a process without a slot in every respect: map-level words, NORING_STARTED
and NORING_EXITED (2.5, 6.5).

### 2.3 The reservation word (64 bits) [the lap field is this synthesis's own]

[v2] The fields are narrowed in this revision: LAP from 12 bits to 4 and BUF from 3 bits to 1,
which gives COUNT 58 bits instead of 48.

```
bits 63-6   COUNT   reservations made on the word since the reader last wrote it (may pass CAP: overshoot)
bits 5-2    LAP     low 4 bits of the open buffer's lap number; written only by the reader
bit  1      CLOSED  1 = no buffer is open
bit  0      BUF     index of the open buffer (two buffers in stage one)
```

- All-zero (the allocation's state) means open, buffer 0, lap 0, nothing reserved.
- [v2] A writer adds `0x40`. The reader is the only writer of bits 5-0. A closed word is CLOSED
  with all other low bits 0.
- **Bit order** (from `host-payload`, required by the correctness judge): a carry out of COUNT
  leaves the word at bit 63. No number of adds can change BUF, CLOSED or LAP.
- [v2] **Width and what lowers COUNT.** A wrap of COUNT to 0 would hand out slots of the same
  buffer twice; it is the one event that delivers a wrong record in the model (C3, runs VW2,
  VW3), and no fault counter sees it. It needs 2^58 adds on one shard between two reader writes
  of the word: 3.67 years at A3's whole-device peak of 2,490M attempts/s ([verified]
  `R/rec-current-20261128/README.md:245`) aimed at one shard [computed: 2^58 / 2.49e9 per s =
  1.158e8 s]. With the 48 bits of SYNTHESIS.md it was 31.4 hours. Every row of 4.3 that runs
  lowers COUNT: rows X, S, B2, O1 and a harvest (rows O2, R on a closed word) exchange it to 0;
  rows H, B1 and R on an open word CLAMP it to CAP when it is above (a CLAMP that loses its
  compare-and-swap leaves it for the next pass); row E sees 0. **Nothing lowers it when no pass
  runs**: while a pass is in flight (4.2 PS0) and after READER_STATE = failed (4.2 PS4). In those
  states the bound is the width alone, together with the [inferred] bound of 5.5, which holds
  for stream-ordered kernels only. SYNTHESIS.md said the reader lowers COUNT "on every pass, in
  every state", which was not true of row R nor of these two states.
- [v2] **What LAP is for, and its limit.** The 4 bits let the scan tell a commit word of the
  previous lap of the same buffer (it differs by 1) from one of the current lap; a repeat needs
  16 laps of that buffer. They check the commit word only; they say nothing about the payload
  words (5.4).

### 2.4 Reader state `rs[s]`, a slot, staging, the queue

[v2] Reader state per shard: 64-bit words in device memory, touched only by reader kernels,
every access `ld.relaxed.gpu.global.u64`, `st.relaxed.gpu.global.u64` or
`red.relaxed.gpu.global.add.u64` (never a plain load or store: 5.2 says where that is required
and where it is only uniform). Who writes what, and when, is in 4.3 and 4.4; the list:

| word | meaning | written by |
|---|---|---|
| [v2] `epoch` | number of the lap that is open, or was opened last, on this shard; the consumer's order key. The zeroed block's first lap is epoch 0 | switch thread, at each offer (rows S, O1) |
| [v2] `open`, `closed` | index of the open buffer; 1 = the word is closed. They mirror BUF and CLOSED of `W[s]`, which only this thread writes | switch thread (rows S, O1; X, B2) |
| [v2] `hold` | 0..2: B1 passes since the last seal | switch thread (B1; cleared by S, B2, X) |
| [v2] `heldq` | 1 = row H held the shard for credit since its last seal | switch thread (H; cleared by S, B2, X) |
| [v2] `state[b]` | FREE = 0, ACTIVE = 1, RETIRED = 2. In the zeroed block buffer 0 is open with `state[0]` = 0; no row tests the state of the open buffer | switch thread |
| [v2] `lap[b]` | 64-bit count of the laps started on buffer b; its low 4 bits are the LAP the word carries during that lap | switch thread, at each offer of b |
| [v2] `n[b]` | slots reserved in b's last sealed lap, at most CAP | switch thread, at the seal of b |
| [v2] `done[b]` | slots of that lap taken so far | switch thread: `st.relaxed.gpu` of 0 at the seal of b; scan threads: `red` |
| [v2] `ep[b]` | the epoch of b's current or last lap | switch thread, at the offer of b |
| [v2] `job_pass`, `job_kind` (NONE / FIRST / RESCAN), `job_buf` | the scan job of a pass | switch thread, in every pass (4.3 step 4); only read by the scan kernel |
| [v2] `scan_pass` | pass number of the last scan kernel that ran on this shard | one scan thread per kernel, unconditionally (4.4); read by the switch thread of a later pass |
| [v2] `reserved`, `over_burst`, `over_queue`, `over_pending`, `closed_cur`, `seals` | cumulative counts (6.2) | switch thread |
| [v2] `taken` | cumulative count of takes on this shard, never reset (the self-check of 6.2) | scan threads: `red` |

[v2] `late` and `exit_lost`, which SYNTHESIS.md listed here, are dropped: no row wrote them, and
LATE_RECORDS, DROP_EXIT_QUEUE_FULL and LOST_PENDING_AT_EXIT are counted by the agent (6.2). The
counts are cumulative on the device so that a staging header that is never read loses nothing
(cumulative counts "from which the reader takes differences and which survive a lost buffer":
LTTng's saved counts and ftrace's missed-events count, `F/external.md` 11.2 item 7, second
precedent [v2b: SYNTHESIS.md cited item 6, which is "drop reasons as separate counters"]).

[v2] A slot (the commit word's LAP field is 4 bits now, at the same place; bits 62-48 are 0):

```
word 0   commit word. 0 = not committed in this lap (zero fill, or taken by the reader).
         committed:  1 << 63 | LAP << 44 | words << 32 | i
                     LAP = the 4 lap bits the reservation returned, words = record bytes / 8 (1..128),
                     i = the slot's own index
word 1.. payload, S bytes, 8-byte words
```

Slot address: `BUF + (((2 s + b) * CAP) + i) * SLOT`.

[v2] Staging (one per stream map and producer): per shard a 128-B header of 16 words written by
the switch thread: the pass number; one word with the row of 4.3 that was taken, the job's kind
and buffer, `open`, `closed`, both `state` words, `hold`, `heldq`; the job buffer's `lap` and
`ep`; `n[0]`, `n[1]`, `done[0]`, `done[1]` as read in the quiet test; `left`, the COUNT the
row's action left in an open word (4.3 step 4; SYNTHESIS.md stored the peek here); and the seven
cumulative counts `reserved`, `over_burst`, `over_queue`, `over_pending`, `closed_cur`, `seals`,
`taken`. Then counter sums by (row, SM), 8 x 8 words; the three fault counts; then per slot of
one buffer per shard a tag word and the payload (`NSH * CAP * SLOT`). Where staging lives is
decided by a board fact (4.6): pinned host memory written by the scan kernel, or device memory
followed by a stream-ordered copy.

Shared segment (CPU memory, built by the server at map creation):

| part | size | written by |
|---|---|---|
| [v2b] map header: geometry, the consumer's claim hint, 64 map-level status words of 8 B each | 4,096 B | server; consumer; agents |
| [v2b] per producer slot: the owner's claim hint (the claim itself is an open-file-description lock on one byte of the segment's file per producer slot, and one for the consumer, with 1533's liveness rule: 6.4), `prod_pos`, `cons_pos` on separate lines, 64 status words of 8 B each (512 B; the lookup hands out a value-sized copy, 7.2). [v3] Also the retired totals of the slot's former owners in two banks of 32 words (25 used: the 23 words 6.4 folds, UNACCOUNTED_MAX and LOST_WITH_OWNER), one selector word and WORDS_GEN (the fold of 6.4; 528 B more [computed: 2 x 32 x 8 + 2 x 8], inside the same 4,096 B) | 4,096 B | the owning agent; `cons_pos`, CONSUMED and FRAME_GAPS by the consumer |
| per producer slot: the queue | `Q` | the owning agent only |

[v2] Frames in the queue are 8-byte aligned and never wrap (the rule of bpftime's CPU ring
buffer, `P/runtime/src/bpf_map/userspace/ringbuf_map.cpp:352-373`, `F/consumers.md` 1.1). `Q` is
a multiple of 8. What fills the end, when a frame is split, and what a pass may put into the
queue at all, are the room rules of 4.2. The header keeps its 48 bytes; `flags` now also carries
the owner's generation:

```c
struct frame { u32 len;            /* bytes with this header, multiple of 8 */
               u16 kind;           /* 1 DENSE, 2 SPARSE, 3 LOSS, 4 STATE, 5 PAD */
               u16 flags;          /* bit 0 LATE, bit 1 AT_EXIT, bit 2 CONT (continues the frame before the queue end);
                                      bits 15-4: GENERATION of the writing owner, modulo 4,096 (6.4) */
               u32 shard, count;   /* records, or words for LOSS / STATE */
               u64 seq;            /* [v2b] number of this frame among the frames its owner wrote (PAD excluded):
                                      every frame is its predecessor's seq + 1 within one GENERATION */
               u64 epoch;          /* the shard's 64-bit epoch of these records */
               u32 first_idx, rec_words;
               u64 overshoot_after; }; /* 48 B. [v2b] Defined below the block; SYNTHESIS.md: dropped_after */
/* DENSE:  count records of rec_words * 8 bytes each, slot indices first_idx .. first_idx + count - 1 of
           that epoch; a DENSE run ends at a hole and where the size in the commit word changes
   SPARSE: count times { u64 commit word (index, words); S bytes }   (a lap with holes; late records).
           The valid bytes of a record are 8 * words of its commit word; the agent zeroes the rest of the S bytes
   LOSS:   16 u64 (176 B with the header): the cumulative words ATTEMPTS, RESERVED, ENQUEUED, the six DROP_FULL_* /
           DROP_CLOSED / DROP_SIZE / DROP_UNROUTED words, DROP_ALIGN, DROP_NO_ROOM, DROP_EXIT_QUEUE_FULL,
           LOST_PENDING_AT_EXIT, LATE_RECORDS, and the two gauges OPEN and PENDING as of this pass (7.2)
   STATE:  4 u64 (80 B): { START or EXITED, pid, GENERATION, how the previous owner of the slot ended }
   PAD:    its first 8 bytes only (len, kind, flags); len is the whole tail it fills, 8 B or more
   No LOSS or STATE frame is longer than 256 B (FIXED in 4.2) */
```

[v2b] **`overshoot_after`, defined once** (the field SYNTHESIS.md called `dropped_after` and
described in two incompatible ways: here as "attempts the reservation word refused", in 6.3 and
in the poll's struct as "how many attempts each lap refused"). It is the number of attempts that
reached W2 on this shard at an index at or above `CAP`, as the reservation word counted them:
what the lap's seal booked as overshoot plus what CLAMPs booked while the lap was open. The
agent computes it as the difference of the shard's `over_burst` + `over_queue` + `over_pending`
between two staging headers: that of the pass that sealed this lap and that of the pass that
sealed the last lap for which it wrote a value (it keeps the earlier sum per shard). The value
is carried by the first frame the agent writes for a lap's FIRST job and is 0 in every other
frame (a CONT part, a LATE frame). A lap whose first scan took nothing writes no frame; its
overshoot is then part of the next FIRST frame of that shard.

[v2b] **It is not the number of attempts the lap refused.** Once a buffer is full, a refused
attempt leaves at W1 through F1 and never touches the word (3.2); those refusals are in `ctr`
FULL, the attempts that met a closed word are in `ctr` CLOSED and `closed_cur`, and none of them
is in any data frame. Under A3 that is about 2.2 million refusals per lap [computed: 24,510,464
attempts per token over 10.7-10.9 laps, less 32,768 kept], against an overshoot that is at most
the threads that had passed W1 when the buffer filled (bounded in 5.5; not measured). The
in-band place for the whole loss is the LOSS frame that room rule 5 writes after a pass's data
frames: the difference of two consecutive LOSS frames is the loss of one pass interval by
reason, for the whole producer (6.3). The frame header has no room for more; a per-shard
refusal count in every data frame needs a 56-B header and is decision 22.

### 2.5 What a second, third, ... process gets

Each application process claims the next free producer slot and gets its own device block,
staging and queue (a ring belongs to one process: `F/basis.md` step 4; the Orin has no CUDA IPC).
With no free slot (default `NP` = 1) it gets a counters-only block. Its delivery thread sums
**every** counter row of that block (FULL and CLOSED cannot occur there; SIZE, [v3: ALIGN,]
UNROUTED and NORING can; 3.1 gives the order of the patch-time tests) and adds the differences
to the map-level status words with CPU atomic adds, which any number of processes can do to
one word.

[v2] Such a process holds no producer claim and has no STATE word, so its death would leave no
trace. It adds 1 to the map-level word NORING_STARTED when it registers and 1 to NORING_EXITED
when its exit handler has delivered its last counter sums. A difference that remains when no
such process runs any more says that one of them ended without an exit delivery: its attempts
since its last pass are in no word (the kill class of 6.4). The two words cannot say which
process, nor tell a running one from a dead one; a table of claims would (decision 10).

### 2.6 Total memory [computed]

```
device  = 128 + 384 NSH + 16,384 + 2 NSH CAP SLOT        (+ the staging formula if staging is device memory, 4.6)
staging = 576 + 128 NSH + NSH CAP SLOT
shared  = 4,096 + NP (4,096 + Q)
```

16-B records (`SLOT` = 24), `NP` = 1, pinned staging:

| setting | `E` | `NSH` | `CAP` | device | staging | shared | total |
|---|---:|---:|---:|---:|---:|---:|---:|
| A1, one launch per buffer, `QB` = 2; needs the floor lowered to 16,384 | 16,384 | 1 | 16,384 | 803,328 B (0.77 MiB) | 393,920 B | 802,816 B | 2,000,064 B = **1.91 MiB** |
| A1, two launches per buffer (one missed pass); also the default floor | 32,768 | 1 | 32,768 | 1,589,760 B (1.52 MiB) | 787,136 B | 1,589,248 B | 3,966,144 B = **3.78 MiB** |
| the same with `QB` = 4 | 32,768 | 1 | 32,768 | 1,589,760 B | 787,136 B | 3,162,112 B | 5,539,008 B = 5.28 MiB |
| [v2b] twice the default floor: a device budget of 32.8M records/s at a 2 ms pass; whether the buffer or the consumer then binds is unmeasured (8, A7) | 65,536 | 1 | 65,536 | 3,162,624 B (3.02 MiB) | 1,573,568 B | 3,162,112 B | 7,898,304 B = 7.53 MiB |
| [v2b] the same with `QB` = 4: A4 all delivered with a consumer at its lower bound (8, A4) | 65,536 | 1 | 65,536 | 3,162,624 B | 1,573,568 B | 6,307,840 B | 11,044,032 B = 10.53 MiB |
| 8 shards, one launch per buffer at 1.5 times the even spread; floor lowered to 16,384 | 16,384 | 8 | 3,072 | 1,199,232 B (1.14 MiB) | 591,424 B | 1,196,032 B | 2,986,688 B = 2.85 MiB |
| 8 shards, two launches per buffer | 32,768 | 8 | 6,144 | 2,378,880 B (2.27 MiB) | 1,181,248 B | 2,375,680 B | 5,935,808 B = 5.66 MiB |
| 56-B records, default floor | 32,768 | 1 | 32,768 | 4,211,200 B | 2,097,856 B | 4,210,688 B | 10,519,744 B = 10.03 MiB |

Other variants [computed]: staging in device memory adds one staging size to the device (4.53 MiB
in all for the second row); `NP` = 4 gives 8.32 MiB for the second row. Out of the box the floor
is 32,768, so a declaration of 16,384 entries gets the second row; [v3, final check] the first and the sixth row
(the two at 16,384 entries) need `BPFTIME_GPU_REC_MIN_ENTRIES=16384` on the server.

[v2b] For 16-B records, one shard, `QB` = 2 and `NP` = 1 the total is 120 x `E` + 33,984 B
[computed from the three formulas above]: 1.875 MiB per 16,384 entries, which is what one more
RoPE-K launch per buffer costs (8, A1; C4 c).

Two things the table concedes. (1) Only one of a shard's two buffers takes records between two
seals, so the device holds twice the usable burst; a single reused ring holds the same burst in
half the device memory (`single-ring` 2.4), which is the reason it stays the documented fallback
(C1) and writer-driven advance over more buffers stays on the later list. (2) The 8-shard rows
rest on an allowance, not a bound: RoPE-K's per-launch maximum per SM is unmeasured (known floor
2,057 against 2,048, `F/shardload.md` C.1c). The one-shard rows need no allowance, because a
launch's 16,384 records fit one buffer whatever their placement.

---

## 3 Writer path

### 3.1 What reaches the device function

The routing pass rewrites a helper-25 call block whose map (param1) and size (param4) are
constants at patch time, the form of all seven surveyed tools (`F/consumers.md` 3.1, 3.2), into a
call in the existing `devhash_call` form ([verified] `RT:822-837`):

```
call (ret), __bpftime_recstream_emit, (base, geom, ptr)
```

`base` and `geom` are 64-bit immediates (`geom` = `CAP` | log2 `NSH` << 24 | `S`/8 << 32 | record
words << 40). `ptr` is the probe's own param3 register (the address of the record in the
probe's local depot), passed through unchanged; [v2b] the pass resolves where it points only
to decide whether to route the call at all ("where the record lies" below; SYNTHESIS.md had
"no stack-slot resolution" here, which the alignment finding overturned). No record word is
forwarded (from `consumer-first`; the pass's forwarding rule handles one 4-byte key only,
[verified] `RT:479`, found by the buildability judge). `ctx` and `flags` are not read,
as today. The function text is sm_70 PTX placed before the module's first function
([verified] `RT:1838-1853`, the S7 rule).

Decided at patch time, with no run-time test, [v3] in this order: the size, then where the
record lies, then whether this process has buffers (so a process with a counters-only block
counts its SIZE and ALIGN refusals as such and the rest as NORING, as 6.1's map-level line
has it):
- [v2] size 0, larger than `S`, or not a multiple of 8: the block becomes
  `call (ret), __bpftime_recstream_count, (base, 2)`: one `red` in row SIZE, return -E2BIG.
  (A size of 0 would commit a word with `words` = 0, which the scan counts as TAG_MISMATCH and
  never takes.)
- size at most `S`: accepted; the size travels in the commit word (answers the reader-side
  judge's break against `consumer-first`, where any size other than `S` was a 100% counted loss).
- a counters-only block in this process: `__bpftime_recstream_count(base, 4)`, return -ENOBUFS.
- [v2] **where the record lies.** W3 reads the record with 8-byte loads, and an unaligned address
  is undefined behaviour (P93: the access "may proceed by silently masking off low-order address
  bits ... or the instruction may fault", same line). Today's helper copies byte by byte
  (`TR:188-192`, called at [verified] `TR:575-577`) and does not care. So the pass resolves param3
  with its existing
  `stack_slot()` and `has_frame()` ([verified] `RT:379-417`: a register defined once as `%SP` or
  `%SPL` plus a constant; the depot is declared `.align 8` in the dumps the buildability
  reviewer read, which I did not open) and routes the call to `__bpftime_recstream_emit` only
  when the record is a frame slot at an offset that is a multiple of 8, [v3] **and the slot's
  base is `%SP`**, the frame's generic address (`has_frame()` confirms that `%SP` is
  `cvta.local` of `%SPL`). `stack_slot()` also returns `%SPL`, the depot's local address
  ([verified] `RT:375-386`), and W3's loads are generic, so a `%SPL`-based pointer would read
  other memory. Any other record address (an offset that is 4 modulo 8, which clang gives a
  record of `u32` fields or a sub-object of a larger struct, as the reviewer compiled; [v3] a
  slot based on `%SPL`; a pointer that is not a frame slot) becomes
  `call (ret), __bpftime_recstream_count, (base, 5)`: one `red` in row ALIGN, return -EFAULT.
  None of the seven surveyed tools is expected to be affected: their records are arrays or
  structs of `u64` where `F/consumers.md` 3.1 lists the fields, and the reviewer read frame
  offsets 408 and 16,352 in two dumps. A second device function that loads 4-byte halves would
  deliver such records instead
  of counting them; whether stage one has it is decision 16.
- [v2] **a refused map.** If a stream map of this process has no block at all (`extra_buffer` 0,
  6.5), the pass throws for every module that calls helper 25 on that map **or contains a
  helper-25 call whose map the pass cannot read as a constant**. A call it cannot tie to a map
  might be on the refused one, and the trampoline cannot count without a block (3.4).

[v2] A block that is not plain, or whose map or size is not constant, is **left for the
trampoline's counted refusal (3.4); the pass does not throw on it**, with the one exception of
the refused map above (buildability and reader-side judges: a throw leaves the whole fatbin
unpatched with a log line only, a silent class).

### 3.2 `__bpftime_recstream_emit`, step by step

| step | PTX-level operation | what it is |
|---|---|---|
| W0 | `s = %smid & (NSH - 1)`; `wa = base + 128 + 128 s`; `c = (%smid & 7) << 5 \| %laneid` | the ids are a hint for spreading only (P88, P89, G14); any value gives a valid shard |
| W1 | `ld.relaxed.gpu.global.u64 %v, [wa]` | strong load, a hint. CLOSED(v): go F2. COUNT(v) >= CAP: go F1 |
| [v2] W2 | `atom.acq_rel.gpu.global.add.u64 %o, [wa], 0x40` | select the buffer and reserve the slot in one read-modify-write; an acquire and a release operation (P8, P9). CLOSED(o): return -EAGAIN. `i` = COUNT(o) = `o >> 6`; `i >= CAP`: return -ENOSPC. Both are counted by the word itself. `b` = BUF(o) = `o & 1`, `l` = LAP(o) = `(o >> 2) & 15` |
| [v2] W3 | `slot = BUF + ((2 s + b) CAP + i) SLOT`; per record word k: `ld.u64 %t, [ptr + 8k]`; `st.global.u64 [slot + 8 + 8k], %t` | weak 8-byte stores into a slot only this thread holds in this lap. `ptr` is 8-aligned: decided at patch time (3.1) |
| W4 | `st.release.gpu.global.u64 [slot], (1 << 63 \| l << 44 \| words << 32 \| i)` | the commit: this lane's own release for this lane's stores (P29, P30, P33) |
| | return 0 | |
| F1 | `red.relaxed.gpu.global.add.u64 [ctr + (0 * 256 + c) * 8], 1`; return -ENOSPC | counted FULL; the reservation word is not touched |
| F2 | `red.relaxed.gpu.global.add.u64 [ctr + (1 * 256 + c) * 8], 1`; return -EAGAIN | counted CLOSED |

- The reservation form is the one already shipped: `atom.acq_rel.gpu.global.add.u64` ([verified]
  `P/attach/nv_attach_impl/devhash/devhash.cu:132`; 74 occurrences in shipped and built text by my
  grep). `switched-buffers`' `atom.acquire.gpu.global.add.u64` occurs nowhere and is not used.
- One attempt executes exactly one of {W2} or {one counter add}. W1 only steers.
- Selecting and reserving are one read-modify-write (LTTng's offset word, NVBit's sealed head,
  `F/external.md` 11.2 item 4): a thread never holds a buffer choice without a reservation in it,
  so a writer stalled between W1 and W2 across any number of seals gets a slot of whatever lap is
  open at W2, or a refusal the word counted.
- The drop path sits inside the function in stage one (three-argument call, nothing inline): it is
  the form nearest to the six-argument routed call measured at 56 registers on mul_mat_vec_q
  ([verified] `R/hash-build-20261127/s0/S0.2-result.md:22-24`), and no register count exists for
  any helper-25 probe (`F/delivery.md` gap 4). Moving W0, W1, F1 inline is a later step (11.2).

### 3.3 Returns

| return | meaning | counted by |
|---|---|---|
| 0 | reserved and committed. Not a promise of delivery: the reader side is authoritative (6) | the reservation word (`i < CAP`, open) |
| -ENOSPC (-28) | no slot in the open buffer | the word (overshoot), or `ctr` FULL |
| -EAGAIN (-11) | the shard is closed (4.3) | the word while closed, or `ctr` CLOSED |
| [v2] -E2BIG (-7) | record larger than `S`, of size 0, or not a multiple of 8 | `ctr` SIZE |
| [v2] -EFAULT (-14) | the record is not at an 8-aligned frame slot (3.1) | `ctr` ALIGN |
| -EOPNOTSUPP (-95) | the call could not be routed | `ctr` UNROUTED |
| -ENOBUFS (-105) | this process has counters but no buffers | `ctr` NORING |

Negative errno follows the uapi text and 1533 (`F/consumers.md` 1.5); 1527 keeps its 0-3
(decision 7).

### 3.4 The sm_61-legal fallback in the trampoline

[v2b] `_bpf_helper_ext_0025` (`TR:529-585`) already has a branch for every map type other than
1527 ([verified] `TR:533-537`: it prints and returns 1). The 1534 case goes **inside that
branch**, so the 1527 path gets no new instruction: for type 1534 with a non-zero
`extra_buffer`, one generic 64-bit atomic add on `ctr[3][c]` and return -95. Nothing else.
(SYNTHESIS.md put "one branch before the 1527 test", one more compare and branch on every 1527
attempt, against 9 item 11 and 11.3, which leave 1527 untouched.) Either placement regenerates
the trampoline text, which changes the patched PTX of every module: the PTX override files of
earlier rounds are named by the sha256 of that text (`F/delivery.md` c9) and must be made
again. 1527's measured numbers stay valid; its override files do not.

A generic `atom.add.u64` is relaxed and `.gpu` by default (P76, P77) and compiles to
`ATOM.E.ADD.64.STRONG.GPU` (`R/step0-checks-20261115/README.md:98`, `F/basis.md` step 1), so it is
morally strong with the switch kernel's loads (P21; state spaces do not matter, P19). The branch
cannot write a record: the reuse chain needs the writer's acquire and the commit needs a release,
and the sm_61-legal stand-ins (`membar.gl`, volatile stores) are a release only under the
`fence.sc` reading (`F/basis.md` step 3). New here: the trampoline's device-only build has only a
32-bit `atomicAdd` shim ([verified] `TR:25-29`), so a 64-bit one is added.

[v2] A zero `extra_buffer` (a refused map, 6.5) is kept away from the trampoline by the throw
rule of 3.1: a module is patched only if it has no helper-25 call that could be on a refused
map. SYNTHESIS.md said it "cannot occur"; it could, for a call the pass leaves to the
trampoline on a map that was refused, and today's branch for a type other than 1527 then prints
to the host's standard output and returns 1 ([verified] `TR:534-537`). The trampoline's 1534
branch therefore also handles a zero `extra_buffer`: it returns -95 and neither prints nor
counts (there is no block to count in). That return is defensive; by construction it is not
reached, and it is listed in A6 as such, not as a counted class.

### 3.5 Expected cost of the writer [estimate until C5; every row is the sum of the parts beside it]

[v2b] Rebuilt in the second revision: in SYNTHESIS.md several printed ranges did not follow from
the parts beside them, the two `NSH` rows rested on different mechanisms, and the summary
quoted the row of the non-default configuration. The rules of the table now:

- [v2b] Each row is the sum of its parts [computed: FIG-2], low ends with low ends. Each part
  names its **basis**: an *empty* kernel (a hand-written kernel that does only the operation)
  or a *real* kernel (a probed llama.cpp kernel); *per thread* (every lane executes the
  instruction) or *per warp* (lane 0 only); `red` (no result) or `atom` (the result is used).
  All parts are from `F/basis.md` section 4, whose sources I opened where the row says
  [verified].
- [v2b] **The "32 times" rule, stated as what it is.** SYNTHESIS.md priced an instruction that
  only lane 0 executes at 32 times its per-thread figure. That is an upper bound (a warp-wide
  instruction with one active lane costs at most what it costs with 32 active lanes), and it is
  the measured ratio for one kind of instruction only. Measured ratios of the lane-0 cost per
  warp to the per-thread cost [computed, FIG-1, from `F/basis.md` 4.1, 4.3, 4.4]: a gpu-scope
  fence 32.4; an 8-byte store 7.3; an `atom` on a per-warp word 5.7; a 32-B record 2.0. For a
  load and for a call no ratio was measured. A lane-0 part that is derived from a per-thread
  figure is therefore printed as a range from 5.7 to 32 times that figure; its upper end is
  the bound and its lower end is [v3] the ratio of the `atom` measured at the anchor shape, not
  a measurement of this instruction. It is not the smallest measured ratio, as the second
  revision said: the same `atom` gave 4.4 at the large shape and 12.5 at the full one
  [computed, FIG-13, from `F/basis.md` 4.1]; with 4.4 the lane-0 lower ends below would be W1
  0.15, the call 0.07, kept 3.4 and dropped 0.26 ns. The bound itself is [inferred] (no text or
  measurement states it), and the fence's measured 32.4 lies slightly above it.
- [v2b] The default configuration is `NSH` = 1; its rows are the ones sections 1 and 8 quote.
- [v2b] No row is this writer on a real kernel: a value-returning `atom.global.add` contended by
  shard "was never compiled or timed" there (`F/basis.md` 4.2). "The call alone 0.87 / 0.23 ns"
  on rms_norm is inside its 0.89 ns resolution ([verified]
  `R/rec-current-20261128/README.md:117`) and is not used; the call's figure is 0.0161 / 0.0159
  ns per thread on mul_mat_vec_q ([verified] `R/hash-round1-20261126/README.md:47`).

| path | cost [estimate] | parts, each with its basis |
|---|---|---|
| [v2b] kept, every thread, `NSH` = 1 (the default) | **1.1-1.6 ns per record** | the reservation atomic on one word 0.97-1.00 [low: C4 `ar32` at 384 to 8,192 warps per counter, 33.2-33.6 ns per warp record less its 8-B-per-lane store of 2.09, divided by 32 lanes: empty, per thread, an `atom` whose result is used, behind a gpu fence per lane ([verified] `R/step0b-checks-20261116/c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md`, l8 table); high: the merge-cost add alone on one word, 0.99-1.00: empty, per thread, `red`]; three 8-byte stores (two payload words and the commit word) 0.10-0.56 [low: 3 x 0.032, the coalesced 8-B store; high: three quarters of the 32-B record's 0.748; both empty, per thread, device memory]; the release form of the commit 0.02-0.03 [v3: empty, per thread, the lane's own slot; the measurement is an acquire compare-and-swap plus a release store against their relaxed forms, a pair, used here as an upper proxy: the release store alone was never isolated, `F/basis.md` 4.3]; W1 0.034-0.037 [real, per thread, tg128 mul_mat_vec_q: the load, compare and dependent address of a 1533 directory hit, which is not a word under contended atomics]; the call 0.016 [real, per thread, same kernel] |
| [v2b] kept, every thread, `NSH` = 8 | 0.4-1.5 ns per record | as the row above, with the atomic on one word per SM 0.26-0.87 [low: the merge-cost add alone per SM, 0.26-0.27: empty, per thread, `red`; high: `ar32` at 48 warps per counter, 29.6-29.9 less 2.09, divided by 32: empty, per thread, `atom`; that figure still holds a share of a system fence the stream writer does not issue] |
| [v2b] kept, one record per warp leader, either `NSH` | **3.5-6.2 ns per record** | C4 `nosys` 3.22-4.51 [empty, per warp, lane 0: a 32-B record in registered memory, a gpu-scope release, an `atom` on a device counter shared by 8,192 down to 1 warps; [verified] same file, w32 table]; W1 as a one-lane instruction 0.19-1.18 [5.7 to 32 times 0.034-0.037]; the call 0.09-0.52 [5.7 to 32 times 0.016] |
| [v2b] dropped, every thread | **0.060-0.068 ns per attempt** | W1 with its compare 0.034-0.037; `red.global` into the (SM, lane) counters 0.010-0.015; the call 0.016 [all three: real, per thread, tg128 mul_mat_vec_q; `F/basis.md` 4.1, 4.3; `R/hash-round1-20261126/README.md:43-52` [verified], `R/probe-cost-20261117/README.md:203`]. The sum was never measured |
| [v2b] dropped, one per warp leader | **at most 2.2 ns per attempt**; 0.3 by the [v3: anchor-shape] ratio (0.26 by the smallest measured one, FIG-13) | the three parts of the row above as one-lane instructions: 5.7 to 32 times 0.060-0.068. The upper end is the bound; nothing was measured for the lower end, and today's lane-0 drop was not measured either |

[v2b] What the table does and does not say:

- [v2b] **The two `NSH` rows cannot decide `NSH`.** Like for like, the same sources give two
  different answers for "one word against eight": `ar32` with one counter for 384 or more warps
  against one counter per 48 warps is +0.10 to +0.12 ns per lane as printed, about +0.2 with
  the completer's system-fence share taken out; the merge-cost `red` on one word against one
  word per SM is +0.72 to +0.74 ns per thread [computed, FIG-2]. C5's threshold for keeping one
  word is 0.5 ns per every-thread record: the two proxies straddle it. C5 decides; this table
  does not.
- [v2b] **An upper anchor from a real kernel.** The only real-kernel figure for a record that
  is copied in 8-byte words through helper 25 is today's path with its byte loop replaced
  (`o-word`): 14.75 / 14.60 ns per record on rms_norm p32, every thread ([verified]
  `R/rec-current-20261128/analysis-llama.txt`, p32 section). It is registered memory, one ring
  per thread, the busy word and a system fence: an upper anchor for the every-thread rows, not
  a prediction.
- [v2b] **Not in any row.** (1) Small launches: on a launch of 24 x 512 threads the lane-0
  atomic alone cost 5.06 ns per warp as a `red` and 5.56-5.57 as an `atom` (`F/basis.md` 4.1).
  SYNTHESIS.md added that 5.57 on top of `nosys`, which already contains its counter atomic,
  to print an upper end of 10 ns; the sum of the parts is 6.2. A tool that probes many small
  launches would pay the small-launch figure; RoPE-K and mul_mat_vec_q launch 2,048 blocks or
  more. (2) W1 on a contended word: the load's figure is from a hash-directory header, and
  with one shard every writer's atomic writes the word W1 loads. (3) The `acq_rel` form of the add
  against a relaxed add: +0.09 to +0.14 ns per warp record for a lane-0 add (`F/basis.md` 4.3),
  not measured for 32 lanes. All three are cells of C5.

---

## 4 Reader and delivery path

### 4.1 Who runs it and when

The agent's existing delivery machinery in the application process: one thread, one non-blocking
stream, relaxed capture mode, never a synchronize of the stream or the context, waiting by
`cuStreamQuery` every 50 us ([verified] `MM:493-507`; `F/delivery.md` a2). A stream map is a third
registered kind with its own module (two kernels as PTX text at sm_70) and its own `broken` flag
(the 1533 pattern, `MM:433-437`).

| trigger | default | setting |
|---|---|---|
| an application synchronize that no pass has covered (the five hooked calls, `F/delivery.md` a3) | at most one pass per 2 ms | `BPFTIME_GPU_REC_SYNC_GAP_MS` |
| [v2b] record timer: while the last pass moved records and for a hold-off after the last pass that did (`BPFTIME_GPU_REC_HOLDOFF_MS`, default 20 ms), or while a pending slot's buffer is due for a rescan (4.5) | 2 ms | `BPFTIME_GPU_REC_PERIOD_MS` |
| [v3] while a pass would have no scan kernel (no grant possible and an empty late mask, 4.2 room rules 2, 3: the consumer is behind or absent): counters-only passes. This row overrides the two rows above it: the synchronize trigger and the record timer then launch nothing and only make the thread read `cons_pos` | 20 ms while counters change, 200 ms otherwise; at every 2 ms wake the thread only reads `cons_pos` (CPU work) and starts a pass with a scan kernel as soon as the room rules allow one | as 1531 |
| timer while only counters changed | 20 ms | as 1531 |
| timer otherwise | 200 ms | as 1531 |
| [v2] guard on all of the above | no pass earlier than 4 times the previous pass's **own CPU work** (PASS_WORK_NS: the time inside its launch calls and inside its consume step PS5; from `single-ring`, where the rule guarded the scan's own cost). Not in it: the time the pass waited behind application kernels (with it, one long wait would hold passes off for four times its length, exactly when passes complete slowly), and the device time of the two reader kernels (the agent cannot tell it from waiting without a clock no document specifies; what it costs the application is what C4 measures) | |
| inside the application's synchronize call, on its thread | off; on with `BPFTIME_GPU_DELIVERY_AT_SYNC` (`MM:468-488`) | |
| at exit (`atexit`, best effort) | closing passes, 6.4 | |

[v2b] Why the stream has its own 2 ms timer: with the existing triggers alone (2 ms after a synchronize,
20 ms otherwise) `lat` got 1,842-1,845 deliveries per tg128 item against 9,749 synchronize calls,
2.9 per token [computed: 1,842-1,845 / 641 tokens of an item = 2.87-2.88, FIG-4; SYNTHESIS.md
printed "2.4-2.9" from 768 or 640 tokens], and its longest delivery took 15.9-16.3 ms
([verified] `R/map-model-proto-20261116/README.md:218-219` for the deliveries, `:148` for the
9,749 calls); graph launches are not hooked (`F/delivery.md` a3). Whether a timer-driven pass
completes inside a 14.3 ms graph replay is unmeasured (C4). Nothing is promised inside a launch
(G3, G1) and no latency bound is promised.

[v2b] What the record timer covers, and what it does not. In SYNTHESIS.md the timer fell back to
200 ms after one pass that moved nothing. RoPE-K's launches are 9.4 ms apart: the pass 2 ms
after a launch's pass moves nothing, the timer disarmed, and without an application synchronize
the next pass came about 200 ms later, 21 launches against a buffer of two. With the hold-off
the timer stays at 2 ms for 20 ms after the last pass that moved records, so it covers launch
gaps up to the hold-off (two RoPE-K gaps) at the price of up to ten idle passes after every
burst (an idle pass is two one-block launches; its cost is the idle arm of C4 (a)). It does
**not**
cover the first launches after a pause longer than the hold-off: those wait for an application
synchronize or for the 20 / 200 ms timers, and with the default floor two RoPE-K launches fit
before a pass is needed (18.9 ms). Launches are not a trigger and cannot be made one for graph
replays (not hooked). A1 says what follows from this.

[v2] SYNTHESIS.md said two things about a queue without room: here, that the thread "only reads
`cons_pos` at each wake", and in 4.2 that "a pass runs on every due trigger whatever the
credit", with the 2 ms timer due while a shard was held. The [v3: third] row of the table settles
it: the counters keep reaching the status words through counters-only passes at the counters'
own cadence, and no scan kernel is launched every 2 ms for a consumer that is not there.
[v3] The second revision left the other statements standing (4.2 "whatever the credit", 4.5
"every application synchronize ... triggers a pass"), and with them up to one switch kernel per
2 ms while the application synchronizes (tg128: 9,749 calls per item); the row now says that
it wins over both triggers, and 4.2, 4.5 and 11.1 say the same. What
such a pass costs the application is unmeasured: [estimate] at most a 1531 delivery of 2,080 B,
the nearest measured case (0.30-0.31 ms each on average on tg128, `F/basis.md` 4.7), 50 times a
second; C4 has a cell and a rule for it.

### 4.2 The pass on the CPU side (with `run_mutex` held, `MM:424`)

[v2] The steps are labelled PS0-PS6 (pass steps). SYNTHESIS.md called them P0-P6, which reads
like the quote numbers P1-P91.

- [v2] **PS0, one pass at a time.** The test stands at the top of `deliver_locked`, before the
  loops over the process's 1531 and 1533 maps, so that no task of any kind is enqueued on the
  delivery stream behind an unfinished stream pass (today each registered map launches its
  snapshot there, and a NOT_READY wait makes the function return `UINT64_MAX`, [verified]
  `MM:664-682`). If a pass is marked in flight: [v3] if its staging copy is marked owed (PS4),
  enqueue the copy first, and query only after that enqueue succeeded; then query the stream
  once. Not ready: the timer path
  returns a due time of one poll interval (50 us, the interval of the existing wait loop,
  `MM:493-507`) and gives up `run_mutex`; it has no deadline of its own (the drain loop passes
  `UINT64_MAX`, [verified] `MM:875-879`) and it never keeps the mutex across a wait for a stream
  pass. The in-call path fixes its 1 s deadline before it asks for `run_mutex`, takes the mutex
  with `try_lock_for` for what is left of that second (today: no timeout at `MM:973` and the
  deadline computed after the lock at `MM:977`, [verified]), and polls the in-flight pass to the
  deadline; the exit path does the same with the exit deadline. A deadline that ends with the
  pass still in flight, or before the mutex was obtained, counts PASS_TIMEOUTS (in-call and exit
  paths only: the timer path cannot time out). **Nothing is enqueued behind an unfinished pass
  and staging is read exactly once**, when a later query succeeds [v3: a query made after any
  owed staging copy was enqueued]. Today a delivery that hits
  its deadline is simply dropped and launched again later ([verified] `MM:679-682`), which is
  harmless for a read-only snapshot and wrong for a reader that takes records. Stated
  consequence: while a stream pass is in flight, this process's 1531 and 1533 deliveries wait
  too (12.1 item 13).
- [v2] **PS1, room first.** [v3] First the agent checks that it still holds the producer claim
  (`still_holds_claim()`, as in PS5); if not, it enqueues nothing, publishes nothing and stops
  (6.4, "the claim"). Then the agent computes, from `prod_pos`, one acquire load of `cons_pos`
  and its own record of what is still on the device:

  ```
  HDR   = 48                           a frame header (2.4)
  REC   = 8 + S                        one record in the SPARSE form, the worst case per record
  FIXED = 256                          the largest LOSS or STATE frame (2.4)
  WRAP  = max(HDR + S, FIXED - 8)      what one crossing of the queue end can cost (room rule 4)
  G     = 3 HDR + CAP REC              a whole buffer in its worst case: a DENSE, a SPARSE and one
                                       later LATE header, CAP records in the SPARSE form
  FINAL_RESERVE = 1,024                for the frames of room rule 5 only
  LATE_RESERVE  = sum over RETIRED buffers b that still hold untaken slots:
                    its first scan was consumed:      HDR + pending[b] REC
                    its FIRST job is owed (4.3):      3 HDR + n[b] REC
  NPB   = number of RETIRED buffers with pending slots whose first scan was consumed and whose
          shard is in this pass's late set (room rule 2)
  avail = Q - (prod_pos - cons_pos) - FINAL_RESERVE - LATE_RESERVE
  ```

  [v2] **Room rules.**
  1. [v2] *What stays reserved.* A record that is on the device in a sealed buffer keeps its room in
     LATE_RESERVE until it is enqueued: pending slots after a first scan, and all `n` slots of a
     buffer whose FIRST job is owed.
  2. [v2] *Late room.* The **late set** is the shards that have a pending buffer due for a rescan
     (4.5) or an owed FIRST job. The room test is `avail` >= WRAP + HDR x NPB. The late mask
     handed to the switch kernel has a shard's bit, its `late_ok` in 4.3, set when the shard is
     in the late set and the test holds; so `late_ok` was undefined in SYNTHESIS.md except for
     "no room for the fixed part" and is defined here.
  3. [v2] *Grants.* Shards are granted a seal round-robin from a rotating start, each while what is
     left of `avail` - WRAP - HDR x NPB after the earlier grants is at least G. A shard with an
     owed FIRST job is not granted. A grant therefore implies that the room test of rule 2 holds.
     A granted shard's late bit is set as well, whatever the back-off of 4.5 says about its
     pending buffer, and such a grant is charged G + HDR for a pending buffer of that shard that
     NPB did not count. So a pass never grants a shard a seal and withholds its rescan: a shard
     sees a pass with grant and late bit, with the late bit only, or with neither, which are the
     three kinds of pass the model explores (C3).
  4. [v2] *Frames never wrap; data frames are split.* `Q` is a multiple of 8. A DENSE or SPARSE frame
     that does not fit before the queue end is split at a record boundary: the first part holds
     the records that fit, the rest starts at offset 0 as a second frame with the flag CONT and
     its own `first_idx`. If not even a header and one record fit, a PAD fills the tail. A LOSS
     or STATE frame is never split; a PAD precedes one that does not fit. A PAD is its first 8
     bytes only (`len`, `kind`, `flags`), so it fills any tail from 8 B up, and the consumer
     dispatches on `kind` before it reads anything else (the 48-B PAD of SYNTHESIS.md could not
     fill a tail of 8 to 40 B). One crossing costs at most WRAP beyond the frames [computed: a
     split leaves a pad below one record, at most S, and adds one header; without a split the
     pad is at most HDR + REC - 8 = HDR + S; before a fixed frame at most FIXED - 8]. A pass
     writes less than `Q` bytes (rule 6), so it crosses the end at most once.
  5. [v2] *LOSS and STATE frames.* After the pass's data frames one LOSS frame is written if (a) a
     word it carries changed since this owner's last LOSS frame, (b) the last frame this owner
     wrote is not a LOSS frame the consumer has not passed yet, and (c) `avail`, computed again
     after the data frames with the new LATE_RESERVE, is at least WRAP + FIXED. Otherwise none
     is written and nothing is lost: the counts are cumulative and the status words carry them.
     So with a consumer that never comes at most one LOSS frame of an owner lies unread at the
     end of the queue, however long the process runs. FINAL_RESERVE is spent only on the final
     LOSS frame and the EXITED frame of an exit delivery and on the next owner's START frame
     (6.4) [computed: 176 + 80 + 80 + one pad of at most 248 = 584 <= 1,024]. [v3] A LOSS or
     EXITED frame that still finds no room (several owners of one slot with no consumer in
     between) is skipped and counted in FRAMES_SKIPPED. A START frame is never skipped: its
     owner runs counters-only passes until the frame is placed (6.4).
  6. [v2] *Invariant* [inferred from rules 1-5; the arithmetic was enumerated on a narrowed queue,
     `c3/v2_runs.py room`, C3]. `avail` >= 0 at every pass boundary of a live process [v3] from
     its owner's first grant on, and every record a pass takes is enqueued by that pass. Before
     that grant, after a predecessor's final LOSS and EXITED frames and the new owner's START
     frame with no consumer in between, `avail` can be as low as -584 B [computed, FIG-19:
     FINAL_RESERVE is subtracted whole while up to 584 B of it are spent]; such an owner takes
     nothing, because a grant and a late bit both need `avail` above a positive bound (rules 2,
     3) and a new owner has no sealed buffer. Per job, what is charged covers what is
     written plus the growth of LATE_RESERVE: a granted FIRST job of `n` <= CAP slots writes at
     most 2 HDR + m REC for the m slots taken now and reserves HDR + (n - m) REC for the rest,
     at most G together (if its scan is not launched it writes nothing and reserves
     3 HDR + n REC <= G); an owed FIRST job writes at most 2 HDR + m REC out of a reserve of
     3 HDR + n REC and leaves HDR + (n - m) REC; a RESCAN that takes k of p pending slots writes
     HDR + k REC and frees k REC of reserve, or all of HDR + p REC when k = p, at most HDR net,
     which rule 2 charged; the crossing is the WRAP rules 2 and 3 charged once; a LOSS frame is
     written only above WRAP + FIXED. Only the consumer frees room, so room seen at PS1 is still
     there at PS5 (from both switched designs).
  7. [v2] *Counted fallback.* If, against rule 6, a taken record finds no room at PS5 in a live
     process, it is counted in DROP_NO_ROOM, a status word that must stay 0 and is a term of
     the identity (6.1). SYNTHESIS.md had "nothing is dropped on the CPU side" as a statement;
     here it is rule 6 with a count behind it. The exit delivery is different by design: its
     grants are forced and what does not fit is DROP_EXIT_QUEUE_FULL (6.4).

  [v2] A scan kernel is enqueued in this pass if a grant was given, or the late mask is not empty,
  or `final` [v3: except the second counting pass of 6.4]. A pass without a scan kernel is a
  **counters-only pass**: its
  switch kernel sums the counters, clamps and harvests, issues no new job (rows S and B2 need a
  grant, a RESCAN needs `late_ok`), and takes nothing. [v3] **A due trigger runs a pass when
  that pass would have a scan kernel; when it would not, the trigger only makes the agent read
  `cons_pos`, and counters-only passes run at the counters' cadence of 4.1** (20 / 200 ms;
  the second revision still said "a pass runs on every due trigger whatever the credit"). So the
  counters keep reaching the status words with a slow or absent consumer (the reader-side
  judge's break against `single-ring` and `lane-slot-owned`).
- [v2] **PS2.** Read the application's synchronize count and the context-synchronize mark
  `ctx_done` (4.5), before any enqueue (the rule of `MM:612-619`).
- [v2] **PS3.** Enqueue the switch kernel and, by the rule above, the scan kernel back to back,
  parameters by value: pass number, grant mask, late mask, `final`, the scan's thread count `T`.
  With device staging (4.6) also the stream-ordered copy. `T` is twice the records of the last
  pass, between 256 and `NSH * CAP`, in blocks of 256; the scan's loop is strided, so any `T`
  is correct and an idle pass launches one block (the adaptive size the cost judge took from
  `lane-slot-owned`). [v2b] Every enqueue of a pass, the staging copy included, is made inside
  the delivery's `context_scope`, which sets relaxed capture mode for the calling thread and
  restores the thread's own mode afterwards ([verified] `MM:828-845`); that holds on the timer
  path and on the in-call path, which runs on an application thread (the buildability judge
  asked for this to be stated for the copy of the device-staging variant).
- [v2] **PS4.** Mark the pass in flight; wait as PS0 says for the calling path. A deadline: the
  mark stays (PS0). A launch error on the switch kernel: nothing happened, retry later. A launch
  error on the scan kernel after the switch kernel was enqueued: the CPU reads only headers for
  this pass; a FIRST job the switch kernel issued is owed and row R issues it again (4.3), a
  RESCAN job is forgotten. A second scan launch error in the next pass that has a scan kernel:
  READER_STATE = failed (launch); the reader does not retry for ever. With device staging, an
  error on the enqueue of the copy after both kernels were enqueued: the pass **stays in
  flight** and only the copy is enqueued again; no other task goes onto the stream before the
  copy completed (device staging does not change before the next scan kernel), and if the copy
  cannot be enqueued READER_STATE = failed (copy). [v3] How: the in-flight mark records that
  the copy is owed; PS0 enqueues it before its next query, and only a query made after a
  successful enqueue of the copy ends the pass (a query before it would succeed once the two
  kernels are done and staging would be read unwritten). A second failed enqueue in a row sets
  READER_STATE = failed (copy). Without this rule the scan's takes would be
  in no term: `scan_pass` equals `job_pass`, so row R would not fire, and the next scan would
  overwrite staging. A failed query (any error but NOT_READY): READER_STATE = failed (query).
  In each failed state no further pass is enqueued, writers keep counting on the device, and
  IN_FLIGHT_BOUND is set to 2 x `NSH` x `CAP` records (6.4).
- [v2] **PS5, consume.** Per shard: check the header's pass number. [v3] A header that carries
  another pass's number is never consumed: READER_STATE = failed (staging), value 4, handled as
  the other failed states (no further pass, IN_FLIGHT_BOUND; it must not occur). [v3] Before
  the first frame of the pass is copied the agent checks its producer claim as below. A FIRST
  job: walk the tags of
  slots 0 .. n-1; the leading run of taken slots of one record size becomes one DENSE frame (one
  `memcpy` when that size is `S`), the taken slots after the first hole or size change one
  SPARSE frame (the CPU has every tag, so mixed sizes cost nothing more); in a SPARSE frame the
  agent copies the record's own 8 x `words` bytes and zeroes the rest of the `S` bytes (the
  staging entry behind a shorter record still holds an older record's bytes).

  [v2b] The first frame written for a FIRST job carries `overshoot_after` as 2.4 defines it:
  the shard's overshoot sum in the header of the pass that sealed the lap (this pass, or an
  earlier one when the job was owed and runs now) less the sum the agent kept from the last
  sealing pass for which it wrote a value. If the job wrote no frame the kept sum stays and
  the next FIRST frame of the shard carries both laps' overshoot. Every frame gets the next
  `seq`.

  [v2] A RESCAN job: taken slots become one SPARSE frame with the LATE flag. Frames are placed
  by room rule 4. Add the differences of the header's cumulative counts to the status words;
  write a LOSS frame by room rule 5. Compare the header's `taken` with the tags copied in earlier
  passes (the self-check of 6.2). Then, in this order: check that this process still holds the
  producer claim (as 1533 does before each delivery, `F/delivery.md` a7; if not, nothing is
  published, the agent stops enqueuing, and it adds 1 to the map-level word CLAIMS_LOST, which
  any process may add to: the slot's own words may belong to another owner by then [v2b];
  [v3] the same check runs in PS1 and before the first frame copy, and at either of the two
  checks in PS5 a lost claim also adds to the map-level word LOST_WITH_CLAIM the records this
  pass took and the known part of what is still on the device (the sum over shards of
  min(`left`, CAP), plus PENDING), 6.4; no further frame is copied);
  raise SEQ to an odd value; one release store of `prod_pos` for the whole pass; the status
  words; SEQ to the next even value; the release increment of DELIVERIES (`MM:689-709`); wake a
  waiting consumer inside
  `attach_callback_suppression_scope` (the precedent at [verified] `MM:751-755`).
- [v2] **PS6, SYNCS_COVERED only on a complete pass** (from `switched-buffers` 4.5;
  `chunk-pool`, `lane-slot-owned` and `consumer-first` wrote the word unconditionally). A pass
  is **complete** when its scan kernel ran and was consumed and, for every shard: (i) the word
  was open with COUNT(peek) = 0 (rows E and R), or the shard was sealed by row S and every slot
  below `n` was taken in this pass; and (ii) no RETIRED buffer of the shard holds an untaken
  slot, except stuck slots (4.5) of a buffer that this pass rescanned. A shard that is closed
  (rows X, B2, O1, O2) or was held (rows H, B1) makes the pass incomplete. Otherwise
  SYNCS_COVERED stays and INCOMPLETE_PASSES is incremented. The two conditions (i) and (ii)
  without the stuck exception are the model's test `complete` (C3).
- [v2] **In-call mode** repeats PS1-PS6 inside the synchronize call until a pass is complete, the
  1 s deadline (`MM:977`) ends, or no further pass can change anything without a writer or the
  consumer acting. A further pass is run when in the last pass some shard was sealed (S, B2) or
  reopened (O1), had a slot taken by a RESCAN, held with a grant (B1 with a grant: at most two
  in a row before B2, by `hold`), or had its owed job issued again (row R: once per call). The
  loop ends when every shard that keeps the pass incomplete was held for credit (H, B1 without
  a grant) or waits for a writer (a RESCAN that took nothing in row E or O2). [v3] It also ends,
  whatever the writers do, once every shard has, in some pass of this call, been sealed or
  closed (S, B2), been found idle (E) or closed (O1, O2), or been held for credit (H, B1
  without a grant), and every buffer of it that was pending when the call began has been
  rescanned by a pass of this call. After that a record of the kernels the synchronize waited
  for is either taken or held back by the queue's room, and further passes can only repeat the
  cycle of 4.5: with a stuck slot and a second stream that writes all the time, the conditions
  before this one never held and the call ran to its 1 s deadline. By `hold` a granted shard is
  sealed or closed within three passes (B1, B1, B2), so a call runs at most four passes, row
  R's reissued job included [inferred from rows R, B1, B2 of 4.3; the model has no in-call
  loop, C3]. SYNTHESIS.md's
  conditions ended the loop one pass into a B1 hold, two passes before rows B1, B2 would have
  delivered the covered records, and let a failing scan launch repeat for the whole second in
  every synchronize call. The reader-side judge's rule: loop inside the call, or state A9 as
  conditional; this design does both (8, A9).

### 4.3 The switch kernel (`NSH` + 64 threads; thread s owns shard s and `rs[s]`)

Thread s is fixed to shard s by its thread index, a launch constant (the rule the correctness
judge took from `lane-slot-owned`). Threads `NSH` .. `NSH` + 63 each sum the 32 lane words of one
(counter row, SM) with `ld.relaxed.gpu` into staging.

[v2] The kernel's parameters, by value: `pass` (this pass's number), the grant mask and the late
mask (one bit per shard: `grant`, `late_ok` below), `final`. Thread s reads and writes the words
of `rs[s]` only with `ld.relaxed.gpu.global.u64` and `st.relaxed.gpu.global.u64` (2.4); for
`done[b]` that form is required, not a convention (5.2).

1. [v2] **The owed job.** `owed` = (`job_kind` is FIRST and `scan_pass` differs from `job_pass`):
   that pass's scan kernel did not run on the FIRST job, so the sealed buffer `job_buf` has not
   been scanned once. A RESCAN job that did not run is not owed: its buffer is still pending and
   a later row issues a new one.
2. [v2] **Quiet test.** For each RETIRED buffer b with `ld.relaxed.gpu(done[b]) == n[b]`:
   `state[b]` = FREE. (A buffer with an owed job has `done` 0 and `n` >= 1, so it is never freed
   here.)
3. [v2] **Decide and act.** A = `open` (the open buffer; meaningless while `closed`), O = the
   other; peek = `ld.relaxed.gpu.global.u64` of `W[s]`; c = COUNT(peek); "O pending" = `state[O]`
   is RETIRED (after step 2 that means `done[O]` < `n[O]`). Every seal, close, reopen and harvest
   is one `atom.acq_rel.gpu.global.exch.b64` (the exchange takes `.b64`, not `.u64`: [verified]
   `T/ptx-isa.txt` L26537, L26551; fallback in C2); the only other reader write of the word is
   the CLAMP below. The reader is the only writer of bits 5-0, so `open` and `closed` in `rs[s]`
   are their authority and the peek only supplies COUNT for the conditions; the exchange's old
   value is the authority for every count. **The first matching row, in this order:**

| row | word | condition | action on the word | job of this pass |
|---|---|---|---|---|
| [v2] R | any | `owed` | open and c > CAP: CLAMP. Closed and c > 0: harvest (exchange to CLOSED, COUNT 0). Else none | the owed FIRST job again: `job_pass` = `pass`, `job_kind` and `job_buf` unchanged |
| [v2] X | open | `final` | CLOSE: exchange to CLOSED, COUNT 0 | FIRST(A) if `n[A]` > 0, else NONE |
| [v2] S | open | O is FREE, c > 0, `grant` | SWITCH: exchange to open, BUF = O, LAP = (`lap[O]` + 1) & 15, COUNT 0 | FIRST(A) |
| [v2] E | open | c = 0 | none | RESCAN(O) if O pending and `late_ok`, else NONE |
| [v2] H | open | O is FREE, no `grant` (c > 0) | CLAMP | NONE |
| [v2] B1 | open | O pending (c > 0), and: no `grant`, or (c < CAP and `hold` < 2) | CLAMP | RESCAN(O) if `late_ok`, else NONE |
| [v2] B2 | open | O pending, `grant`, and (c >= CAP or `hold` >= 2) | CLOSE: exchange to CLOSED, COUNT 0 | FIRST(A) |
| [v2] O1 | closed | some buffer is FREE, and not `final` | REOPEN: `it` = the FREE buffer (buffer 0 if both are): exchange to open, BUF = `it`, LAP = (`lap[it]` + 1) & 15, COUNT 0 | RESCAN(the other) if it is pending and `late_ok`, else NONE |
| [v2] O2 | closed | no buffer is FREE, or `final` | c > 0: harvest (exchange to CLOSED, COUNT 0). Else none | RESCAN of a pending buffer if `late_ok` (`final` sets it [v3: except in the second counting pass, 6.4]): when both are pending, the one other than `job_buf` (the last job's buffer, so the two alternate); else NONE |

[v2] Bookkeeping of each row, complete (old = the value the row's exchange returned; every word
named is a word of `rs[s]`; a word not named is not written):

| row | bookkeeping |
|---|---|
| [v2] R | `job_pass` = `pass`. CLAMP success: COUNT(peek) - CAP -> `over_pending`. Harvest: COUNT(old) -> `closed_cur`. Nothing else: no seal, `hold` and `heldq` unchanged |
| [v2] X | `n[A]` = min(COUNT(old), CAP); `reserved` += `n[A]`; overshoot COUNT(old) - `n[A]` -> `over_pending` if O pending, else `over_queue` if `heldq`, else `over_burst`; `state[A]` = RETIRED; `done[A]` = 0 (strong store); `seals`++; `closed` = 1; `hold` = `heldq` = 0. The word is never reopened (row O1 does not apply under `final`) |
| [v2] S | `n[A]` = min(COUNT(old), CAP); `reserved` += `n[A]`; overshoot -> `over_queue` if `heldq`, else `over_burst`; `state[A]` = RETIRED; `done[A]` = 0 (strong store); `seals`++; then the offer of O: `lap[O]`++, `state[O]` = ACTIVE, `open` = O, `epoch`++, `ep[O]` = `epoch`; `hold` = `heldq` = 0 |
| [v2] E | none |
| [v2] H | `heldq` = 1. CLAMP success: COUNT(peek) - CAP -> `over_queue` |
| [v2] B1 | `hold` = min(`hold` + 1, 2), with or without a grant (so after two B1 passes without credit the first granted pass is B2 whatever COUNT is). CLAMP success: COUNT(peek) - CAP -> `over_pending` with a grant, `over_queue` without. `heldq` is not touched |
| [v2] B2 | as X for A, with the overshoot -> `over_pending`: `n[A]`, `reserved`, `state[A]` = RETIRED, `done[A]` = 0, `seals`++, `closed` = 1, `hold` = `heldq` = 0. `epoch` is not changed by a close |
| [v2] O1 | COUNT(old) -> `closed_cur`; the offer of `it`, as row S offers O: `lap[it]`++, `state[it]` = ACTIVE, `open` = `it`, `closed` = 0, `epoch`++, `ep[it]` = `epoch`. `hold` and `heldq` are 0 here (the close cleared them and no row between writes them) |
| [v2] O2 | harvest: COUNT(old) -> `closed_cur`. Nothing else |

   [v2] CLAMP (rows R on an open word, H, B1), when COUNT(peek) > CAP:
   `atom.relaxed.gpu.global.cas.b64 [W], peek, (peek with COUNT = CAP)`. On success
   COUNT(peek) - CAP goes to the row's overshoot count; on failure nothing changes and the next
   pass tries again. A compare-and-swap, so that the clamp never rests on the peek being fresh
   (`host-payload`'s wrap guard); the reserved slots stay exactly [0, CAP). Row E needs none
   (c = 0); rows X, S, B2, O1 and a harvest write COUNT 0 by exchange. So every pass that runs
   leaves every shard's COUNT at most CAP, or tries to; what happens when no pass runs is in 2.3.
4. [v2] **Publish.** Store the job words: `job_pass` = `pass` in every row, `job_kind` and
   `job_buf` as the row says (row R leaves these two as they are; a row with job NONE stores
   `job_kind` NONE and leaves `job_buf`). Store the staging header (2.4): `pass`, the row, the
   job, both buffers' `n` and `done` as read in step 2, `left`, the cumulative counts of
   `rs[s]`. `left` is the COUNT the row's
   action left in an open word: 0 after X, S, B2, O1, O2 and after row R on a closed word; CAP
   after a successful CLAMP; COUNT(peek) otherwise. It is the published OPEN (6.2), and it is not
   the peek: the peek of a row that seals is counted in `reserved` already.

[v2] What a job needs, and who may issue it. FIRST(A) by rows S and B2 needs the shard's grant
(room for a whole buffer, 4.2 room rule 3). FIRST(A) by row X needs none: at exit the grant is
forced and what does not fit is counted (6.4). A RESCAN needs `late_ok` (room rule 2; `final`
sets it [v3: except in the second counting pass, which has no scan kernel]). Row R's job needs nothing new: the room of an owed job stays reserved from the pass
that granted its seal (room rule 1), and it runs in the first pass that has a scan kernel. Rows R
and O2 issued their jobs whatever the pass's credit in SYNTHESIS.md; that is repaired here.

[v2] At most one scan job per shard per pass, and nothing is sealed while a FIRST job is owed:
row R stands before every row that seals, row X included, so at exit the owed job runs in one
closing pass and row X closes the shard in the next (6.4). That is why staging holds one buffer
per shard. Closing a **full** open buffer (B2 with c >= CAP) costs the application nothing:
attempts on a full buffer are refused either way. B2 also fires on `hold` >= 2 with a buffer
that is not full; there the closed period costs what the buffer could still have taken.

[v2] Model: every rule of this section is a setting of `c3/v2_runs.py` (C3 lists which rules are
existing switches of `recmc.py` and which are substitutions), except `open` (the model reads the
open buffer from the peeked word), `ep[b]` and `epoch` (not in the state), and row X's "NONE when
`n[A]` = 0" (the model issues FIRST over zero slots, which takes nothing). [v3] Also not a
setting of the model: room rule 3's "a shard with an owed FIRST job is not granted" (the model
may grant it; harmless, because row R stands first and issues no seal).

### 4.4 The scan kernel (`T` threads, strided) [the take is this synthesis's own]

[v2] Thread t handles the global slot indices g = t, t + T, t + 2T, ... below `NSH * CAP`, with
s = g / CAP and i = g mod CAP. `T` and the geometry are launch constants, so each slot has exactly
one scan thread per kernel whatever any thread reads from memory. The thread reads the job words
of `rs[s]` with `ld.relaxed.gpu` (written by the switch kernel earlier on the same stream; no scan
thread writes them). The thread whose indices include (s, 0) first stores `scan_pass[s]` = this
pass with `st.relaxed.gpu`, **before any test and whatever the job is** (a word no scan thread
reads; a store placed behind the test `i < n` would leave an empty job looking unrun for ever).
A job is run only if `job_pass` equals this kernel's pass number (it always does when the switch
kernel of the same pass ran; a stale job word can then never be taken for a current one). Job
NONE, a `job_pass` of another pass, or i >= `n[job_buf]`: next index. Otherwise, with
b = `job_buf` and L = `lap[b]` & 15:

[v2] The code is as in SYNTHESIS.md with two additions: the `red` on `taken[s]` beside the one on
`done[s][b]`, and the forms of the two counters spelled.

```
x = ld.acquire.gpu.global.u64 [slot(s, b, i)]                 // the commit word
if x == (1<<63 | L<<44 | w<<32 | i) with 1 <= w <= S/8:       // committed in this lap
      copy w payload words: ld.global.u64 from the slot, plain store to staging.pay[s][i]
      y = atom.relaxed.gpu.global.cas.b64 [slot], x, 0        // the take
      if y == x:  staging.tag[s][i] = x
                  red.relaxed.gpu.global.add.u64 [done[s][b]], 1
                  red.relaxed.gpu.global.add.u64 [taken[s]], 1         // cumulative, never reset (6.2)
      else:       staging.tag[s][i] = 0;  red ... [TAKE_FAULT], 1          // must stay 0
elif x == 0:      staging.tag[s][i] = 0                       // not committed yet, or taken earlier: never wait
elif bit 63 of x is set and its LAP field differs from L:
                  staging.tag[s][i] = 0;  red ... [CHAIN_FAULT], 1         // must stay 0 (5.4)
else:             staging.tag[s][i] = 0;  red ... [TAG_MISMATCH], 1        // must stay 0
```

[v2] A FIRST job and a RESCAN job run the same code; they differ only in how the CPU frames what
was taken. A commit word with `w` = 0 cannot occur: a call with size 0 is refused at patch time
(3.1).

The take is a relaxed compare-and-swap (a compiled form: 187 occurrences in shipped and built
text [v2b: recounted; SYNTHESIS.md had 176]): the edge to the next lap does not start at the
take but runs through this thread's program order to the end of the kernel (5.3), so no release is
needed here; what the
take needs is read-modify-write atomicity, so that a slot can be taken at most once per lap (5.4).

### 4.5 Reserved, uncommitted slots; reuse; a writer that never commits

- The reader **skips** an uncommitted slot and delivers everything else of the buffer in the same
  pass: commits are unordered, as in LTTng (`F/external.md` section 4), so a stalled lane holds
  back only its own record. In-order publication is not used (rejected, R.1).
- [v2] The buffer stays RETIRED while `done < n`. A pass whose late mask holds the shard rescans
  it (all `n` commit words: work proportional to the buffer, only while it is blocked); the
  record arrives in a LATE frame with its epoch and index. When a pending buffer is **due**: in
  every pass that an uncovered application synchronize triggered and in every pass that grants
  its shard a seal (4.2 room rule 3); on the timer, 2 ms after its
  last rescan, and after each rescan that took nothing twice as long as before, up to the 200 ms
  idle period; a take sets the interval back to 2 ms. The back-off is a setting of cost, not of
  correctness (a rescan is correct at any time), and it bounds what one slot that never commits
  costs an otherwise idle process: one two-kernel pass per 200 ms instead of one per 2 ms.
- **Reuse.** A buffer is offered again only by SWITCH or REOPEN, only when FREE, and FREE only
  when `done == n` [this synthesis's own form of the quiet test]: the take of every slot reserved
  in its last lap succeeded. Nothing is reset under live writers and no plain store ever touches
  a reservation word.
- [v2] **Meanwhile** the shard runs on its other buffer. When that one is full, or after two held
  passes, it is closed, scanned, and reopened in the following pass (B2, then O1), and every
  attempt that meets the closed word is counted (CLOSED row, `closed_cur`). With `hold` cleared
  at the close (4.3) the cycle is B1, B2, O1 when the open buffer fills in two pass periods and
  B1, B1, B2, O1 when it does not: the shard is closed for one pass period out of every three or
  four; under a load that fills the buffer within one pass period it is B2, O1: one out of two
  [computed from rows B1, B2, O1; the steady cycles printed by `c3/v2_runs.py` are `kept/B1
  kept/B2 CLOSED/O1`, and 4, 3 and 6 closed periods out of 12 in its scripted cycle]. As
  SYNTHESIS.md printed the table (`hold` cleared by row S only) it was one out of two in every
  case after the first cycle. This is `switched-buffers`' cycle; it answers the correctness
  judge's break against `consumer-first`, where one stalled lane stopped a whole producer.
- [v2] **A lane that never commits** (its kernel was torn down between W2 and W4) keeps its buffer
  RETIRED for the life of the process; a second such lane in the other buffer closes the shard
  for good (SHARDS_CLOSED, every attempt DROP_CLOSED). No slot is ever reclaimed while the
  process lives (decision 9): the only documented proofs that a writer is done are its commit
  word and the end of its kernel, and the agent cannot tie a slot to a kernel; reclaiming needs
  a commit by compare-and-swap and a quarantine (11.2). What one such slot does besides, stated
  in full:
  1. [v2] *Kept share.* The shard runs the cycle above for good; with `NSH` = 1 that is the whole
     producer.
  2. [v2] *Completeness signal.* A pass with an untaken slot in a RETIRED buffer is not complete
     (PS6), so SYNCS_COVERED stops and INCOMPLETE_PASSES grows with every pass, unless the slot
     is classified stuck (next bullet).
  3. [v2] *Self-check and identity.* Not affected in this revision: the self-check runs at every
     consumed pass whose scan ran and the identity is exact at every quiet pass, complete or not
     (6.2). In SYNTHESIS.md both were tied to complete passes and stopped with them.
  4. [v2] *Cadence.* The pending buffer is rescanned at the backed-off interval above. Every
     application synchronize stays uncovered and triggers a pass (at most one per 2 ms) for as
     long as the application synchronizes [v3: while that pass would have a scan kernel; when it
     would not, the trigger only makes the agent read `cons_pos`, 4.1]; an idle application
     costs one pass per 200 ms.
  5. [v2] *PENDING* stays at least 1 and the slot is LOST_PENDING_AT_EXIT at exit. [v3] It does
     not hold the exit's closing passes to the deadline: they end after one round of rescans
     that takes nothing (6.4).
- [v2] **A stuck slot** is the operational definition that makes STUCK_SLOTS computable and lets
  SYNCS_COVERED move again. The hook keeps, beside its count of all application synchronizes
  (one counter for the five replaced functions today, [verified]
  `P/attach/nv_attach_impl/probed_launch_activity.hpp:68-77`), two marks for the context
  synchronizes among them (`cuCtxSynchronize`, `cuCtxSynchronize_v2`, `F/delivery.md` a3):
  `ctx_begun`, incremented when such a call is entered, and `ctx_done`, the largest `ctx_begun`
  value, taken at entry, of a call that has returned success. When the agent consumes the pass
  that sealed buffer b it stores `mark[b]` = `ctx_begun`. A slot of b is **stuck** when a rescan
  of b finds it uncommitted in a pass whose PS2 read `ctx_done` > `mark[b]`. STUCK_SLOTS is the
  number of such slots (a gauge; a stuck slot that commits after all is taken, delivered LATE,
  and leaves the count).
  - [v2] Why such a slot is taken to be dead [reading]: a context synchronize that began after the
    sealing pass was consumed began after the slot's kernel was running; "Synchronizing a CUDA
    device or context behaves as if synchronizing all streams in the context" (P51), so when it
    returns that kernel has ended (P50, P48) and its lane has executed W4 or never will, and a
    rescan enqueued after the return cannot miss an executed W4 (P49, P70). The readings: the
    driver's `cuCtxSynchronize` for the runtime call the text names; the hook's two marks are
    CPU-side orderings, not NVIDIA guarantees (`F/basis.md` step 4, last paragraph); a kernel
    whose threads already ran is among the tasks a later synchronize waits for.
  - [v2] What rests on it: only which passes count as complete, and the timer conditions. Nothing is
    reclaimed and no storage is reused on it, so the protocol's safety does not use the reading.
  - [v2] SYNCS_COVERED stays sound even if a slot is classified wrongly [inferred]: PS6 passes over a
    stuck slot only if the covering pass itself rescanned its buffer. If the slot's lane
    belonged to a kernel the covered synchronize waited for, its W4 precedes that scan's acquire
    in causality order (P48, P50, the count read in PS2 before the enqueue of PS3, P49), the
    acquire must return it (P70), and the slot is taken in that pass: it is not pending. A slot
    can therefore be passed over only if the covered synchronize did not wait for its lane.
  - [v2] What it does not give: if the application never calls a context synchronize, nothing is ever
    classified and items 2 and 4 above hold for the life of the process. Which of the five
    functions llama-bench's 859 and 9,749 synchronize calls are is not recorded
    (`F/delivery.md` a3 gives the sum); C7 now counts them by function.
  - [v2] With a stuck slot in the other buffer, a complete pass needs row E on that shard (the open
    word idle at the peek), so SYNCS_COVERED moves at quiet moments, not under continuous load;
    after the last synchronize of a run the rows B1, B1, B2, O1, E reach it in five passes.
  - [v2] With a slot that never commits in **each** buffer the shard is closed for good, and a
    closed shard never lets a pass be complete (PS6): SYNCS_COVERED then stops for the life of
    the process whether or not the two slots are classified stuck. Every attempt on that shard
    is counted DROP_CLOSED and SHARDS_CLOSED shows it.

### 4.6 Where staging lives: one rule, decided by a board fact

- If `cuMemAllocHost`'s host pointer equals the device pointer on this board (D5 says "always
  equal" under unified addressing; D6 says the pointers differ for registered memory where an
  attribute is 0, as on the Orin; which holds here is unrecorded, `F/basis.md` step 6): **pinned
  staging written by the scan kernel**, read by the agent after the query. Same address on both
  sides; no alias question; the pattern of 1531-1533 (`MM:1296-1304`) and the buildability
  judge's choice.
- If they differ: **staging in device memory, then `cuMemcpyDtoHAsync` enqueued after the scan
  kernel on the agent's own stream** (from `lane-slot-owned`). A copy ordered after its writer's
  completion is class D (C5 table row 5, `R/step0b-checks-20261116/README.md`, as cited by the
  correctness judge), where a kernel store read through another address rests on P53 and the
  guide's example. It adds one staging size to the device (2.6).
- [v2] C4 measures both. The rule is not overridden by cost in either direction: where the
  pointers are equal, pinned staging has no alias question and the device variant would add the
  copy-task reading of 5.3 link (b); where they differ, pinned staging would add the alias
  reading. (SYNTHESIS.md let cost override the rule "in favour of the device variant (fewer
  readings)"; in the only case where that override could act, equal pointers, the device variant
  has more readings, not fewer.) C4's two cells remain as the price of whichever the board fact
  selects.

### 4.7 The budget (A7)

[v2b] Three first-class parameters with defaults: `E` (records per buffer; at most `E` records leave
the device per pass), the pass period (2 ms), `Q` (how far the consumer may fall behind).

```
delivered records per second = min( attempt rate,
                                    E / max(period, completion time of a pass, 4 x PASS_WORK_NS),
                                    what the consumer frees )
```

[v2b] The middle term is the device budget. SYNTHESIS.md wrote it as "`E` x completed passes per
second" and computed `E` / 2 ms, which left out two rules of the design itself: no pass is
enqueued behind an unfinished one (PS0), and no pass starts earlier than 4 times the previous
pass's own CPU work (the guard of 4.1). `E` / 2 ms, 16.4M records/s at the default floor and
32.8M/s at 65,536 [computed], therefore holds **only if a pass completes within the 2 ms period
and PASS_WORK_NS is at most 0.5 ms**. With own work of 0.6 ms the period is 2.4 ms and the
default budget 13.7M/s; with 1.0 ms it is 4 ms and 8.2M/s; with a completion time of 8 ms,
4.1M/s [computed, FIG-3; v3: FIG-3 labels that row "own work or completion 2.0 ms x 4", which
multiplies a completion time by 4 against the formula above; FIG-16 relabels it "own work
2.0 ms, or a completion time of 8 ms"]. Whether passes complete every 2 ms inside tg128 is unmeasured (C4).
PASS_WORK_NS is unmeasured too. [estimate, FIG-3: two launch calls at 8-100 us each
(`F/delivery.md` b5: 8-80 us with the GPU free, 54-100 us behind application kernels) plus the
CPU walk and copy of tags and payload at the 5.2-5.9 GB/s of the existing copy loop (same
place)]: 0.15-0.35 ms for a full buffer at the default floor with 16-B records, so the guard is
expected not to bind there; 0.28-0.50 ms at `E` = 65,536, at the edge; 0.37-0.60 ms at the
default floor with 56-B records, where the period would stretch to as much as 2.4 ms. C4 has a
rule on the measured value. [v3] These three figures are for pinned staging (two enqueue
calls). With device staging the copy is a third enqueue (PS3), at the same 8-100 us: 0.16-0.45,
0.29-0.60 and 0.38-0.70 ms [estimate, FIG-15], so at `E` = 65,536 the upper end passes the
0.5 ms condition and the period stretches to as much as 2.4 ms. Branch (i) of section 8 and
A4 (1) assume pinned staging; which variant the board selects is C2's board fact (4.6).

[v2b] What does not fit stays on the device and becomes counted refusals there; the application
pays the dropped-attempt price, never a wait. One pass costs the agent two launches and one
stream wait; today's one-kernel deliveries take 113-196 us with the GPU free and 565-682 us
behind application kernels (`F/delivery.md` b5), and the cost of a pass that moves records was
never measured (`F/delivery.md` gap 1).

[v2b] `E` is both the memory and the budget per pass. The reader-side judge asked, from
`chunk-pool`, for "a bytes-per-pass budget apart from the buffer size". It is not in stage one:
a pass that took less than a sealed buffer would leave that buffer partly scanned, which turns
the pending-buffer cycle of 4.5 (rows B1, B2) into the normal case. It is on the later list
(11.2), to be taken up if C4 shows that the CPU work of a full buffer is what stretches the
period.

---

## 5 Memory-model argument

Status of each step is given as the judges used it: documented (the quoted clause says it),
[inferred] (a composition of quoted clauses), [reading]. Nothing in the GPU-side protocol uses a
`membar` as a release or a fence as an acquire (P85).

[v2] The classes below are those the memory-model reviewer assigned after reading chapter 8 of
the PTX ISA in full; where SYNTHESIS.md had a more generous tag the row says so. His verdict on
this lens: no interleaving found that loses, tears, duplicates or reuses a slot early when links
(a) and (b) of 5.3 hold, and both links accepted on the text. I re-opened the lines the changed
rows rest on (P6, P26, P40, P47-P50, P64-P66, P68-P70, P92 and the `atom` syntax at
`T/ptx-isa.txt` L26537-26551); I did not run the assembler.

### 5.1 Conditions every control word meets (`F/basis.md` section 2)

Reservation words, commit words, reader state and counters live in one `cuMemAlloc` block reached
through one device address (`cvta.to.global`, P22, P57); every access is a strong 64-bit
operation with `.gpu` scope (P11, P13, P23); no CPU thread touches the block while kernels run
(the CPU reads staging and the queue only); all forms need sm_70 (P1, P80) and the device text is
compiled for sm_87. One memory synchronization domain is documented below compute capability 9.0
(G9); the count is read at registration and a count other than 1 refuses the type (6.5, C2).

[v2] **A precondition on the whole program.** P26: "The axioms in the memory consistency model do
not apply if a PTX program contains one or more mixed-size data-races." That is a condition on
everything that runs on the GPU in this process, not on the stream's own words. The stream's
words are safe on their own account (every access to a control word is 64-bit and strong; the
payload is read and written in 8-byte words and never raced, by 5.3). A known source of
mixed-size races elsewhere: the JIT turns a plain `u64` access through a map lookup result into
two 32-bit accesses (`R/hash-round1-20261126/README.md:22`, as cited by `F/basis.md` step 2),
and a probe that does this on a 1531 or 1532 value races, with partial overlap, with other
threads' 64-bit atomics on that word. So every guarantee of this section holds **provided no
probe in the process makes a plain 64-bit access through a device-map lookup result, and the
application's own kernels have no mixed-size race**. The routing pass does not check the first
condition in stage one and nothing can check the second; both are stated limits (5.8, 12.1).

### 5.2 Step by step

| step | guarantee used | status |
|---|---|---|
| W1 hint | P63: "Conflicting morally strong operations are performed with single-copy atomicity." The load returns one whole value some operation wrote (P2). Nothing rests on its freshness: either branch ends in a counted outcome | documented |
| W2 reserve | P75: "Atomically loads the original value at location a into destination register d, performs a reduction operation ... and stores the result"; P78 / P27: two atomics are atomic to each other when each scope includes the other; P14: `.gpu` "also includes other kernel grids invoked by the host program on the same compute device". Adds from any kernel on any stream and the reader's exchange are totally ordered on the word | documented; that the returned values are the running sums, hence distinct (buffer, lap, index) within a lap, is [inferred] from P61, P64-P66 as `F/basis.md` step 1 |
| W2 as acquire | P8: "A memory operation with .acquire or .acq_rel qualifier." (acquire operation); P35, P36. It pairs with the reader's last exchange (5.3) | documented |
| W3 payload | P81: a weak store's effects "become visible to other threads only when synchronization is established by other means": W4 and the scan's acquire. One writer per slot per lap from W2. 8-byte words on both sides (P26 cannot apply) | documented |
| W4 commit | P29, P30: `st.release` is "A release operation on M"; P33: it covers "operations occurring in program order before the first instruction in that pattern", this lane's W3. No warp scope is assumed (P16) | documented, no reading |
| [v2] scan acquire | P35, P36 (`ld.acquire`); P46: "A release pattern X synchronizes with an acquire pattern Y, if a write operation in X precedes a read operation in Y in observation order, and the first operation in X and the last operation in Y are morally strong." The payload is read only when the load returned the commit word of this lap and slot. Then W3 -> W4 -> acquire -> payload loads is a causality path and the loads cannot return an older write (P70) | documented for an acquire that read W4's write (the 1533 snapshot's form, `MM:207-209, 275`, `F/basis.md` step 4); that the value read identifies W4's write, because a commit word of one lap and slot is written once, is [inferred] (`F/basis.md` step 3; SYNTHESIS.md had "documented" for the whole row) |
| [v2] take | P75, P78 for `cas`; that it reads the write immediately before its own in the word's coherence order needs P64-P66 together with P68 ("communication order cannot contradict program order", for the same thread's earlier acquire) and P61 (the writes are in coherence order because they are morally strong). It succeeds only on the commit word W4 wrote; afterwards the word is 0 and nothing writes that commit word again in this lap. As a relaxed operation it needs no release: the scan's loads and the take reach the next offer through program order and the end of the kernel (5.3) | atomicity documented; "at most one successful take per slot per lap", and "a take after the same thread's acquire of the commit word cannot fail", are [inferred] (5.4) |
| [v2] seal, close, reopen, harvest | `atom.acq_rel.gpu.global.exch.b64` (P79 `exch`; the syntax admits `.b32`, `.b64`, `.b128` for `.exch`, [verified] `T/ptx-isa.txt` L26537, L26551: the `.u64` SYNTHESIS.md wrote is refused by ptxas, as the reviewer found by running it). P78: atomic against the adds; no add is lost or counted twice (the "FINAL STATE: x == 2" litmus, `F/basis.md` step 1), so the old COUNT is the lap's attempt count. With `.acq_rel` it is a release operation (P9) | count [inferred] as `F/basis.md` step 5; release documented; the form assembles for sm_87 (reviewer's run), its SASS was not read (C2) |
| [v2] CLAMP | `atom.relaxed.gpu.global.cas.b64`: atomic against the adds (P78). It succeeds only on a word whose COUNT is above CAP and leaves COUNT = CAP, after which every add returns an index at or above CAP: it never stands between an offering exchange and an add that gets a slot, so it is in no slot holder's chain (5.3) | atomicity documented |
| [v2] counters | `red` and generic `atom` adds against `ld.relaxed.gpu` loads (the 1531 snapshot's argument, `MM:143-147`). Cumulative | atomicity documented; "a load returns the sum of some prefix of the adds" is [inferred], the same inference as for W2 (SYNTHESIS.md had "documented") |
| [v2] reader state, pass to pass | P48: "Start of a CUDA kernel synchronizes with start of all threads in the kernel. End of all threads in a kernel synchronize with end of the kernel."; P47: "Completion of a task enqueued in a CUDA stream synchronizes with the start of the following task in the same stream"; streams are in-order (G2). In the switch kernel only thread s touches `rs[s]`; in the scan kernel the job words are only read, `done` and `taken` are only added to, `scan_pass` has one writer. For single-writer words the strong forms of 2.4 are uniformity; for **`done[b]` the strong reset is required**: its later writers are `red` operations, a `red` is not a read operation (P6), so the causality axiom (P70, which speaks of a read) does not bind it, and only the atomicity axiom (P64-P66) does, which applies to an atomic and a write that "overlap and are morally strong". With a plain store of 0 nothing in the letter of the model stops the first `red` of the new lap from adding to the last value of the old lap (only P40's "conceptually perform a strong read", a reading), and the buffer would look quiet too early. With `st.relaxed.gpu.global.u64 [done[b]], 0` the reset is morally strong with every later `red` and the count restarts at 0 | documented, given the strong reset; when a task that is not a kernel stands between two reader kernels, see 5.3 link (b) |
| [v2] `done`, `taken` read by the next pass | `ld.relaxed.gpu` in the next switch kernel, after the scan kernel's end (P48, P47, P48): it returns the sum of all the scan's adds | exact read [inferred] through link (b) and the prefix inference above |
| [v2] staging -> agent | P48, then P52: "Returning cudaSuccess from an API to query a CUDA handle, such as a stream or event, behaves the same as return from the matching synchronization API", P50, P53. Relaxed capture mode, never a context synchronize (D3, G15) | documented for the synchronizing thread (C5 claim 8), with two [reading]s shared with 1531-1533: that the driver's `cuStreamQuery` carries the edge the text states for the runtime call (D9), and how a CPU load maps to the model's operations, which no text specifies (`F/basis.md` step 6). The alias question is settled by 4.6 |
| agent -> queue -> tool | release store of `prod_pos`, acquire load in the other process: CPU shared memory, no NVIDIA text (`F/basis.md` step 7; C5 claim 8; X1, X2 as recommended practice). The tool never maps memory the GPU writes | CPU memory model |

### 5.3 The reuse chain

For a slot of buffer b written in lap j by writer X and again in a later lap by writer Y:

```
X: payload stores  ->(program order, P54)->  X: st.release of the commit word
   ->(synchronizes, P46: the scan read the word X wrote)->  scan thread: ld.acquire
   ->(program order)->  scan thread: payload loads, take, add to done[b]
   ->(P48 end of the kernel, P47 stream order, P48 start of threads; any number of passes)->
   switch thread: atom.acq_rel.exch that offers b again                      [a release operation, P9]
   ->(synchronizes, P46, through observation order P43-P45)->
   Y: atom.acq_rel.add on the reservation word                               [an acquire operation, P8]
   ->(program order)->  Y: payload stores, Y: st.release
```

- X's and Y's stores to the slot are then related in causality order, hence in coherence order
  (P61), so they are not a data race (P25); the scan's loads of lap j precede Y's stores, so they
  cannot have read them (P69); a scan that acquired Y's commit cannot read X's payload (P70).
- Each link is a quoted clause; the composition is [inferred]. Its two non-trivial links are the
  ones `switched-buffers` named and the correctness judge put first among the deciding checks:
  **(a)** the exchange's write reaches Y's read "through an optional sequence of atomic
  read-modify-write operations" (P43, P45), the other writers' adds, so the release synchronizes
  with an add that did not read the exchange's value directly (the argument of round two's hash
  precheck, `R/hash-round2-20261127/README.md:9-28`, `F/basis.md` step 5, with reader and writer
  exchanged); **(b)** P48, P47, P48 order an earlier reader kernel's acquires before a later
  reader kernel's exchange. C1 is the review of these two links on the text, with the fallback
  written down for each.
- [v2] The memory-model reviewer's reading of the two links, which C1 now records. **(a)** is a
  literal application: P45 states the recursion for "some atomic operation Z" with no condition
  on Z's qualifier or thread, and P46 then needs only that the exchange's write precedes the
  add's read in observation order and that the two are morally strong, which they are. Every
  operation on a reservation word is an `atom`, never a `red` (which is not a read, P6). Between
  the exchange that offers a buffer and any add that returns an index below CAP there is no
  reader write at all (5.2, CLAMP). **(b)** is literal when the tasks between the two reader
  kernels are kernels, which is the case with pinned staging. With the device-staging copy of
  4.6, or the one `cuMemsetD8Async` the delivery stream carries (`MM:583`, as he read it), a task
  that is not a kernel stands between them, and the chain then also uses "a task's start
  precedes its completion", which chapter 8 states for kernels (P48) and graphs (P92) only. The
  guide supports it: "Memory operations (such as copies) are tracked by the runtime and will
  always complete before the next operation" ([verified] `T/cpg-asynchronous-execution.txt`
  L556, the line of G2). So with device staging link (b) carries one [reading].
- [v2] First use is a [reading]; SYNTHESIS.md gave it no tag. The zeroing and its synchronize
  return precede every launch that can reach the block (P49, P50), as for 1531; but the fill is
  a `cuMemsetD8Async` and the wait is the driver's `cuStreamSynchronize` (`MM:1419-1437`): P50
  names the runtime call (the driver-call reading of `F/basis.md` step 6), and a memset is not a
  thread of the model, so that its bytes are writes ordered before the task's completion is
  stated nowhere ("A copy is not a thread of the model", `F/basis.md` step 6).
  Every reservation word, commit word, reader-state word and counter starts from this fill, and
  the first `red` on a zero-filled counter has no morally strong write before it (the gap of
  the `done` row in 5.2). Shared with 1531-1533. It can be removed, at the price of one more
  kernel: an init kernel that stores every control word with `st.relaxed.gpu` before the address
  is published turns the fill into kernel stores (P48, then the same driver-call reading). That
  is not in stage one (11.2; decision 15).
- [v2] Kernels inside one graph launch are ordered by P92, not by P47: for P47 a whole graph
  launch is one task. 5.5, 5.6 row 8 and A9 use P92 where they speak of kernels of a replay.

### 5.4 Why `done == n` means quiet, and what the lap bits add [this synthesis's own]

- The set of threads allowed to store into buffer b in lap j is exactly the set whose add returned
  (BUF = b, the lap's LAP bits, i < CAP) before the sealing exchange; the exchange closes the set
  and returns its size `n` (5.2 seal). Each member's last operation on the buffer is W4.
- A take succeeds only if the compare-and-swap read the commit word of this lap and this slot
  (lap bits and index are in the compared value). Only the reserver of slot i in lap j writes
  that word, once; the first successful take replaces it by 0; a compare-and-swap reads its
  immediate predecessor in coherence order (P64-P66), so a second take of the same slot in the
  same lap cannot succeed [inferred]. `done[b]` therefore counts distinct slots whose commit was
  acquired, and `done == n` means every member of the set was acquired: by 5.3 every store of
  lap j is causally before the exchange that starts the next lap of b.
- Taking with a plain store and counting on the load would rest the same property on the claim
  that a later scan's acquire cannot return a commit word an earlier scan already consumed (P47,
  P70, P68): the inference the correctness judge found unprotected in `single-ring` ("R4 is an
  unconditional `st.release 0`"). The compare-and-swap makes it a checked property with a counted
  outcome (TAKE_FAULT), and a failed take never raises `done`, so the failure direction is "the
  buffer stays retired", not "the buffer is reused".
- [v2] The lap bits answer the correctness judge's third break against `switched-buffers` ("a
  tag of lap i is bit-identical to lap j's"). `F/basis.md` step 3 asks for "a lap or sequence
  number in the word, or the reuse chain"; this design has both. If the chain of 5.3 had a hole
  and a scan were handed a commit word of an earlier lap, its LAP field would differ (the
  previous lap of the same buffer differs by one in a 4-bit field; an exact repeat needs 16 laps
  of that buffer with the slot's word untouched, and the word is 0 after every take), the slot
  would not be copied, and CHAIN_FAULT would count it.
- [v2] **The limits of the lap bits, stated.** (1) They check the commit word only. A hole in
  the chain permits a second outcome that no fault counter sees: a commit word of the current
  lap over payload words of the previous lap. Without link (a) or (b), lap j's stores and lap
  j+1's stores to one slot are unrelated in coherence order (P62), so the causality axiom (P70)
  does not exclude an old payload word for a scan that acquired the new commit word; the
  compared value (lap, words, index) matches, the take succeeds, and a record with the identity
  of one lap and words of another is delivered with CHAIN_FAULT, TAKE_FAULT, TAG_MISMATCH and
  UNACCOUNTED_MAX all 0. So BRIEF rule 1's "checked at run time with a counted fallback" holds
  for the commit-word half of the chain and **not for the payload half: payload safety rests on
  links (a) and (b) alone, with no check in the field**. C6's harness would see such a record
  (its records carry lap and a check word); a deployed tool cannot. (2) No complete payload
  check exists short of the per-slot claim of C1, which replaces the composed link by a direct
  read (P44). A partial one: the writer plain-stores the commit value into a trailer word of the
  slot before W4 and the scan compares it before the take (8 B more per slot, one more store per
  record [estimate: not priced]); it catches a wholly stale slot, not a single stale word.
  Decision 15 offers both. (3) Under sequentially consistent exploration the protocol never
  depends on the lap bits: with 0 lap bits or without the compare the runs are clean (model
  runs VP3, VM1; the take as a plain store is likewise not told apart there, VM2). Their one
  observable effect so far was to expose the missing `lap[it]++` of row O1 (C3). (4) A LAP
  repeat is harmless: reuse needs FREE, FREE needs `done == n` (model runs VP1, VP2 with 2 lap
  bits).

### 5.5 Overshoot of COUNT [inferred; this synthesis's own; used only for "COUNT does not wrap"]

`consumer-first` bounded the overshoot by a reading of P63 on the freshness of W1, which the
correctness judge rejected (the model orders, it does not time). Two statements that do follow
from quoted clauses:
- A thread whose own add wrote COUNT >= CAP cannot, at a later W1, read anything older than its
  own write (program order is causality order, P54; P70), so one thread overshoots at most once
  per lap.
- [v2] Every thread of a kernel that starts on the same stream after a kernel containing such an
  add completed is causally after it (P48, P47, P48; inside one graph launch P92 along a
  dependency path) and reads COUNT >= CAP at W1 (P70) until the reader acts. So on each stream,
  and on each branch of a graph that no dependency orders against the others, the adds past CAP
  in one lap come from **at most one kernel's threads**: the first kernel there that contains
  an add writing COUNT >= CAP. That kernel need not have been in flight when the buffer filled
  (SYNTHESIS.md said "the kernel in flight"): with two streams, a kernel that starts on stream 2
  after the fill on stream 1 is ordered after nothing that wrote COUNT >= CAP, and each of its
  threads may overshoot once.

[v2b] For llama.cpp that is at most 2^22 against a field of 2^58: its largest launch has
4,194,304 threads ([verified] `R/rec-current-20261128/README.md:218`; the 720,896 SYNTHESIS.md
printed is the largest launch of mul_mat_vec_q, `F/shardload.md` C.4), provided the probed
kernels run on one stream and every two probed kernel nodes of a graph replay lie on one
dependency path (two unordered branches would add their thread counts; not examined). "One
stream" is what the census recorded for the three kernels it covers (stream id 15 for all
three, `F/shardload.md` E.7). Nothing checks it at run time: `lane-slot-owned` proposed a
start-up check, but launches inside graph replays are not hooked, so the agent cannot see
their streams; it is a stated condition, not a checked one. An application that launches every
kernel on a fresh stream gets no bound from this; there the bound is the width (2.3) and the
clamp (4.3). No selection or ownership argument uses any of it: a carry cannot leave the COUNT
field downwards.

### 5.6 Interleavings considered

"Stall" = the thread stands still for 2.5 ms (`R/step0-checks-20261115/README.md:39`, as cited in
`F/basis.md` step 4) or any other time; no bound is documented (G12).

| # | interleaving | outcome |
|---|---|---|
| 1 | writer stalls between W1 and W2; the reader seals, even several times, even back to the same buffer | W2's result is the only authority: a slot of whatever lap is open, or a refusal the word counted |
| 2 | W1 shows full or closed just after a switch | a counted FULL / CLOSED refusal that a fresher view would have avoided |
| 3 | writer stalls between W2 and W3, inside W3, or between W3 and W4; the reader seals and scans | the slot is below `n`, its commit word is 0, the scan leaves a hole; the buffer stays RETIRED; other slots are delivered; after the commit a rescan takes it, LATE |
| 4 | as 3, and the writer never resumes | 4.5 |
| 5 | the exchange lands between two writers' adds, or among one warp's 32 adds | each add is entirely before or after it (P27); each lane's (buffer, lap, index) is its own |
| 6 | two kernels on two streams write through one shard (A5) | all adds are on one word in `.gpu` scope (P14): distinct slots; each lane commits its own. No busy word, no collision class |
| 7 | the scan reads a commit word while its writer is in W4 | 0 or the whole word (P63) |
| [v2] 8 | a committed slot is not yet visible to the acquire (no bound on visibility, `F/basis.md` section 6 item 8) | a hole now, taken later; that "later" comes without an API edge is measured-only behaviour with counted outcomes (PENDING, STUCK_SLOTS), not a guarantee. For kernels a synchronize covered, the API edge (P48, and P92 for kernels inside a graph replay; P50; the hook's count, a CPU-side ordering and not an NVIDIA guarantee; P49) puts W4 before the acquire, which must then return it (P70) |
| 9 | the scan runs while later application kernels write | they write the other buffer or are refused; the retired buffer receives only W3/W4 of slots reserved before the seal |
| [v2] 10 | the CPU side gives up waiting for a pass | in flight; no new pass and no other task on the stream; staging read once, later (4.2 PS0) |
| [v2] 11 | switch kernel enqueued, scan kernel not | a FIRST job is owed: row R before any other row, no seal, the same job again with this pass's number (4.3); a RESCAN job is forgotten and issued anew later. Two scan launch errors in a row: READER_STATE = failed (4.2 PS4) |
| [v2] 11a | with device staging: both kernels enqueued, the copy not | the pass stays in flight and only the copy is enqueued again (4.2 PS4); never treated as "nothing happened" |
| 12 | timer thread and an in-call delivery at once | `run_mutex`, the in-flight mark, one in-order stream (G2) |
| 13 | the reader kernels wait behind a long application kernel, or never run beside one (G1, G3) | no seal meanwhile; buffers fill; counted refusals. Nothing depends on the reader's timing for correctness |
| [v2] 14 | the consumer stops, or was never started, for any length of time | no grants; rows H and B1 with their CLAMP; counters-only passes at the counters' cadence keep the status words current; at most one unread LOSS frame at the end of the queue; FINAL_RESERVE untouched (4.2 room rules, 7.5) |
| 15 | `%smid` changes between W0 and later steps (P89) | the shard was chosen once; every later address comes from W2's result |
| 16 | a scan is handed a commit word of an earlier lap | not copied; CHAIN_FAULT (5.4) |
| [v2] 16a | a hole in the chain leaves a commit word of the current lap over payload of an earlier lap | not detectable in the field: delivered with every fault counter 0 (5.4, limit 1). Excluded only by links (a) and (b) |
| 17 | a take fails | TAKE_FAULT; the record is not delivered and `done` is not raised; the buffer stays retired |
| 18 | the owner is killed between a scan and the queue copy | 6.4 |
| 19 | fork | the child owns no delivery state (`MM:459-463`, as cited by two designs); its programs are those of a process without a slot |
| 20 | a second process time-slices the GPU | writers and reader kernels of this context may stand still: covered by 3, 13 |

### 5.7 Wrap of every counter

| word | width | bound |
|---|---|---|
| [v2] COUNT | 58 bits | 2.3, 5.5; a wrap could duplicate slots of the open buffer, never select another buffer. Not lowered while no pass runs (pass in flight, reader failed): there the bound is the width and 5.5 |
| [v2] LAP in the word and in the commit word | 4 bits | written only by the reader; compared only as a run-time check of the commit word (5.4), never for ownership; a repeat after 16 laps of a buffer is harmless |
| [v2] BUF, CLOSED | 1 + 1 bits | written only by the reader |
| `epoch`, `lap[b]`, pass number, counters, status words, `prod_pos`, `cons_pos` | 64 bits | counts of real events |
| index and words in the commit word | 32 + 8 bits | `CAP` < 2^24 (`E` < 2^24), `S` <= 1,024 |
| [v2] `done[b]` | 64 bits | reset to 0 by a strong store at each seal of b (5.2); at most `n[b]` by 5.4 |
| [v2] `taken` | 64 bits | never reset; a count of real takes |

### 5.8 What is not from a document

- [v2] Readings, complete (SYNTHESIS.md listed the first only): (1) the driver's query and
  synchronize carrying the edge the text states for the runtime calls (D9); (2) how a CPU load
  of staging maps to the model's operations (`F/basis.md` step 6); (3) first use: the bytes of a
  memset or copy task as writes ordered before the task's completion (5.3); (4) with device
  staging, or any task that is not a kernel between two reader kernels: that such a task's start
  precedes its completion (5.3 link (b)); (5) the hop from the application's synchronize return
  to the agent's enqueue, through the hook's counter: a CPU-side ordering, used for A9 and 5.6
  row 8 (`F/basis.md` step 4); (6) the stuck-slot classification (4.5), on which nothing but
  the completeness signal and timers rests. All but (4) and (6) are shared with 1531-1533. If
  staging is pinned and the pointers turn out to differ and the device variant is not used, the
  staging read would be a seventh (4.6 removes this case).
- [v2] Inferences: distinct reservation values and exact seal counts from read-modify-write
  atomicity; counter loads as prefix sums; that a commit word's value identifies its one write;
  the reuse chain of 5.3 as a composition; "taken at most once" (5.4); the exact read of `done`
  and `taken` by the next pass; the overshoot bound (5.5); room rule 6 (4.2).
- [v2] Measured-only behaviour, used for performance only or with a counted outcome: the ids
  spreading load; reader kernels running beside application kernels; ptxas possibly folding a
  warp's adds into one atomic (`F/basis.md` section 6 item 14); stalls being rare; **a late
  commit becoming visible to a later rescan without an API edge** (its outcomes are counted:
  PENDING, STUCK_SLOTS, LOST_PENDING_AT_EXIT).
- [v2] Preconditions that are stated and not checked: no mixed-size data race anywhere in the
  process's GPU program (5.1, P26).
- [v2] Not checked at run time: the payload half of the reuse chain (5.4, limit 1).
- Not covered by any text: two processes (each has its own block; they meet only in CPU shared
  memory); a killed process.

---

## 6 Accounting

### 6.1 The identity

Every attempt performs exactly one counting operation, each atomic:

| the attempt ends in | counted by | status word |
|---|---|---|
| W2 with index < CAP on an open word | the reservation word (part of `n` at the seal) | RESERVED |
| W2 with index >= CAP on an open word | the word (overshoot at a seal or a CLAMP) | DROP_FULL_BURST, _CONSUMER or _PENDING |
| [v2] W2 on a closed word | the word (harvested by rows O1, O2 and R) | DROP_CLOSED |
| F1, F2 | `ctr` FULL, `ctr` CLOSED | DROP_FULL_*, DROP_CLOSED |
| [v2] the size check, the alignment check, the trampoline branch, a process without buffers | `ctr` SIZE, ALIGN, UNROUTED, NORING | DROP_SIZE, DROP_ALIGN, DROP_UNROUTED, DROP_NORING |

[v2] The identity, with the level of each line said (SYNTHESIS.md mixed producer words with the
map-level DROP_NORING in one line):

```
per owner of a producer slot (words of 7.2):
ATTEMPTS  = RESERVED + OPEN + DROP_FULL + DROP_CLOSED + DROP_SIZE + DROP_ALIGN + DROP_UNROUTED
DROP_FULL = DROP_FULL_BURST + DROP_FULL_CONSUMER + DROP_FULL_PENDING
RESERVED  = ENQUEUED + PENDING + IN_FLIGHT + DROP_NO_ROOM + DROP_EXIT_QUEUE_FULL + LOST_PENDING_AT_EXIT
per producer slot, over all its owners (the queue outlives them):
QUEUE_RECORDS = CONSUMED + (records still in the queue)          QUEUE_RECORDS = sum of the owners' ENQUEUED
map level, for processes without a slot:
ATTEMPTS_NORING = DROP_NORING + their DROP_SIZE + DROP_ALIGN + DROP_UNROUTED
```

[v2] ATTEMPTS is published as a status word (from `host-payload`): it is the sum of the
right-hand side of its line, each term of which is one exact count or, for OPEN, an exact gauge
(6.2). IN_FLIGHT is different: the records a pass has taken but the CPU has not consumed yet are
known to the reader only as a flag and a bound, and they enter the published RESERVED when that
pass's header is consumed; the third line is therefore exact whenever no pass is in flight.
DROP_NO_ROOM is 0 by room rule 6 and is in the line so that a breach would still add up. A count
that is independent of the design comes from the tool's own counter of return codes (as
`W/proto/rec/pt_rec.bpf.c:133` does, cited by `consumer-first`; not opened by me). "Delivered"
means ENQUEUED: in the queue, which outlives the application.

### 6.2 Where each term is counted and how it reaches the reader

| term | counted by | exactness | reaches the reader |
|---|---|---|---|
| RESERVED | switch thread: `n` of every seal | exact (5.2 seal) | status word, cumulative |
| [v2] OPEN | the switch thread: `left`, the COUNT its row's action left in an open word (4.3 step 4): 0 after X, S, B2, O1, O2 and after R on a closed word; CAP after a successful CLAMP; COUNT(peek) otherwise. Not the peek: SYNTHESIS.md published the peek, and a pass that sealed then counted the lap twice, in RESERVED and in OPEN (model run VC5, every v2 rule but this one: ATT_overstated at depth 6, ID1_complete at depth 11; with `left`, none in any v2 run) | a gauge: the attempts an open word holds that are booked nowhere else, exact at the row's action | status word; becomes RESERVED and overshoot at the next seal or CLAMP |
| [v2] overshoot part of DROP_FULL | switch thread, at the seal or the CLAMP, attributed there by the row (4.3): at row S `over_queue` if row H held the shard since its last seal, else `over_burst`; at row B2 `over_pending`; at row X `over_pending` if the other buffer is pending, else as row S; at a CLAMP `over_queue` in row H and in row B1 without a grant, `over_pending` in row B1 with a grant and in row R | [v2b] exact as a sum. Placed per lap by `overshoot_after` (2.4), which is this part and nothing else; under overload it is the small part of the refusals | status words, LOSS frames, the frame header |
| [v2b] hint part of DROP_FULL (under overload nearly all of it) | `ctr` FULL, split by the agent per pass: the difference since the last pass goes to the reason the shard's row in this pass gives its own overshoot or CLAMP [v3: rows H and B1 without a grant CONSUMER; B1 with a grant, B2 and R PENDING; S and X as their overshoot above; E, O1 and O2 BURST. The second revision had "H: consumer, B1: pending, else burst", which booked a B1 pass without a grant to PENDING although its CLAMP and HELD_PASSES book it to the consumer] | the sum is exact; the split by reason and the placement in the stream are by pass interval, never by lap | status words, LOSS frames; in no data frame |
| [v2] DROP_CLOSED, _SIZE, _ALIGN, _UNROUTED, _NORING | the word while closed; `ctr` rows 1-5 | exact | status words, LOSS frames |
| [v2] ENQUEUED, LATE_RECORDS, QUEUE_RECORDS | agent: taken tags copied into the queue | exact | status words; the frames themselves |
| [v2] PENDING | the agent's own record: `n[b]` of the header less the tags it has copied from b since its seal, over retired buffers; the header's `done[b]` gives the device's view one pass late | exact gauge | status word; 0 when quiet |
| [v2] IN_FLIGHT | a pass enqueued and not yet consumed | a flag and a bound in records (granted shards x `CAP` + the records behind LATE_RESERVE); after READER_STATE = failed the bound is 2 x `NSH` x `CAP`, because the open buffers go on filling and no pass will deliver them (6.4) | PASS_IN_FLIGHT, IN_FLIGHT_BOUND |
| [v2] DROP_NO_ROOM | agent, at PS5: a taken record without room in a live process (room rule 7) | exact; must be 0 | status word, LOSS frames |
| DROP_EXIT_QUEUE_FULL, LOST_PENDING_AT_EXIT | agent, exit passes only (6.4) | exact | status words, STATE frame |
| [v2] CONSUMED | the consumer, after its release store of `cons_pos` | exact while one consumer lives; [v3] a consumer that dies between its two stores leaves it low by the records of that frame for good: the successor does not correct it (7.3; decision 22) | status word written by the consumer |

[v2] Self-check (from `single-ring`; redefined, because as SYNTHESIS.md described it it could
not be computed: `done` is reset at every seal, was not in the staging header, and the header is
written before the scan of its own pass). Each scan thread adds 1 to the cumulative word
`taken[s]` beside its add to `done` (4.4); the switch thread of the next pass copies `taken`
into its staging header. At every consumed pass the agent compares that value, summed over the
shards, with the number of taken tags it copied in all earlier passes. The two travel by
different roads (a device counter and a header against the staging tags and the CPU's walk), so
a staging buffer that was overwritten or never read, a walk that missed tags, or a pass consumed
twice shows as a difference; a wrong take does not (both come from one compare-and-swap result).
The largest difference ever seen is status word UNACCOUNTED_MAX and must be 0; a non-zero value
falsifies the hand-over in the field. It is evaluated at every consumed pass, complete or not,
so a slot that never commits does not switch it off. In the model the check is kind SELFCHECK:
0 in every v2 run, and it fires at depth 12 when the in-flight rule is removed (run VC3). With
`NSH` = 8 the (SM, lane) counters give the per-shard split directly.

[v2] When the words are exact. The first line of the identity is exact after every consumed pass
during which no attempt was counted on the device (a quiet pass), complete or not and whatever
its rows (model kind ID1_quiet, 0 in every v2 run); in particular at any quiescent point: no
application kernel that calls helper 25 running, and one consumed pass launched after the last
one ended, for instance inside a synchronize call with in-call delivery. After a completed exit
delivery it is exact **as of the counting pass's switch kernel**, not later (6.4). Between such
points each word is a true count of a slightly different instant.

[v2] How a tool reads a consistent set. One lookup returns one word, and the agent stores some
forty of them per pass, so two lookups can straddle a pass. The slot's word SEQ is odd while the
agent stores the words of a pass (and while a new owner folds its predecessor's, 6.4) and even
otherwise: a tool reads SEQ, the words it wants, and SEQ again, and retries unless both reads
gave the same even value. DELIVERIES alone cannot serve (it is raised once, after the stores, so
equal values on both sides do not exclude a pass in between). [v3] A kill inside that store
sequence leaves SEQ odd until a new owner of the slot folds it (6.4), possibly for good. So a
tool that reads SEQ odd twice looks up STATE: while STATE is LIVE it retries; with STATE DIED
the set it reads is final and may be torn (each word that of the last consumed pass or of the
pass being stored), and the identity cannot be checked on it; the next owner's fold ends with
SEQ even. A LOSS frame is a consistent set by construction. Neither tells the tool that the application is at a quiescent point; only
STATE = EXITED with EXIT_DELIVERY = 1 or its own knowledge of the application does.

### 6.3 What is kept under loss

[v2b] Between two seals a shard keeps the first `CAP` reservations and refuses the rest (keep the
oldest, drop the new). Under sustained overload (A2, A3) the kept records are therefore **not a
uniform sample**: they are the records reserved first after each seal. A tool that assumes
uniform loss will be wrong; the other policy is a later stage (decision 3).

[v2b] What the stream tells a consumer about the loss, and where it places it. SYNTHESIS.md said
here that `dropped_after` "says how many attempts each lap refused, not which". That is
withdrawn: the field (now `overshoot_after`, 2.4) holds only the attempts that reached the
reservation word past `CAP`, and under overload that is the small part. What exists:

- per pass interval, for the whole producer, by reason: the LOSS frame that follows a pass's
  data frames carries the cumulative words; the difference of two consecutive LOSS frames is
  every refusal counted between the two passes (hint refusals, overshoot, closed), and the
  difference of ATTEMPTS against the records of the data frames between them is what a tool
  needs to rescale. With one shard the producer is the shard. With 8 shards the split by shard
  is not in band (the counters are keyed by SM and could give it; decision 22);
- per lap and shard: `overshoot_after` only;
- the attempts on a closed word (between a close and the reopen) follow their lap in stream
  order and are in DROP_CLOSED, in LOSS frames only.

[v2b] A LOSS frame is written only if the room rule allows it (4.2 rule 5), so in band the loss
of several pass intervals can arrive as one difference; the status words always carry the
current totals. The refusals a LOSS frame reports happened after the records of the data frames
before it were reserved (keep the oldest), which is why it stands after them.

### 6.4 Exit, kill, a pass that never completes, a slot that changes owner

- [v2] **Exit handler ran** (best effort: CUDA calls after `main` are undefined, `MM:889-894`,
  `F/delivery.md` a6). The exit delivery is, in order: (1) a pass still in flight is polled to
  the exit deadline and consumed (PS0). (2) **Closing passes** with `final` (grants forced,
  `late_ok` set): row R first where a FIRST job is owed, then row X closes each open shard, then
  row O2 rescans what is pending; [v3] they are repeated until every shard is closed, no FIRST
  job is owed, and since the last closing pass that took a record every pending buffer has been
  rescanned once without a take (with both buffers of a shard pending row O2 alternates, so
  that round is two passes). The second revision repeated them "until PENDING is 0", which a
  slot that never commits (4.5) never reaches: every such exit ran to the deadline with no time
  left for steps (3) to (5). The closing passes may use the exit deadline up to its last 0.2 s,
  which is kept for steps (3) and (4) [estimate: about 12 times the longest measured 1531
  delivery, 15.9-16.3 ms, FIG-18]; a closing pass still in flight when that share ends is polled
  inside the reserve first (PS0). [v3] Taken records go into the queue within the room the rules
  of 4.2 give them: the records of an owed FIRST job or of a rescan within their buffer's share
  of LATE_RESERVE, the records of row X's FIRST job within `avail`, all outside FINAL_RESERVE;
  the rest are DROP_EXIT_QUEUE_FULL. So a forced grant never takes the room kept for the older,
  pending records (keep the oldest, 6.3). (3) One **counting pass**
  (`final`): row O2 harvests the closed words, the counters are summed once more, and a pending
  buffer is rescanned a last time; slots still pending after it are LOST_PENDING_AT_EXIT. (4)
  [v3] A **second counting pass**, for EXIT_QUIET only: a switch kernel with `final` rows, an
  empty late mask and no scan kernel, so it takes no record (row O2 harvests; a job that a row
  issues stays unrun). The agent compares its counter sums and the COUNTs its harvests found
  with those of the counting pass and sets EXIT_QUIET (next bullet); it publishes nothing else.
  Every other word stays as of the counting pass, and the attempts this pass found are added to
  no word: they belong to the after-exit class of the next bullet, and EXIT_QUIET = 0 says that
  class is not empty. (The second revision left this pass unspecified; as a counting pass with
  every late bit it could take a record already booked in LOST_PENDING_AT_EXIT.) (5) A
  final LOSS frame and a STATE frame (EXITED) go into FINAL_RESERVE (room rule 5), [v3] and
  STATE becomes EXITED; this step is CPU work and waits for no pass.
  EXIT_DELIVERY = 1 only when step 2 ended with every shard closed and no job owed and the
  counting pass was consumed. [v3] When the deadline cuts the sequence: if the counting pass was
  not consumed, nothing after the last consumed closing pass is published, step (5) does not
  run, EXIT_DELIVERY stays 0 and PASS_TIMEOUTS grows; STATE stays LIVE until the process ends,
  the probe below then reports DIED, and the exit is read as a kill. If only the second counting
  pass was not consumed, EXIT_QUIET stays 0.
- [v2] **What EXIT_DELIVERY = 1 does and does not say.** The identity then closes exactly **as
  of the counting pass's switch kernel**. It says nothing about later: if `main` returned while
  application kernels were still queued or running, or another thread keeps launching while the
  handlers run, their probes still execute, meet the closed word, and count on the device (F2
  into `ctr` CLOSED, or W2 on the closed word), and no pass reads the device again. Those
  attempts are all refusals, so no record is lost, but they are in no status word: the same
  declared, unbounded term as after a kill. SYNTHESIS.md said the identity "closes exactly"
  without this limit, against its own A9 ("launches after the last synchronize: best effort").
  The model reaches the class (run V3: 26,149 transitions end an exit with attempts counted
  after the counting pass was launched, 25,786 of them with a published ATTEMPTS below the
  attempts made, none above; [v3] run V3k, with up to 7 further closing passes: 106,933 and
  105,598, none above).
  Evidence that the class is empty, not proof: EXIT_QUIET = 1 is published only if SYNCS_COVERED
  equals SYNCS_AT_EXIT, LAUNCHES_AFTER_LAST_SYNC is 0, and the second counting pass found every
  counter sum and every closed word's COUNT unchanged. It is not proof because graph launches
  are not hooked (99.2% of tg128's kernels, `F/delivery.md` a3) and a kernel may start after the
  second counting pass.
- [v2] **No exit delivery** (kill, `_exit`, crash). The status words are those of the last
  consumed pass, except that a kill between the store of `prod_pos` and the stores of the words
  (PS5) leaves that pass's frames in the queue and not in the words: after a death ENQUEUED and
  RESERVED may be one pass behind the queue. [v3] So may QUEUE_RECORDS, which the agent writes
  with ENQUEUED, and for good: it is never folded or reset, so once the consumer has read the
  dead owner's frames the slot line of 6.1 (QUEUE_RECORDS = CONSUMED + records still in the
  queue) stays low by that pass's records. Declared (decision 22); nothing in the 48-B frame
  lets a new owner recount it. **Who sees the death, and how.** The slot's STATE
  becomes DIED when a reader finds that the owner is gone: the 1533 liveness rule (the claim
  lock is free and its holder is not alive; 1533 claims by OFD locks, released by the kernel at
  exit and kill, [verified] `P/runtime/src/bpf_map/gpu/README.md:168`) with EXIT_DELIVERY = 0.
  That probe runs in three places: in the lookup of the slot's STATE word (the lookup runs in
  the server process, where the lock can be probed, so a tool that only does status lookups
  sees DIED), in every poll call of either symbol (7.3), and when the next agent claims the
  slot. STATE is changed by a compare-and-swap that carries the slot's GENERATION, so a late
  DIED cannot overwrite a new owner's LIVE. [v3] For that the two must be one word: word 6
  holds STATE in bits 1-0 and the slot's GENERATION in bits 63-8 (7.2), and every change of
  STATE is a 64-bit compare-and-swap on it: LIVE to DIED and LIVE to EXITED compare state and
  generation; a claim stores (GENERATION + 1, LIVE) after its fold. A prober whose test found
  owner g dead and whose compare-and-swap comes after the next owner's claim then fails. (As
  the second revision laid the words out, STATE in word 6 and GENERATION in word 37, a
  one-word compare-and-swap could not carry the generation.) The winner of a LIVE to DIED
  compare-and-swap, whichever of the four places it runs in, adds 1 to OWNERS_DIED and
  subtracts 1 from PRODUCERS_LIVE (7.2), so each death is counted once. A slot whose exit
  handler set EXITED is never turned DIED. SYNTHESIS.md had the probe in the batch poll and at
  the next claim only: a lookup-only tool, and stage one if C8 leaves it with the old symbol and
  the status keys, would have read STATE = LIVE and frozen, plausible counts for ever.
  **The identity is then not exact.** Unknown and declared: the attempts after the last consumed
  pass. Its stored part is at most `2 * NSH * CAP` records [inferred: a record is in one device
  slot or in one staging entry; a staged record's slot is empty, and its buffer is not offered
  again before staging is consumed (PS0); 65,536 at the default floor, computed 2 x 32,768.
  SYNTHESIS.md had 3 x, which counted staging and its source buffer twice]; its dropped part has
  **no bound** (a full shard counts refusals at the application's attempt rate). No time window
  is claimed: the reader-side judge struck `single-ring`'s "one scan period" and
  `lane-slot-owned`'s "delivery cadence". In-call delivery shrinks the term to attempts of
  kernels launched after the last synchronize, at that mode's price. **A process without a
  producer slot** has no STATE word; its death shows only as NORING_STARTED above NORING_EXITED
  once no such process runs (2.5).
- [v2] **A pass that fails or never completes in a live process** (the correctness judge's
  accounting hole in `switched-buffers`: records taken into staging and never consumed).
  Declared and bounded with its own words: PASS_IN_FLIGHT, IN_FLIGHT_BOUND, READER_STATE (0
  running; 1 failed query; 2 failed copy enqueue; 3 two scan launch errors in a row; [v3] 4 a
  staging header of another pass, PS5). Those
  records and the seal counts of that pass are in staging only: they are in none of the
  published RESERVED and ENQUEUED, and the reader sees them as a bound, not as a term it can
  sum; no further pass is enqueued; writers go on reserving in the open buffers and then end in
  counted refusals on the device, which reach the reader only if a later pass (the exit one)
  runs. With READER_STATE failed the bound is therefore the kill bound, 2 x `NSH` x `CAP`
  (SYNTHESIS.md's bound covered the failed pass only: a pass that sealed CAP records followed by
  CAP more in the newly opened buffer leaves 2 x CAP undelivered against a published bound of
  CAP). If the process ends in that state the class is the kill class.
- [v2] **A producer slot claimed again.** Every owner, the first included, writes a STATE frame
  (START, pid, GENERATION, how the predecessor ended) before any other frame, and until that
  frame is placed it runs counters-only passes [v3: a START frame is never skipped, room rule
  5; the second revision's rule 5 skipped it while this sentence waited for it]. GENERATION is a count of the slot's owners,
  kept in the slot and never reset; every frame carries its low 12 bits (2.4), so a frame of a
  dead owner that is consumed after the reclaim is still attributed to the right owner, and
  `seq` and `epoch`, which restart with each owner, are ordered within a generation only (7.4).
  With SEQ odd, the new owner **adds** its predecessor's agent-owned cumulative words to the
  [v3: slot's bank of] retired totals (7.2: ATTEMPTS, RESERVED, ENQUEUED, the DROP_ and LOST_ words,
  LATE_RECORDS, PASSES, INCOMPLETE_PASSES, HELD_PASSES, BLOCKED_PASSES, PASS_TIMEOUTS,
  FRAMES_SKIPPED, and the fault words TAKE_FAULT, CHAIN_FAULT, TAG_MISMATCH), takes the maximum
  for UNACCOUNTED_MAX, adds the predecessor's OPEN + PENDING (and its IN_FLIGHT_BOUND if a pass
  was in flight) to [v3, final check: the slot's bank of] LOST_WITH_OWNER when it died (records known to have been on
  the device and never delivered: the known part of the kill term), and then starts its own
  words at zero. [v3] LOST_WITH_OWNER takes, instead, min(OPEN, `NSH` x CAP) + PENDING from
  the dead owner's last published words: OPEN counts attempts, not records (after a failed
  CLAMP `left` can exceed CAP), and IN_FLIGHT_BOUND covers the same records again (the pass in
  flight sealed what OPEN counted and rescanned what PENDING counted). With `NSH` = 1 that is
  exactly the records known to be on the device; with `NSH` = 8 the published OPEN is a sum,
  so it is an upper bound of them (the per-shard `left` died with the owner). Whatever else the
  owner held is the unknown part of the kill term, at most 2 x `NSH` x `CAP` records per death
  with the known part, so OWNERS_DIED x 2 x `NSH` x `CAP` bounds it and no separate word is
  needed [computed, FIG-19].

  [v3] **The fold is idempotent** (as written it was not: an owner killed during its
  fold left its predecessor's words un-zeroed, and the next owner added them again). The
  retired totals are kept per producer slot in two banks of the slot header, with a selector
  word (the bank in use, and the GENERATION whose words were last folded into it) and WORDS_GEN
  (the GENERATION whose counts the owner words hold). A new owner, with SEQ odd: if the
  selector's generation is below WORDS_GEN, it writes into the other bank the bank in use plus
  the owner words (sums, the maximum for UNACCOUNTED_MAX, LOST_WITH_OWNER's known part when
  the owner died), then stores the selector (that bank, WORDS_GEN) with one store; then it
  zeroes the owner words, stores WORDS_GEN = its own GENERATION, and makes SEQ even. A kill
  before the selector store leaves the old bank and the words as they were; a kill after it
  leaves words the next owner zeroes without adding them again. The map-level retired totals of
  7.2 are the sums of the selected banks over the `NP` slots, formed by the lookup.

  The new owner does **not** fold or reset the words that describe the queue, QUEUE_RECORDS
  and CONSUMED: the dead owner's frames stay in the queue and are consumed later. SYNTHESIS.md
  folded "words 7-21", which included the consumer's CONSUMED and the gauges OPEN and PENDING,
  and let the fault words restart at zero, so that with `NP` = 1 every new run of the
  application erased the previous run's falsifier evidence. An unfinished batch of the dead
  owner lies beyond `prod_pos` and is overwritten. All cumulative words in the segment are
  advanced by deltas (from `chunk-pool` and `lane-slot-owned`), so no owner's first pass
  overwrites another's totals (the 1531 behaviour, `F/delivery.md` a7). Before every store of
  `prod_pos` an agent checks that it still holds the claim (PS5).
- [v2b] **The claim, as 1533's code has it** (SYNTHESIS.md wrote "DIED when the claim lock is
  found released" and "claim (open-file-description lock, as 1533's)"; both understate what the
  1533 code does, and a stream slot needs all of it). [verified]
  `P/runtime/src/bpf_map/gpu/nv_gpu_device_hash_map.cpp`: the lock is an open-file-description
  lock on a byte of the segment's file (`:59-63`); **a free lock means a dead owner only if
  `holder_alive()` fails** (`:277-300`: the holder's pid-namespace hint, `kill(pid, 0)`, and
  whether `/proc/<pid>/maps`, or a thread's maps, still maps the segment's file), because a
  host program that closes the description (a `closefrom`) loses the lock while it lives; such
  an owner takes the lock again (`ensure_description`), and a claimer that finds the lock free
  and the holder alive gives it back and does not take over (`:985-1004`); the delivery checks
  `still_holds_claim()` before every delivery and drops the map when it fails (`:1056-1069`,
  called at [verified] `MM:749-762`); a fork handler closes the child's inherited description,
  or the child would keep a dead parent's locks held (`:509-541`). For the stream map: (1)
  STATE becomes DIED only on "lock free **and** holder not alive" with EXIT_DELIVERY = 0;
  without the liveness test a live producer whose description the host closed would be
  reported DIED and its slot claimed again, and two agents would write one single-producer
  queue. (2) `still_holds_claim()` runs in PS5 before the store of `prod_pos`, in every pass:
  that is three system calls per pass (the buildability reviewer's count) where 1533 makes
  them per 20-200 ms delivery ([estimate] 3-15 us per pass; they are inside PASS_WORK_NS and so
  inside the guard of 4.1) [v3: with the checks in PS1 and before the first frame copy, three
  checks per pass: [estimate] 9-45 us]. A pass that
  finds the claim lost publishes nothing and counts CLAIMS_LOST (4.2 PS5). [v3] **That is the
  fourth declared class** (section 1, 12.1 item 9, decision 12). How it arises: a claimer's
  liveness test found the live holder dead (for instance a pid-namespace hint that does not
  match, [verified] `nv_gpu_device_hash_map.cpp:278-282`), took the lock and writes its START
  frame at `prod_pos`. The old agent checks the claim in PS1, before its first frame copy and
  before `prod_pos` (4.2); at the first check that fails it stops, adds 1 to CLAIMS_LOST and
  adds to LOST_WITH_CLAIM the records its pass took plus the sum over shards of min(`left`,
  CAP) plus PENDING, both as this pass leaves them (exact here: the agent still holds each
  shard's `left`, and PENDING after this pass's takes does not count them twice). Its later attempts are counted only on its own device: records bounded by
  2 x `NSH` x `CAP`, drops unbounded, as after a failed reader. What no check closes: a claim
  lost between the check before the copy and the end of the copy, when the new owner writes
  its first frame meanwhile (it does so only after its own first pass's two kernels, but no
  document bounds how long a CPU thread can stand still): then the old agent's copy can
  overwrite the new owner's first frame. Declared with the class; FRAME_GAPS may show it, and
  nothing guarantees that it does; a successor's waiting period would narrow the window and
  is decision 24. (3) The fork handler
  covers the producer bytes and the consumer byte: without it a surviving child would hide a
  kill (STATE stays LIVE, and with `NP` = 1 every later process is DROP_NORING). (4) The
  consumer's claim follows the same rule. The lock code is in an anonymous namespace of the
  1533 file, tied to one map object with one owner byte (the buildability reviewer gives its
  extent as `:21-560`; I opened the parts cited above and `lock_base()` at `:728-735`); it is
  factored into a shared file with `NP` producer bytes and one consumer byte (10.1, 10.5).
- The queue's content stays readable after the producer is gone.

### 6.5 A process without buffers; no device block at all

- **No free producer slot, or the buffer allocation failed:** a counters-only block (2.2, 2.5);
  every attempt is counted (NORING, or SIZE / [v3: ALIGN /] UNROUTED, in the order of 3.1);
  PRODUCERS_NORING counts such processes. [v3] A process whose allocation failed after it took
  a slot's lock gives the lock back first (2.2).
  Its delivery thread registers the map for the counters alone (today the delivery starts only
  when a device copy is registered, `MM:986-996`, found by the buildability judge).
- [v2] **Even the 16,896-B block cannot be allocated, the memory synchronization domain count is
  not 1, or the pre-pass ends early for any other reason:** fail closed, by the only route that
  exists in the code. The runtime pre-pass adds 1 to map-level PRODUCERS_REFUSED (CPU memory in
  the segment) **on every path that leaves `extra_buffer` 0**, once the process is known to have
  a CUDA link and a stream map: not only where an allocation failed, but also where the binding
  guard threw, no context could be obtained, or a per-map exception was caught. The existing
  pre-pass it is built beside returns with a log line only at such places ([verified]
  `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:637-646, 696-700, 708-714`), and a 1534
  pre-pass of the same shape would leave a refusal with PRODUCERS_REFUSED still 0. [v3] That
  description was wrong for its first lines: `:637-646` return with no log line at all, and
  before the CUDA-link test (`:655-675`) ([verified]). So the 1534 pre-pass looks for a stream
  map and a CUDA link first and only then makes the tests that can refuse; the returns before
  that point are those with no map table to search (`manager` null or not the segment's) and
  those of a process with no CUDA link, in which no probe can run. One test of `:637` is the
  direct run: `direct_run` is set for `bpftimetool cuda` ([verified]
  `P/runtime/include/bpf_attach_ctx.hpp:168-174`), where 1533 makes no device copies by design.
  For type 1534 that is decision 23; in the design the direct run is a refusal like the others
  (PRODUCERS_REFUSED, `extra_buffer` 0, the throw rule of 3.1). The routing
  pass throws for a module that calls helper 25 on such a map, or has a helper-25 call it cannot
  tie to a map (3.1), which leaves that fatbin unpatched
  (`P/attach/nv_attach_impl/nv_attach_impl.cpp:1250-1264, 2580-2588`, as read by the
  buildability judge; the late attach path ends the same way, as the buildability reviewer
  read it). There are then no attempts, and a status word, not only a log line, says why.
  Conceded: the throw also leaves the probes of that fatbin on other maps unattached.
- [v2b] **A tool's module left unprobed although the pre-pass succeeded.** "The pass never
  throws" (3.1) is a statement about the helper-25 block only. Other routes in the attach code
  leave a fatbin unpatched with a log line and nothing else, and PRODUCERS_REFUSED cannot show
  them, because the pre-pass that writes it had succeeded: the reader would see a live producer
  with ATTEMPTS 0. The routes ([verified] at the lines given, in
  `P/attach/nv_attach_impl/nv_attach_impl.cpp`): (1) once a stream map switches the routing
  pass on for a tool that had only a 1527 map (`:1054-1055`), every probe function of the tool
  passes through the pass's other checks, and any throw there ends in "PTX passes failed" and
  the fatbin is returned unpatched (`:1250-1264`; the throw sites, `RT:42, 85, 529, 596, 630,
  637, 1313, 1452, 1461, 1845`, are the buildability reviewer's list); (2) a per-kernel pass
  that fails or whose output cannot be parsed returns from its task with a log line and
  without recording an error (`:1188-1196`, `:1218-1226`); (3) the patched image is refused:
  ptxas, `cuLibraryLoadData` (`:2594-2598`), or the trampoline globals cannot be set
  (`:2600-2606`); (4) the late paths (`:2089-2100`, and the listener wrapper in
  `nv_attach_impl_frida_setup.cpp`, as the reviewer read it). None was triggered by a surveyed
  tool. **Repair:** the attach side reports every such event to the runtime through a listener
  of the kind that already exists for application synchronizes (`set_sync_listener`,
  [verified] `P/attach/nv_attach_impl/probed_launch_activity.hpp:68-93`): a function pointer the
  runtime sets, called at each "its kernels run unpatched" site (`:2097, 2584, 2596, 2603`), at
  the two silent returns of (2), and from the late listener wrapper. The runtime's function
  adds 1 to the map-level word FATBINS_UNPATCHED of every stream map of the process (CPU
  shared memory; no device block and no delivery thread is needed). The word counts fatbins,
  not attempts: an unpatched fatbin makes no attempt. [v3] As written it would not have
  counted fatbins. (a) The late path retries: `try_loading_ptxs` throws "PTX passes failed"
  and sets `ptx_loaded` only on success ([verified]
  `P/attach/nv_attach_impl/nv_attach_fatbin_record.cpp:259-270, 353`), and it is called at
  every `__cudaRegisterFunction` and `__cudaRegisterVar` (`nv_attach_impl_frida_setup.cpp:320,
  354`), whose wrapper catches each throw (`:420-434`), so the wrapper would report one fatbin
  once per registered symbol. (b) The silent returns of (2), turned into recorded errors by
  10.1, then also reach `:2584`, so a direct call there as well counts one fatbin twice. So:
  each `fatbin_record` carries one flag, "reported unpatched"; the listener is called with the
  record and reports it only while the flag is clear, and sets it. The silent returns of (2)
  become recorded errors only, with no listener call of their own. The listener is set before
  the attach side handles its first fatbin (when the existing synchronize listener is set was
  not opened in this round, so that order is a requirement on the build, tested there). It also counts a fatbin that had no
  helper-25 call on a stream map; the attach side cannot tell at that point. So "module-scope
  counter" stays rejected (next bullet), and one listener is the whole registry.
- The module-scope counter of `chunk-pool` and `host-payload` is not used: it needs a registry
  from the attach side to the runtime that does not exist (R.1).

---

## 7 CPU view

### 7.1 What a tool can call, and what each path can carry

| path | what the loader writes | loss channel | basis of its rate | stage |
|---|---|---|---|---|
| status lookups | `bpf_map_lookup_elem(fd, &key, buf)` | is the loss channel | not rate-bound | one |
| [v2b] batch poll | `dlsym` of `bpftime_syscall_server__poll_gpu_stream`, a loop | in-band LOSS and STATE batches, `overshoot_after` per lap, plus the status keys | unmeasured (C8). Today's per-record callback on 1527, a different walk (every ring header), as a guide [estimate]: 43.6M 16-B records/s with the GPU idle; **at least** 19M/s under tg128: that is what the slowed application produced in a run in which the consumer delivered every record (15,711,207,424 delivered, 0 dropped, in 802-844 s; each poll also walked 720,896 ring headers), so it is a lower bound of the consumer's capacity under load and not the capacity ([verified] `R/rec-current-20261128/README.md:166, 210, 250-251`, `analysis-llama.txt` tg section) | one, without condition |
| [v2b] old poll symbol as a shim | a loader that takes the map by name runs unchanged (`kernelretsnoop.c:89-111`, [verified]); the harness's `pt_loader_rec.c` does not: it looks for map type 1527 ([verified] `W/proto/rec/pt_loader_rec.c:35, 268`) and needs that one line changed (7.3; decision 6) | **none in the callback.** The shim logs a warning in the tool's process when a DROP word advanced or a producer changed state, as today's 1527 poll does; a loader that makes no status lookups sees records and that log line (7.3) | unmeasured (C8) [estimate: of the order of today's figures] | one |
| libbpf `perf_buffer` | unmodified `perf_buffer__new` / `perf_buffer__poll` | `lost_cb(ctx, cpu, cnt)`: one number, no reason | existing per-record producer entry point 396 ns through a uprobe helper = 2.5M/s [computed in `F/consumers.md` 1.7] | later |
| [v2b] libbpf `ring_buffer`; records pulled through `bpf()` | | none; about 7M 40-B records/s (7.18M and 6.72M, [verified] `R/step0-checks-20261115/README.md:103`; the table rows are at `e6-drain/README.md:134-135`, where SYNTHESIS.md cited the method section `:28-42`) | | not planned |

### 7.2 Status keys (standard `bpf()` API)

[v2b] `bpf_map_lookup_elem(fd, &key, value)` on the stream map writes exactly `value_size` bytes: the
status word in the first 8, zeros after (the syscall copies `value_size` bytes whatever the
caller passes, `P/runtime/syscall-server/syscall_context.cpp:969-970`, opened by the author of
SYNTHESIS.md and confirmed by two reviewers, so a tool must
pass a value-sized buffer; `chunk-pool`'s and `single-ring`'s `&u64` would overrun for records
above 8 B). **The words are stored as 8-byte words**, 64 per producer slot and 64 for the map,
inside the 4,096-B headers of 2.4; `elem_lookup` copies the word into a per-thread buffer of
`value_size` bytes, zero-filled, and returns that (a per-thread buffer "for a lookup result
in the syscall layout" exists and is what the per-CPU array's lookup uses, [verified]
`P/runtime/src/bpf_map/map_common_def.hpp:206-214`, used at
`P/runtime/src/bpf_map/userspace/per_cpu_array_map.cpp:196`). SYNTHESIS.md said "the 1531
form, `MM:101-110`"; that form stores every status word in a slot one whole value wide
([verified] `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:126-134`, `MM:92-94`), which for
the stream map would be 4,096 B per slot header at `S` = 64 and 65,536 B at kernelretsnoop's
`S` = 1,024 (1.06 MiB at `NP` = 16 with the map level [computed, FIG-9]): it fits neither the
headers of 2.4 nor any term of 2.6.
`key = 0x40000000 + 256 * p + w` for producer slot p; `key = 0x7FFF0000 + w` for the map-level
words. Keys below 0x40000000 return ENOENT and are **reserved**: a later perf presentation binds
perf fds with updates on keys 0-5 (`F/consumers.md` 1.3), and the reader-side judge found that
`consumer-first`'s status keys 0-5 collided with them. Update, delete and next-key return EPERM
or ENOTSUP in stage one.

[v2] The table keeps the numbers of SYNTHESIS.md and adds 40-47. The lookup of word 6 (STATE)
also probes the owner's claim (6.4). After the table: what kind of word each is, who writes it
and when, for the words SYNTHESIS.md used without defining them.

| w | producer word | w | producer word |
|---:|---|---:|---|
| 0-5 | DELIVERIES, EXIT_DELIVERY, OWNER_PID, SYNCS_COVERED, SYNCS_AT_EXIT, LAUNCHES_AFTER_LAST_SYNC (as 1531, `P/runtime/src/bpf_map/gpu/nv_gpu_model_maps.hpp:46-70`) | 22 | PASSES |
| [v2] 6 | STATE: 0 free, 1 live, 2 exited, 3 died (a failed reader is word 30, not a state of the slot). [v3] Bits 1-0 hold the state and bits 63-8 the slot's GENERATION, so that one compare-and-swap carries both (6.4); a lookup returns the whole word | 23 | INCOMPLETE_PASSES |
| 7 | ATTEMPTS | 24 | HELD_PASSES |
| 8 | RESERVED | 25 | BLOCKED_PASSES |
| 9 | ENQUEUED | 26 | SHARDS_CLOSED (gauge) |
| [v2] 10 | CONSUMED (of the slot, not of an owner) | 27 | STUCK_SLOTS (gauge, 4.5: pending slots still uncommitted after a context synchronize that began after their buffer's sealing pass was consumed) |
| 11 | OPEN (gauge) | 28 | PASS_IN_FLIGHT (flag) |
| 12 | PENDING (gauge) | 29 | PASS_TIMEOUTS |
| 13 | DROP_FULL_BURST | 30 | READER_STATE |
| 14 | DROP_FULL_CONSUMER | 31 | TAKE_FAULT (must be 0) |
| 15 | DROP_FULL_PENDING | 32 | CHAIN_FAULT (must be 0) |
| 16 | DROP_CLOSED | 33 | TAG_MISMATCH (must be 0) |
| 17 | DROP_SIZE | 34 | UNACCOUNTED_MAX (must be 0) |
| 18 | DROP_UNROUTED | 35 | LAST_PASS_NS |
| 19 | DROP_EXIT_QUEUE_FULL | 36 | QUEUE_USED |
| 20 | LOST_PENDING_AT_EXIT | 37 | GENERATION |
| 21 | LATE_RECORDS | 38 | GEOMETRY (`S`, `NSH`, `CAP`, `E`, `QB` packed) |
| [v2] | | 39 | IN_FLIGHT_BOUND (records, while word 28 is set or word 30 is not 0) |
| [v2] 40 | DROP_ALIGN | 44 | FRAMES_SKIPPED |
| [v2] 41 | DROP_NO_ROOM (must be 0) | 45 | PASS_WORK_NS |
| [v2] 42 | SEQ (odd while the words are being stored) | 46 | CTX_SYNCS |
| [v2] 43 | EXIT_QUIET (flag) | 47 | QUEUE_RECORDS (of the slot) |
| [v2b] 48 | FRAME_GAPS (of the slot; written by the consumer; must be 0) | | |

| word | kind | written by, when; values |
|---|---|---|
| [v2] 7-9, 13-25, 29, 40, 41, 44 | cumulative, of one owner | the agent at PS5, by differences of the header's cumulative counts and of its own counts; folded into [v3, final check: the slot's bank of] retired totals when the slot gets a new owner (6.4); the lookup sums the banks |
| [v2] 31-33 TAKE_FAULT, CHAIN_FAULT, TAG_MISMATCH | cumulative, of one owner; must be 0 | the agent, from the staging fault counts; folded as sums at succession, never reset to hide a fault |
| [v2] 34 UNACCOUNTED_MAX | a maximum; must be 0 | the agent at every consumed pass (6.2); [v3, final check] the slot's bank keeps the maximum over its owners and the lookup takes the maximum over banks |
| [v2] 10 CONSUMED, 47 QUEUE_RECORDS | cumulative, of the slot and its queue; never reset, never folded | CONSUMED by the consumer; QUEUE_RECORDS by the agent with ENQUEUED |
| [v2b] 48 FRAME_GAPS | cumulative, of the slot; must be 0; never reset, never folded | the consumer, in either poll: a frame whose `seq` is not its predecessor's plus 1 within one GENERATION (the first frame after the consumer took the claim is the baseline). A value above 0 means a frame was overwritten or skipped in the queue: it falsifies the room rules (12.1 item 16) from the reader's side |
| [v2] 11 OPEN, 12 PENDING, 26 SHARDS_CLOSED, 27 STUCK_SLOTS, 36 QUEUE_USED, 39 IN_FLIGHT_BOUND | gauges | the agent at PS5 (39 also at PS4) |
| [v2] 1 EXIT_DELIVERY, 28 PASS_IN_FLIGHT, 43 EXIT_QUIET | flags | the agent (6.4, PS4) |
| [v2] 22 PASSES | cumulative | every pass whose switch kernel was enqueued |
| [v2] 23 INCOMPLETE_PASSES | cumulative | every consumed pass that is not complete (PS6) |
| [v2] 24 HELD_PASSES | cumulative | every consumed pass in which some shard's row was H, or B1 without a grant: the queue had no room for it |
| [v2] 25 BLOCKED_PASSES | cumulative | every consumed pass in which some shard's row was B1 with a grant, B2, O1 or O2: a pending slot in the other buffer changed what the shard could do |
| [v2] 29 PASS_TIMEOUTS | cumulative | an in-call or exit deadline that ended with the pass in flight or the mutex not obtained (PS0) |
| [v2] 30 READER_STATE | state | 0 running; 1 failed query; 2 failed copy enqueue; 3 two scan launch errors in a row (PS4); [v3] 4 a staging header of another pass (PS5; must not occur). Not 0: no further pass |
| [v2] 35 LAST_PASS_NS | a time stamp | CLOCK_MONOTONIC at the last consumed pass (a tool that sees it stand still while STATE is live knows the reader is not running) |
| [v2] 37 GENERATION | a count of the slot's owners | the claim; never reset; its low 12 bits are in every frame |
| [v2] 42 SEQ | sequence | odd while the agent stores words (PS5, the fold of 6.4), even otherwise (6.2) |
| [v2] 44 FRAMES_SKIPPED | cumulative | a LOSS or [v3: EXITED] frame that found no room even in FINAL_RESERVE (room rule 5; a START frame is never skipped) |
| [v2] 45 PASS_WORK_NS | a duration | CPU time of the last pass's launch calls and consume step: the basis of the guard (4.1) |
| [v2] 46 CTX_SYNCS | cumulative | application context synchronizes that returned success, from the hook (4.5) |
| [v3] 6 STATE, 37 GENERATION | state and count, one word | changed only by a 64-bit compare-and-swap on word 6 (6.4): FREE or a dead owner's slot to (GENERATION + 1, LIVE) by a claim, after its fold; (g, LIVE) to (g, EXITED) by the owner at exit step (5); (g, LIVE) to (g, DIED) by whoever finds the owner dead first. Word 37 repeats the generation for tools that read it alone |
| [v3] map level: PRODUCERS_LIVE | gauge | + 1 by a claim when it stores LIVE; - 1 by the owner's LIVE to EXITED and by the winner of LIVE to DIED |
| [v3] map level: OWNERS_DIED | cumulative | + 1 by the winner of a LIVE to DIED compare-and-swap, in whichever of the four places (STATE lookup, either poll, the next claim) it runs: each death once |
| [v3] map level: LOST_WITH_OWNER, retired totals | cumulative (UNACCOUNTED_MAX: a maximum) | not stored at map level: the lookup forms each as the sum (maximum) of the selected banks of the `NP` slots, which only the fold of 6.4 writes |
| [v3] map level: CLAIMS_LOST, LOST_WITH_CLAIM | cumulative | an agent that finds its producer claim gone (PS1, PS5): + 1, and the records it took plus the known part it held (6.4), by CPU atomic adds |
| [v3] map level: PRODUCERS_NORING, NORING_STARTED, NORING_EXITED, DROP_NORING and the SIZE, ALIGN, UNROUTED counts without a slot | cumulative | a process with a counters-only block: + 1 to PRODUCERS_NORING and NORING_STARTED when it registers, + 1 to NORING_EXITED after its exit handler's last sums (2.5); the counter differences at each of its passes, by CPU atomic adds |
| [v3] map level: PRODUCERS_REFUSED, FATBINS_UNPATCHED | cumulative | the pre-pass on a refusal (6.5); the attach listener, once per fatbin record (6.5) |
| [v3] map level: geometry, the consumer's pid | constant; state | the server at map creation; the consumer when it takes its claim |

[v2] Map-level words: geometry, PRODUCERS_LIVE, PRODUCERS_NORING, PRODUCERS_REFUSED,
NORING_STARTED, NORING_EXITED (2.5), DROP_NORING and the SIZE / ALIGN / UNROUTED counts of
processes without a slot (their sum is ATTEMPTS_NORING, 6.1), the consumer's pid, OWNERS_DIED,
LOST_WITH_OWNER, [v2b] FATBINS_UNPATCHED (6.5: fatbins of a process with this map that were
left unpatched; written through the attach listener), CLAIMS_LOST (4.2 PS5: passes that found
their producer claim gone), [v3: LOST_WITH_CLAIM (6.4),] and the retired totals of 6.4: sums of the agent-owned cumulative words and of
the fault words over former owners, and the maximum of UNACCOUNTED_MAX [v3: formed by the
lookup from the slots' banks, 6.4; the table above says who writes each map-level word]. The agent writes the
words with relaxed atomic stores between an odd and an even value of SEQ and release-increments
DELIVERIES last; a lookup acquire-loads DELIVERIES first (`MM:101-116, 689-709`).

### 7.3 Batch poll (new symbol, exported beside the old one)

```c
struct bpftime_gpu_stream_batch {
    uint32_t kind;                 /* 1 records, 3 loss, 4 state */
    uint32_t flags;                /* 1 LATE, 2 AT_EXIT, 4 each record is prefixed by its u64 commit word,
                                      8 REPLAY: [v2] this frame may have been handed to a consumer that died */
    uint32_t producer, pid, shard; /* [v2] pid and generation: those of the owner that wrote the frame */
    uint32_t generation;
    uint32_t first_idx, count, rec_bytes, stride;
    uint64_t epoch;                /* (generation, shard, epoch, index) orders a shard's reservations */
    uint64_t seq;                  /* [v2b] the frame's number within its owner's generation (2.4) */
    uint64_t overshoot_after;      /* [v2b] 2.4: attempts that reached the word past CAP; not the lap's refusals */
    const void *data;              /* valid until the callback returns; for loss: the 16 words of the LOSS frame (2.4) */
};
int bpftime_syscall_server__poll_gpu_stream(int mapfd, void *ctx,
        int (*fn)(void *ctx, const struct bpftime_gpu_stream_batch *b),
        uint64_t max_records, int timeout_ms);
/* returns records handed over; -1 with EBUSY (another live consumer), EINVAL (not a stream map) */
```

[v2] The struct above gained two things in this revision: the flag REPLAY and the field
`generation`. A batch's `pid` and `generation` come from the frame's own generation bits and the
START frames the poll has walked, not from the slot's current owner (a dead owner's frames can
be consumed after the slot was claimed again). [v3] A consumer that took the claim after an
earlier consumer read a generation's START frame has not walked it: for a frame whose
generation bits equal those of the slot's current GENERATION the poll takes OWNER_PID (word 2);
for an older generation whose START it has not walked it hands over pid 0, "not known".

[v2] Per call: for each producer slot (rotating start), acquire-load `prod_pos`, walk frames from
`cons_pos`, one callback per frame (a CONT frame is handed over as its own batch with its own
`first_idx`; a PAD is skipped on its first 8 bytes), release-store `cons_pos` after each
callback returns, then add the frame's records to CONSUMED. A consumer that dies inside a
callback has not advanced `cons_pos`; its successor gets that frame again (at-least-once for
one frame after a consumer crash, exactly once otherwise), and the first batch a consumer
receives after it took the claim from a dead one carries the flag REPLAY, so the possible
duplicate is marked. A consumer that dies between its two stores leaves CONSUMED low by that
frame; the successor does not correct it (6.2). In a SPARSE batch the valid length of a record
is 8 x `words` of its commit word, not `rec_bytes`; the bytes behind it are zero. With nothing
to read and `timeout_ms > 0` it waits on the segment's wake-up futex. An idle poll costs `NP`
slot headers and one futex wait, whatever the grid (today 90 us at 16,384 threads and 10.75 ms
at 720,896, [verified] `R/rec-current-20261128/README.md:54, 195`). Each call, of this symbol
and of the old one, also runs the liveness probe of 6.4 on every live slot and turns a dead
owner's slot into DIED (by the compare-and-swap on word 6, which holds STATE and GENERATION
[v3]), with a synthesized state batch
where the callback can carry one. The loss batch carries cumulative counts by reason; the
difference of two is what `single-ring`'s `lost(producer, reason, count)` callback would
deliver, and a cumulative value survives a batch the consumer never reads.

[v2b] **The old symbol as a shim: what an unmodified loader really gets.**
`bpftime_syscall_server__poll_gpu_ringbuf_map` dispatches on the map type (today it ends in a
typed accessor for 1527, `P/runtime/src/bpftime_shm_internal.cpp:1785`, a line the author of
SYNTHESIS.md opened and the figures reviewer confirmed) and, for a stream map, walks the same frames as the batch poll and calls `fn(record, record bytes, ctx)`
once per record, with the record's own length (8 x `words`) as its bytes.

- [v2b] *Which loaders run unchanged.* One that takes its map by name: kernelretsnoop
  ([verified] `P/example/gpu/kernelretsnoop/kernelretsnoop.c:89-111`), with only the map's type
  changed in the BPF program's declaration (BRIEF rule 2 allows that). The harness's own loader
  does not: `pt_loader_rec.c` polls only a map whose type is 1527 (`:35, 268`) and otherwise
  sleeps (`:309-314`), so on a 1534 map it is an absent consumer (two buffers reach the queue,
  the rest is DROP_FULL_CONSUMER, its `rec.json` reports 0 records), and its dump of the other
  maps asks for keys 0 .. `max_entries` - 1 (`:412-427`), which a stream map answers with
  ENOENT (7.2). It needs its type test changed and should read the status keys; whether that
  change to the harness loader is acceptable is decision 6. SYNTHESIS.md listed both loaders
  as unchanged.
- [v2b] *What the callback carries.* Records, in the order of the frames. Nothing else: the old
  callback has no room. LOSS and STATE frames are consumed and not handed over; the LATE flag,
  epoch, index, shard, producer, pid and generation, `overshoot_after` and the REPLAY flag are
  dropped. A late record therefore arrives out of order and unmarked; with `NP` > 1 or
  `NSH` = 8 the records of several producers or shards arrive unlabelled; a shim consumer that
  dies inside a frame makes its successor replay up to `CAP` records with no mark.
- [v2b] *What it shows of loss.* Today's 1527 poll logs a warning in the tool's process when
  drops grew ([verified] `P/runtime/src/bpf_map/gpu/nv_gpu_ringbuf_map.cpp:95-102`: "the GPU
  dropped {} records since the last poll"). The shim keeps that and no more: once per call, if
  a DROP_ or LOST_ word of a LOSS frame it walked past advanced, one warning with the
  differences by reason; one line for each STATE frame (START, EXITED, how the predecessor
  ended) and for a producer found DIED by the probe of 6.4, which the shim runs like the batch
  poll. With no LOSS frame in reach (room rule 5 wrote none) it reads the slot's status words
  for the same line. So an unmodified loader is shown loss as a log line of its own process,
  which is what it is shown today, and as nothing in its data path; a loader that wants counts
  makes status lookups, and one that wants order, placement or the producer uses the batch
  poll. kernelretsnoop polls every 10 ms (`:100-101`) and prints and flushes per record
  ([verified] `:42-55`): on a
  busy probe it will be the slow consumer, its user will see records and warnings, and
  DROP_FULL_CONSUMER will hold the rest.

### 7.4 Ordering promise

- [v2] Within one (producer, generation, shard): frames arrive in epoch order; records inside a
  frame are in reservation order, the order of the atomics on the reservation word, which is a
  total order of the reservation events. One thread's records in one shard are in its program
  order [inferred: P68]. `epoch` and `seq` restart with each owner of a producer slot, so the
  order key is (generation, shard, epoch, index).
- Flagged exception: a record whose commit was not visible at its lap's first scan arrives in a
  LATE frame with its (epoch, index); a consumer that needs the exact order sorts by it.
  [v2b] That is the batch poll's promise. Through the old symbol the same record arrives
  without flag, epoch or index (7.3): there the promise is "reservation order per shard except
  for late records, which are not marked".
- Across shards and across producers: nothing. Per GPU thread: nothing more (a thread's shard may
  change at any time when `NSH` = 8, P88, P89; SM changed in 22.0% of consecutive launches,
  `F/shardload.md` C.3). Time order is the tool's affair: `%globaltimer` in a record is a label
  (P90).
- With `NSH` = 1 the promise is, as a consequence and not as a separate promise, one total
  reservation order per producer process. The promise is worded per shard so that it does not
  have to be withdrawn if C5 moves the default to 8 shards.

### 7.5 Several processes; a slow or absent consumer

- Each application process with a producer slot has its own block, staging and queue; the
  consumer round-robins the slots and every batch names its producer and pid ([v2b] in the
  batch poll; the old symbol's callback names neither, 7.3). One consumer per map (a claim
  with a liveness check; a second gets EBUSY).
- [v2] Slow or absent consumer, for any length of time. The queue fills with the oldest data
  frames (they stay for a consumer that attaches late); when `avail` falls below WRAP + G no
  shard is granted (room rule 3) and the shards are held (rows H, B1); writers are refused at
  W1 / F1 and counted. From then on the agent runs counters-only passes at the counters'
  cadence (4.1): they clamp the words, sum the counters and bring them to the status words, so
  every refusal is in DROP_FULL_CONSUMER [v3: rows H and B1 without a grant book both the
  overshoot and the hint part there, 6.2; the second revision booked B1's hint part to
  PENDING; attempts on a word that was closed when the consumer left are DROP_CLOSED until row
  O1 reopens it], readable with a plain lookup even if nobody ever polls. They put nothing into the queue except at most one LOSS frame that stays unread at its
  end (room rule 5); the queue does not fill with LOSS frames, FINAL_RESERVE is not touched, and
  the state is stable for as long as the consumer stays away. (Under the text of SYNTHESIS.md
  one LOSS frame went in per pass: 3,160 of them filled the default queue, in 6.3 s at 2 ms or
  63 s at 20 ms, after which either unread frames were overwritten or the exit's final frames
  had no room; both reviewers who computed it agree, and `c3/v2_runs.py room` prints the same
  figures under the new rules.) Pending slots keep their room in LATE_RESERVE and are
  delivered when their rescan takes them; an owed job waits for late room. At exit the forced
  delivery enqueues what fits and counts the rest in DROP_EXIT_QUEUE_FULL (6.4). The
  application's cost falls, not rises, when the consumer falls behind: its attempts take the
  refusal path, and the agent launches one switch kernel per 20 ms instead of two kernels per
  2 ms.

### 7.6 What requirement 5 can honestly mean for a stream (from `consumer-first` 7.8)

"A defined CPU-side view through the standard `bpf()` API, ideally per-CPU map semantics"
([v2b] `F/consumers.md` section 5, line 432; item 9 of the consumers.md summary in `F/DIGEST.md`):
1. Accounting and state: yes, through `bpf()` itself, at any rate, whether or not a consumer runs.
2. Records through a standard consumer: only for A1-class rates (1.74M records/s on average
   [computed: 16,384 per 9.4 ms]), later, and only if C8 shows the adapter carries that. In Linux
   a perf stream is not read through `bpf()` either.
3. Above that: the bpftime batch poll.
4. "Per-CPU semantics" does not transfer: a perf event array's key would be a delivery lane (6 on
   this board), not a hardware position ([v2b] the design consequences of the consumers.md part
   of `F/DIGEST.md`; the 6 CPUs are at `F/consumers.md:125`).

What stage one fixes for the later perf presentation, and what it does not: the key space below
0x40000000 is reserved for bindings; LOSS frames carry cumulative counts, from which a
`PERF_RECORD_LOST` difference can be formed, including a lone one for a trailing loss (the gap in
`perf_event_handler.cpp:479-527`, [v2b] `F/consumers.md` section 5, option 4). Not fixed: the
update path with a 4-byte value on a map whose value is the record, and whether the queue format
survives the adapter
unchanged. `consumer-first`'s claim that the queue format is final for that view is not carried
over.

---

## 8 Acceptance cases

[v2b] Restated in the second revision. Costs are [estimate] from 3.5, for the default
configuration (one shard) unless a line says otherwise, and must be replaced by the results of
C5 and C9.

[v2b] **Every tokens/s figure in this section is "writer only".** It is the probe's measured zero
point plus the writer's estimated cost. It leaves out the **pass term**: what the delivery
passes cost the application (two reader kernels that share the GPU with the application's
kernels, the agent thread's CPU work, the memory traffic of the copy). Nobody has measured that
term (`F/delivery.md` gap 1); the cost judge called it "the term missing from every design's
tokens/s", and SYNTHESIS.md's figures, and its "7-10% below the probe alone", did not contain
it either. The nearest measurements are not this mechanism: a copier thread that moved 1 MiB
every 1 ms inside llama-bench cost 0.3% (pp512) and 0.6% (tg128) with a noise of 0.6%
([verified] `R/step0-checks-20261115/README.md:84`), where a default pass moves at most 0.375
MiB per ms [computed: 786,432 B per 2 ms]; `lat`'s deliveries of 2,080 B took 0.30-0.31 ms each
on tg128. C4 accepts a pass term of up to 2% on tg128 and 1% on pp512. Beside each writer-only
figure stands the figure at that limit, as "with the pass term at C4's limit". **Neither of the
two is a prediction of the whole**: the first has no pass term, the second has an acceptance
limit in its place. The first measurement of writer, reader and application together is C9.

Inputs: records per token pp512 lane 0: 704; tg128 lane 0: 765,952; tg128 every thread: 24,510,464;
p32 every thread:
705,536 per run [computed from `F/shardload.md` C.4; 4,233,216 records in 6 runs, [verified]
`R/rec-current-20261128/README.md:157`].
[v2b] A tg128 item has 641 tokens (5 x 128 + 1, `F/delivery.md` a3).

[v2b] **How many passes complete.** At most `E` records leave the device per completed pass, and
passes follow each other no faster than max(the period, the completion time of the previous
pass, 4 x PASS_WORK_NS) (4.7). For tg128 there are two branches, because nothing measured says
which holds:
- **(i)** a pass completes in every 2 ms period **and** its own CPU work stays at or below
  0.5 ms: 10.7-10.9 passes per token of 21.4-21.8 ms [computed, FIG-4]. The second condition
  comes from the 4-times guard and was missing in SYNTHESIS.md; it is expected to hold at the
  default floor with 16-B records ([estimate] 0.15-0.35 ms) and is at the edge at `E` = 65,536
  (0.28-0.50 ms) (4.7).
- **(ii)** passes complete only as often as `lat`'s deliveries did: 2.9 per token [computed:
  1,842-1,845 deliveries / 641 tokens = 2.87-2.88; [verified]
  `R/map-model-proto-20261116/README.md:218-219`; SYNTHESIS.md had 2.4-2.9].
- Between the two, the budget is `E` per achieved period, which C4 measures; its rule covers
  every value.

[v2b] Today's figures in the cases below, each against the right zero point ([verified]
`R/rec-current-20261128/README.md:46-48, 110-112, 159-166` and `analysis-llama.txt`): pp512
lane 0 2,113-2,115 tokens/s today, against 2,509-2,521 for the **base** (no agent; SYNTHESIS.md
listed that pair among the probe-alone speeds) and 2,429.9 / 2,450.7 for the probe alone
(`none-w`); tg128 lane 0 9.7 today against 45.9-46.7 for the probe alone; tg128 every thread
0.80-0.84 against 46.7-47.0; p32 every thread 513-519 against 1,350.6-1,353.6 with the record
built and not sent.

- [v2b] **A1, pp lane 0.** One shard: a launch's 16,384 records fit the open buffer whatever their
  placement on SMs and warp slots, with no headroom factor. Zero drops needs (a) `E` >= 16,384 x
  (k + 1), where k is the longest run of consecutive launch gaps (9.4 ms each,
  `F/shardload.md` C.4) in which no pass completes: k = 0 for `E` = 16,384, k = 1 for the
  default floor; and (b) a consumer that frees the queue, 1.74M records/s on average. Two
  things can produce a pass in a gap: an application synchronize (pp512 made 859 per item,
  `F/delivery.md` a3, one per 1.5-1.7 ms on average [computed, FIG-5]; how many fall into each
  gap is unmeasured, `F/delivery.md` gap 2), and the record timer, which with its hold-off
  runs every 2 ms while launches are less than 20 ms apart (4.1). Neither is a promise: no
  document says when a reader kernel completes (G1, G3), and the first launches after a pause
  longer than the hold-off have the synchronize trigger only. **So zero drops are expected at
  the default and not claimed** (decision 19); a missed pass is a counted DROP_FULL_BURST,
  never silent; C7 counts the synchronize calls per gap and C4 (c) returns k. **Memory: 3.78
  MiB in all at the default floor (k = 1); 1.91 MiB for k = 0, with the server floor lowered
  to 16,384; 5.66 MiB for k = 2 [computed: 120 `E` + 33,984 B, 2.6]; with 8 shards 5.66 and
  2.85 MiB for k = 1 and k = 0**; today 204.0 MiB. Zero drops from memory alone, with no pass
  at all, would need a whole item in one buffer: 132 launches, 2,162,688 records, 247.5 MiB
  [computed], more than today's map. Writer: 360,448 records per run x 3.5-6.2 ns = 1.3-2.2 ms
  on 208.9-210.7 ms at the probe's measured zero point (`none-w`, 2,429.9 / 2,450.7 tokens/s;
  SYNTHESIS.md back-computed 2,433-2,448 by pairing one pass's speed with the other pass's
  cost): **writer only 2,404-2,436 tokens/s, 0.6-1.0% under the zero point; with the pass term
  at C4's limit (1%) 2,380-2,412**; against 2,113-2,115 today [computed, FIG-5]. The method
  resolves 4.95 ns per record on this cell (section 13), so C5 can confirm the order of the
  writer's cost here, not its value.
- [v2b] **A2, tg lane 0.** Loss is certain: the application attempts 35.2-35.8M records/s at the
  probe-alone speed. Kept: per seal, the first `E` reservations (6.3). Kept share at the
  default floor (`E` = 32,768): branch (i) 46-47% of the attempts (351,000-357,000 per token)
  [computed, FIG-6, on these assumptions: every seal finds a full buffer, no pass is held or
  skipped, and both conditions of branch (i) hold]; branch (ii) 12%. At `E` = 65,536: branch
  (ii) 25%; in branch (i) the device budget would be 92-93% of the attempts, and what is
  delivered is then set by the consumer, of which only a lower bound is known: at least 53-54%
  (a consumer at 19M/s takes 407,000-414,000 per token). So at the default floor the buffer
  binds, and at twice the floor it is unknown which of the two binds (A7). Counted: hint
  refusals in `ctr` FULL, which are nearly all of the loss; the overshoot at the seal
  (`overshoot_after`); reasons BURST or CONSUMER; placed in the stream per pass interval by
  LOSS frames (6.3). A dropped attempt costs at most 2.2 ns [estimate, 3.5]; today's lane-0
  drop was not measured (the 8.8-16.4 ns SYNTHESIS.md set beside it is today's every-thread
  drop on rms_norm p32, [verified] `R/rec-current-20261128/README.md:134-135`). Application,
  765,952 x (kept share x 3.5-6.2 ns + the rest x 0.3-2.2 ns) per token on 21.4-21.8 ms:
  **writer only 41.9-45.6 tokens/s at a 12% share, 40.2-43.9 at 46%, 42.6-46.2 with no consumer
  at all; with the pass term at C4's limit (2%) 41.1-44.6, 39.4-43.0 and 41.8-45.3**; against
  45.9-46.7 for the probe alone and 9.7 today [computed, FIG-6]. The ranges are wide because
  the lane-0 rows of 3.5 are: their lower ends have no measurement behind them.
- [v2b] **A3, tg every thread.** The drop path is the hot path: 24,510,464 x 0.060-0.068 ns =
  1.47-1.67 ms per token. Kept: at most `E` per completed pass, 0.4% of the attempts in branch
  (ii) and 1.5% in branch (i) at the default floor, at 1.1-1.6 ns each (0.10-0.15 and
  0.41-0.60 ms per token). Together **writer only 42.2-43.8 tokens/s, 7-10% below the probe
  alone (46.7-47.0); with the pass term at C4's limit (2%) 41.4-42.9, 9-11% below; against
  0.80-0.84 today** [computed, FIG-7]. Each 0.01 ns on the drop path is 0.245 ms per token,
  1.15%. It is not "at the probe-alone speed" and is not claimed to be (decision 13). Every
  attempt is in the reservation word or in one of two counter rows.
- [v2b] **A4, p32 every thread.** Writer only, if every record were kept: 705,536 x 1.1-1.6 ns =
  0.78-1.13 ms on 23.6-23.7 ms: **1,289-1,311 tokens/s** (1,293-1,338 with 8 shards at 0.4-1.5
  ns), against 1,350.6-1,353.6 with the record built and not sent and 513-519 today
  [computed, FIG-8]. C4's p32 cell cannot set a limit for the pass term finer than the cell
  resolves (its tokens/s moved by up to 2.3% between two passes of one item, section 13); at
  pp512's 1% the figure would be 1,276-1,298. Delivery: at 1,300 tokens/s a run lasts 24.6 ms
  and produces 28.7M records/s: on average 3.5 launches, 57,300 records, per 2 ms, and at
  most 4 launches, 65,536 records, in any 2 ms [computed from `F/shardload.md` D.5: any 1 ms
  holds two launches and any 10 ms nineteen]. (SYNTHESIS.md wrote "launches follow each other
  every 718 us ... 2.8 launches or 45,600 records per 2 ms"; 718 us is the median gap from
  start to start, not the rate.) At the default floor in branch (i) the device passes
  16.4M/s, so about 57% is delivered and the rest is counted DROP_FULL_BURST. All delivered
  needs three things. (1) `E` >= 65,536, which is the bare minimum: four launches fill it
  exactly, so a pass must complete in every 2 ms and its own work ([estimate] 0.28-0.50 ms at
  this `E`) must not pass 0.5 ms; `E` = 131,072 tolerates one missed pass (15.03 MiB with
  `QB` = 2 [computed: 120 x 131,072 + 33,984 = 15,762,624 B]). (2) A queue that absorbs what the
  consumer does not take during the
  run. With a consumer at its lower bound of 19M/s that is about 238,000 records, 3.8 MB in
  dense frames, and by room rule 3 it needs `QB` = 4 at `E` = 65,536: grants stop above 3.15
  MB used with `QB` = 3 and above 4.73 MB with `QB` = 4 (10.53 MiB in all, 2.6).
  SYNTHESIS.md's `QB` = 3 holds one pass, and what the full buffer cannot take meanwhile is
  refused (49,100 records, 7.0%, in the stepping of FIG-8; the figures reviewer's stepping
  gave about 9,400, 1.3%). (3) Or a consumer that takes 28.7M/s or more under load, with which
  `QB` = 2 is enough. Which of (2) and (3) applies is unknown until C8 (d).
  `consumer-first`'s "the default does both" assumed a queue of four buffers and does not hold
  with two.
- [v2b] **A5, two streams through one shard.** Interleaving 6: every attempt gets its own slot or a
  counted refusal; nothing torn; no busy-word class (today 19.1% / 48.0% counted, or 27.9% lost
  and 1.2% torn without the busy word, [verified] `R/rec-current-20261128/README.md:57-59`).
  Cost: the single-stream figures [estimate: two streams adding to one word were never timed,
  and no first check times them (12.3); C6 counts under two streams and does not time]; the
  two kernels' adds serialize on the shard's word.
- [v2b] **Closed mode, priced** (the cost judge: "closed mode is in no case figure"; R.2 had
  conceded it without a figure). [computed from the cycles of 4.5, FIG-10.] With one slot that
  never commits, its shard, which with one shard is the whole producer, is closed one pass
  period in three or four when the open buffer fills more slowly than once per period, and one
  in two under overload. A1: a 72-us RoPE-K launch lands in a closed period with that
  probability, so 25-33% of the launches lose all their 16,384 records, counted DROP_CLOSED.
  A2 in branch (i): one seal per two periods, so the kept share falls from 46-47% to 23%; A3
  and A4 scale the same way. That is the price of one torn-down kernel's lane for the rest of
  the process (decision 9). The transient form, a late slot, costs one held seal or one closed
  period per event; its rate on a real workload is unknown until C9, which has the rule.
- **A6, no silent class.**

  | class | outcome |
  |---|---|
  | thread index | not used anywhere: no class |
  | [v2] record larger than the slot, of size 0, or not a multiple of 8 | DROP_SIZE, decided at patch time, counted per attempt; a smaller record is delivered with its size |
  | [v2] record not at an 8-aligned frame slot (for instance a record of `u32` fields at an offset of 4 modulo 8) | DROP_ALIGN, decided at patch time, counted per attempt (3.1; decision 16 offers a function that delivers such records) |
  | declaration too large | creation fails with `E2BIG`; a floor that does not fit is lowered and reported in GEOMETRY |
  | buffer full between two seals | DROP_FULL_BURST |
  | [v2] slow or absent consumer, for any length of time | DROP_FULL_CONSUMER; the counters keep advancing without a consumer; the queue holds the oldest data and at most one unread LOSS frame (7.5) |
  | [v2] a taken record that finds no room in a live process | excluded by room rule 6; DROP_NO_ROOM (must be 0) counts it if it happens |
  | reserved slot not committed in time | delivered LATE; DROP_FULL_PENDING / DROP_CLOSED for what its shard refuses meanwhile; at exit LOST_PENDING_AT_EXIT |
  | [v2b] non-constant map or size, block that is not plain | DROP_UNROUTED, counted by the trampoline; no throw, except when a stream map of the process was refused (3.1), where the fatbin stays unpatched and PRODUCERS_REFUSED says so |
  | no producer slot, no buffers | DROP_NORING in the map-level words, with that process's SIZE, [v3: ALIGN] and UNROUTED counts |
  | [v2] no device block at all, more than one synchronization domain, or a pre-pass that ended early | no probe of that fatbin runs; PRODUCERS_REFUSED, written on every such path (6.5) [v3: every path after the pre-pass has found a stream map and a CUDA link; the direct run is one of them, decision 23] |
  | [v2] a call on a refused map that reaches the trampoline | excluded by the throw rule of 3.1; the trampoline's return of -95 for it is defensive, prints nothing and is not counted (3.4) |
  | [v2] a pass that fails or never completes | READER_STATE, IN_FLIGHT_BOUND (2 x `NSH` x `CAP` once the reader has failed): visible and bounded for records, not counted; the drops that follow are unbounded |
  | [v2] process exits | exit passes; DROP_EXIT_QUEUE_FULL, LOST_PENDING_AT_EXIT; state EXITED. Exact as of the counting pass; attempts of kernels that run after it are in no word (6.4), with EXIT_QUIET as evidence that there were none |
  | [v2] process killed | state DIED, seen by a status lookup, by either poll and by the next owner (6.4); one declared unknown term. A killed process without a producer slot: NORING_STARTED above NORING_EXITED, after the fact (2.5) |
  | second consumer | EBUSY to the second |
  | [v2b] the tool's fatbin left unpatched although the pre-pass succeeded (a throw elsewhere in the routing pass, a failed per-kernel pass, a refused image, the late paths) | no probe of that fatbin runs, so no attempt is made; FATBINS_UNPATCHED, written through the attach listener (6.5). Today: a log line only |
  | [v2b] an unmodified loader on the old poll symbol | records only. Loss, a producer's exit or death: one warning line in the loader's own process, as on 1527 today; counts and reasons only through status lookups, which such a loader does not make; late records unmarked (7.3). `pt_loader_rec` with its type test unchanged is an absent consumer |
  | [v2b] the producer claim lost while the process lives (the host closed the description and another process claimed the slot, [v3, final check] or a claimer's liveness test wrongly found the holder dead, for example by a pid-namespace hint mismatch: 6.4, decision 24) | that pass publishes nothing and the agent stops; CLAIMS_LOST in the map-level words (4.2 PS5, 6.4). [v3] The fourth declared class: the records the pass took and the known part of what the process held are in LOST_WITH_CLAIM; its later attempts are in no word (records bounded by 2 x `NSH` x `CAP`, drops unbounded); a copy under way when the claim moved can overwrite the new owner's first frame (6.4) |

- [v2b] **A7, the consumer is the limit.** The formula of 4.7. Parameters with defaults: `E` (floor
  32,768), the pass period (2 ms), the record timer's hold-off (20 ms), the synchronize gap
  (2 ms), `QB` (2), the 20 / 200 ms timers, the poll's `max_records` and timeout. Stated
  plainly: at the default floor, with a pass completing every 2 ms and own work at or below
  0.5 ms, the device budget is 16.4M records/s. The consumer's capacity under load is not
  known; it is at least the 19M/s that today's poll delivered while tg128 produced no more
  than that (7.1). So at the default the buffer binds before the consumer does. At twice the
  floor (65,536: 32.8M/s, 7.53 MiB) it is unknown which binds. SYNTHESIS.md's "`E` >= 38,000
  at 2 ms moves the limit to the consumer" is withdrawn: 38,000 is 19M/s x 2 ms, computed from
  a lower bound as if it were the capacity. C8 (d) measures the batch poll beside a running
  tg128 and C4 measures the achieved period; A7's binding order and decision 2 are restated
  from those two results. In branch (ii) the buffer binds at every setting in the table. Idle
  consumer: `NP` headers and one futex wait; idle agent: two one-block launches per 200 ms;
  neither depends on the grid. An absent consumer costs the application the refusal path and
  the agent one switch kernel per 20 ms (7.5; C4 f).
- **A8, memory.** 2.6: set by `E`, `S`, `NSH`, `QB`, `NP` and capped in bytes; the only
  hardware-sized part is the 256 (SM, lane) words per counter row. No term contains the grid.
- [v2b] **A9, end of run.** Delivered for certain: every record of the kernels an application
  synchronize waited for, once a complete pass whose switch kernel was enqueued after that
  synchronize has been consumed (P48, and P92 for kernels inside a graph replay; P50; the
  synchronize count read in pass step PS2 before the enqueue of PS3, a CPU-side ordering; P49).
  SYNCS_COVERED reaches the synchronize count exactly then. It does not when the queue lacked
  room, a shard was closed or keeps a pending slot that is not stuck (4.5), an earlier pass did
  not finish, or the deadline ended; INCOMPLETE_PASSES says so. The signal has no false
  positive that the reader-side reviewer or the model could construct (model kind A9_cover), but
  it can stand still: under a second stream that writes all the time a pass is complete only if
  no lane was between W2 and W4 at its seal; and a slot that never commits stops it until an
  application context synchronize lets the slot be classified stuck, for good if the
  application never makes one (4.5). With in-call delivery the passes run and repeat inside the
  synchronize call by the conditions of 4.2 (documented completeness, when it completes) [v3:
  at most four passes per call, 4.2].
  [v2b] Its price for a pass that moves records is unmeasured. What exists: the measured floor
  for a 2,080-B delivery, 0.14-0.15 ms per synchronize on tg128, +4.6 to +4.7 points
  ([verified] `R/map-model-proto-20261116/README.md:38, 221`), 1.4-1.5 s per item [computed,
  FIG-11: 0.14-0.15 ms x 9,749]; and the
  estimate of `consumer-first` for a record-moving in-call delivery, which SYNTHESIS.md left
  out: 0.4-1.0 ms per synchronize [estimate, [verified] `consumer-first.md:802-803`], 3.9-9.7 s
  on a tg128 item of about 14 s, 28-69% more time [computed, FIG-11]. That estimate is for one
  pass per call; this design repeats passes inside the call, so here it is a lower bound.
  In-call delivery is opt-in, and C4 (g) measures it with the cost judge's rule. Default mode:
  the same condition, about one gap plus one pass after the synchronize if the process lives that
  long. Afterwards only the exit handler, best
  effort. Launches after the last synchronize: best effort, and their attempts after the exit's
  counting pass are in no word (6.4).

---

## 9 Positions on the eleven open axes

1. **Payload**: device memory, in the slot behind its commit word. A scan kernel copies it to
   staging, the agent copies it into the producer's queue. No registered memory on the write
   path; no copy against a running writer; the tool reads only CPU-written memory.
   [v2b] BRIEF section 4 calls this axis open with both sides measured, and SYNTHESIS.md decided
   it by the defects of `host-payload`'s chunk protocol (R.1), three of which are not about the
   placement. It is the user's: decision 17 has the figures of both sides.
2. **Shard key**: none (one shard per producer) as the provisional default, (SM) = 8 shards as
   the measured alternative; decided by C5. The judges disagree here (cost: (SM); reader side:
   one word). The tie is broken by A1's "state the memory": only one shard gives a zero-drop
   figure from the grid alone, without the unmeasured per-SM maximum. [v2b] That tie-break,
   and what happens when C5's difference lies within its resolution, is the user's: decision
   18. What one word costs when 32 lanes of up to 128 warps arrive within 1 us
   (`F/shardload.md` C.2) is the unmeasured figure (proxies: 0.97-1.00 ns per lane, 3.5). Lane and
   warp-slot keys are not offered in stage
   one (lane-0 records reach 8 of 256 and 384 of 12,288 shards, `F/shardload.md` F.3).
3. **Reservation and commit**: per lane; one `atom.acq_rel.gpu.add` on the shard's word; per-lane
   `st.release.gpu` on a per-slot word; the reader skips a reserved, uncommitted slot, looks
   again in later passes, never waits and never reclaims it. [v2b] "Every pass" and "never
   declares it dead", as SYNTHESIS.md had it, no longer hold as written: rescans back off
   (4.5), and a slot can be classified stuck, which changes what counts as a complete pass
   and nothing else.
4. **Ring or switched buffers**: two switched buffers per shard; no head or tail. A refusal seen
   by the hint burns nothing; an overshoot burns a position in a buffer that is already full,
   and that position is the count.
5. **Delivery**: the agent's thread; triggers: synchronize hooks (2 ms gap), a 2 ms record
   timer with a 20 ms hold-off, 20 / 200 ms, optionally in the synchronize call, exit; budget
   `E` records per pass under queue credit, passes no faster than the period, the previous
   pass's completion and 4 times its own CPU work (4.7); effect on the application and latency
   unmeasured (C4, C9). [v2b]
6. **Policy when full**: keep the oldest, drop the new, in stage one for every map.
7. **Loss channel**: reason-split cumulative status words on the map's own fd; in-band LOSS and
   STATE frames, which place the loss per pass interval; [v2b] `overshoot_after` per lap, which
   is the overshoot part only (2.4, 6.3).
8. **Ordering**: per (producer, generation, shard) by (epoch, index) [v2b: the generation is
   the owner of the producer slot, 7.4], late records flagged in the batch poll; nothing
   across shards, producers or per thread.
9. **Consumer API**: status lookups (standard `bpf()`), a batch poll under a new symbol, the old
   symbol as a per-record shim; `perf_buffer` later; requirement 5 in the meaning of 7.6.
   [v2b] All three are in stage one without condition; what the shim does not carry is in 7.3.
10. **Record size**: fixed slots of `value_size`; a record may be shorter (its size travels in
    the commit word); multiples of 8 only, [v2b] from 8 B up, and only a record at an
    8-aligned frame slot of the probe is routed; the others are counted refusals (3.1).
11. **Type**: a new declared type (1534, free in the enum: [verified]
    `P/runtime/include/bpftime_shm.hpp:150-158` ends the series at 1533); 1527 untouched:
    [v2b] its device path gets no new instruction (3.4), its results stay the measured
    baseline, its PTX override files must be regenerated.

---

## 10 Fit with bpftime

### 10.1 Files that change (line numbers at 004216068)

| file | change |
|---|---|
| `P/runtime/include/bpftime_shm.hpp:136-158` | `BPF_MAP_TYPE_GPU_RECORD_STREAM_MAP = GPU_MAP_OFFSET + BPF_MAP_TYPE_ARRAY + 32` (1534) |
| `P/attach/nv_attach_impl/trampoline/gpu_recstream_layout.h` (new) | the only definition of the block, the reservation word, the commit word, staging and frames, for host, device text, kernels and pass |
| [v2b] `P/runtime/src/bpf_map/gpu/nv_gpu_record_stream_map.{hpp,cpp}` (new) | the shared object: header, producer slots, queues, the status lookup with its per-thread value buffer and the liveness probe on STATE (6.4, 7.2), the two polls, the shim's log lines (7.3) |
| [v2b] `P/runtime/src/bpf_map/gpu/nv_gpu_device_hash_map.cpp:21-560` and a new shared file beside it | the claim code moved out of the 1533 file's anonymous namespace and generalised: open-file-description locks on `NP` producer bytes and one consumer byte per map, `holder_alive`, `ensure_description`, `still_holds_claim`, the fork handler (6.4). 1533 then uses the shared code for its one owner byte |
| `MH` | one case in each of the ten switch sites (`F/delivery.md` c3); attributes: key 4, value a multiple of 8 in 8..1,024, the byte cap of 2.1 |
| `MM` | a third registered kind with its own module (switch and scan kernels as sm_70 PTX text) and `broken` flag; the pass of 4.2 with the in-flight state in `deliver_locked`; the counters-only registration; the exit passes; staging |
| [v2b] `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:635-737, 776-784` | a pre-pass beside `prepare_device_hash_copies`: claim a producer slot, `cuMemAlloc`, zero, register; PRODUCERS_REFUSED on **every** return that leaves `extra_buffer` 0 (6.5) [v3: its first tests find a stream map and a CUDA link, before the early returns that `:637-646` make without a log line; the direct run per decision 23; a failed allocation gives the slot's lock back, 2.2]; never under the binding guard; a per-process reference that keeps the map object alive under the delivery (as `devhash_pinned`, [verified] `:676-690`). `create_map_basic_info` copies the declared `max_entries` ([verified] `:780`); for a stream map it must carry `E` and the packed `max_thread_count` of 10.3 |
| [v2b] `P/runtime/src/attach/bpf_attach_ctx.cpp:196`, `bpf_attach_ctx.hpp`, `P/runtime/src/handler/map_handler.hpp:404-405` | the call of the new pre-pass beside the existing one ([verified] `:196`) and its declaration; accessors for `E`, the geometry and the block ([verified] `:404-405`: today's two) |
| [v2b] `P/attach/nv_attach_impl/recstream/` (new, as `devhash/`) | `__bpftime_recstream_emit` and `__bpftime_recstream_count` built at sm_70 and shipped as text: a generated `recstream_ptx.h`, its Makefile, and the entries in the CMake source lists |
| [v2b] `P/attach/nv_attach_impl/probed_launch_activity.hpp`, `nv_attach_impl_frida_setup.cpp:625-675` | the two marks for context synchronizes, `ctx_begun` and `ctx_done` (4.5), set in the replacements of `cuCtxSynchronize` and `cuCtxSynchronize_v2`; the unpatched-fatbin listener beside `set_sync_listener` (6.5) |
| [v3] `nv_attach_impl_frida_setup.cpp:320, 354, 420-434`, `nv_attach_fatbin_record.hpp:41`, `nv_attach_fatbin_record.cpp:259-270, 353` | the late path's listener call in the wrapper, through the record's "reported unpatched" flag, so that a fatbin whose `try_loading_ptxs` throws at every registered function and variable is reported once (6.5) |
| `RT` and its header | 10.2 |
| [v2b] `P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1055, 1188-1226, 2089-2100, 2580-2606` | a descriptor list for 1534; the pass runs when only a stream map exists; the listener called where a fatbin is left unpatched, and the two silent returns of the per-kernel pass turned into recorded errors (6.5) [v3: errors only, with no listener call of their own; every call reports a fatbin record once] |
| `TR:71-95, 529-585`, regenerated `trampoline_ptx.h` | the type number; the counted refusal of 3.4; a 64-bit `atomicAdd` shim |
| [v2b] `P/runtime/syscall-server/syscall_server_main.cpp:744-758`, `syscall-server.version`, `syscall_context.cpp`, `P/runtime/src/bpftime_shm.cpp`, `bpftime_shm_internal.cpp:1775-1794`, `bpftime_shm_internal.hpp` | the new poll symbol and its chain; the old symbol dispatches on the map type; the accessor for the segment's wake-up futex, used from the delivery thread |
| [v2b] `P/runtime/src/bpf_map/gpu/README.md` | the component design (the repository's rules ask for it there) |
| [v2b] outside bpftime: `W/proto/rec/pt_loader_rec.c:35, 268` | the harness loader's type test, if decision 6 allows it (7.3) |
| tests | routing tests on PTX text with ptxas; a device test module with a stall between W2 and W4; child-process cases with a consuming child |

### 10.2 What is common to any design and was checked in the code (the buildability judge's eight facts)

1. Helper 25 is skipped by the pass today ([verified] `RT:1099`, `RT:1325`: ids outside 1-3 are
   copied unchanged) and `constant_fd` reads param0 only ([verified] `RT:537-538`). New: accept
   id 25; read the map from **param1** (a register whose single definition is a `mov` of a
   decimal that is the fd of a stream map; never the zero register `ctx` and `flags` share);
   read the size from param4; [v2b] resolve param3 with `stack_slot()` and `has_frame()` and
   pass its register through when it is an 8-aligned frame slot [v3: based on `%SP`, never on
   `%SPL`], else emit the count call for row 5 (3.1).
2. The text insertion is tied to one counter and one blob ([verified] `RT:1840-1851`: the devhash
   functions); a second text needs its own condition at the same place.
3. The pass does not run unless a 1530-1533 map exists ([verified]
   `P/attach/nv_attach_impl/nv_attach_impl.cpp:1054-1055`); one more descriptor list makes it
   run for the new type alone.
4. The trampoline's device-only build has only a 32-bit `atomicAdd` shim ([verified] `TR:25-29`).
5. The old poll symbol ends in a typed accessor for 1527 ([verified]
   `P/runtime/src/bpftime_shm_internal.cpp:1785`).
6. [v2] A delivery that hits its deadline is dropped and launched again later ([verified]
   `MM:679-682`). The in-flight state of 4.2 PS0 does not fit `deliver_locked` as it stands, in
   three places ([verified] at the lines given): the 1531 and 1533 loops run first and would
   enqueue their snapshots behind an unfinished stream pass (`MM:664-682`), so the test goes to
   the top of the function and returns a short due time; the drain loop calls with `UINT64_MAX`
   (`MM:875-879`), so the timer path has no deadline and must not hold `run_mutex` across a wait
   for a stream pass; `deliver_in_sync_call` takes `run_mutex` without a timeout and computes
   its 1 s only afterwards (`MM:973, 977`), so the in-call path needs `try_lock_for` and a
   deadline fixed before it.
7. The child-process harness lives in the devhash test and has no consuming child
   (`P/runtime/unit-test/cuda/test_gpu_devhash_device.cpp:2946-3027`, as read by the judge); a
   consumer child is added once.
8. 1534 is free in the enum ([verified] `P/runtime/include/bpftime_shm.hpp:150-158`).

[v2b] Four more facts of the code that the buildability reviewer found and the second revision
checked at the lines given. (9) The 1531 status form stores each word one whole value wide
(`nv_gpu_model_maps.hpp:126-134`): not used here (7.2). (10) The claim is more than a lock: a
liveness test, a retake, a per-delivery check and a fork handler
(`nv_gpu_device_hash_map.cpp:277-300, 509-541, 985-1004, 1056-1069`; 6.4). (11) A fatbin can
be left unpatched on several routes that write no status (`nv_attach_impl.cpp:1250-1264,
2089-2100, 2580-2606`; 6.5). (12) The trampoline already branches on "not 1527"
(`TR:533-537`), which is where the 1534 case belongs (3.4).

### 10.3 `map_info`, and when the block exists

`map_info` gives a map one pointer, one 64-bit number and three ints (40 B per fd,
`F/delivery.md` c5): `map_type` 1534, `value_size` = `S`, `max_entries` = `E`, `extra_buffer` =
the block's device address (0 = refused, 6.5), `max_thread_count` = `CAP` | log2 `NSH` << 24 |
has-buffers << 32. Every routed immediate follows from these five fields and the layout header;
no further constant memory is used (24,568 B remain, [verified]
`R/step0-checks-20261115/README.md:115`). Routed code carries the
base as an immediate and `map_info` is written once per library load, so the block is made in the
pre-pass, before any CUDA link exists (the 1533 rule; [v2b] the design consequences of the
delivery.md part of `F/DIGEST.md`).

### 10.4 Registers

Known: 32 / 255 / 56 / 32 registers for rms_norm / mul_mat_q / mul_mat_vec_q / RoPE-K with the
model and 48 / 8 / 36 / 48 warps per SM (`F/delivery.md` c8). Not known: the register count of
any kernel with a helper-25 probe (`F/delivery.md` gap 4). The routed call passes three 64-bit
values where today's passes five; a six-argument routed call left mul_mat_vec_q at 56 registers
([verified] `R/hash-build-20261127/s0/S0.2-result.md:22-24`); mul_mat_q is at the limit with 60
spills either way. Checked before building (C2).

### 10.5 Build and test order, and size

The order of the 1533 round: layout header and layout test; the device functions with fault
variants in child processes; then, unlike 1533, the two reader kernels with multi-pass child
tests, because the reader keeps state on the device (stall variant, the launch-error row R); the
segment object, queue and polls with a consuming child; the `MM` kind, credit, in-flight state
and exit passes; routing with ptxas on the assembled module; the trampoline branch; end to end
with `pt_rec`. Size [estimate, from the buildability judge's figures for the two base designs]:
0.7-1.0 of the 1533 round. The writer and the routing change are the smallest of the six
designs; the switch kernel's table and the CPU pass protocol are the large items.

[v2b] That range was given for the two base designs. The two revisions add work that no judge
sized: the room rules with their frame splitting, SEQ and the per-thread lookup buffer, the
liveness probe, the two context-synchronize marks, the unpatched-fatbin listener, the batch
poll as an unconditional part, and the claim code factored out of the 1533 file (its lock code
is about 540 lines there by the buildability reviewer's extent, `:21-560`) and generalised to `NP`
+ 1 bytes. [estimate, no line
count behind it] about the size of the 1533 round: 0.9-1.2. The first milestone of the build
is the one C9 needs: device functions, routing, the two reader kernels and the `MM` kind with
status words, before the queue, the polls and the claim code. [v3] So at that milestone
HELD_PASSES is 0 by construction and the pass term lacks the queue copy and the per-pass claim
checks; C9 reads those only at the milestone that adds the queue and the claim code.

---

## 11 Stage one against later

### 11.1 Stage one (the smallest thing that meets A1-A9 as far as they can be met)

[v2b] Everything in this list ships in stage one **without condition**. A first check can change
a default, a size or a form inside it (section 13 says which); none decides whether an item is
built. SYNTHESIS.md had the batch poll in stage one "if C8 allows it", while decisions 4, 5 and
6 rested on it; that condition is removed.

- Type 1534 with fixed slots; geometry from the declaration, `map_extra` and two server settings;
  `NSH` 1 or 8 (the default by C5); two buffers per shard; `NP` producer slots.
- [v2b] The device functions; routing of constant-map, constant-size helper-25 calls whose record
  is an 8-aligned frame slot, by a three-argument call; the counted refusals (SIZE, ALIGN,
  NORING at patch time; UNROUTED in the trampoline, inside its existing branch); negative errno
  results.
- [v2b] The switch and scan kernels on the delivery thread; the table of 4.3 with the close,
  scan, reopen cycle; staging by the rule of 4.6; the per-producer queue with the seven room
  rules; the in-flight state; the guard on the pass's own work; the record timer with its
  hold-off and the rescan back-off; SYNCS_COVERED only on a complete pass, with the stuck-slot
  classification and the hook's two context-synchronize marks; a pass on every due trigger
  [v3: that can launch a scan kernel, counters-only passes at 20 / 200 ms otherwise]; in-call
  mode as an option that is off by default [v3: at most four passes per call]; the exit passes
  with EXIT_QUIET [v3: closing passes that end after a round of rescans without a take, a
  reserve of the exit deadline for the counting passes, and a second counting pass that takes
  nothing].
- [v2b] Counters-only blocks; the fail-closed refusal written by the pre-pass on every early
  return; the listener for unpatched fatbins.
- [v2b] Claims for `NP` producers and one consumer with 1533's liveness rule, the per-pass claim
  check and the fork handler; succession (GENERATION, the fold, LOST_WITH_OWNER). [v3] STATE and
  GENERATION in one word; the fold made idempotent with two banks per slot; CLAIMS_LOST with
  LOST_WITH_CLAIM; the claim checked in PS1 and before the first frame copy too.
- [v2b] Status keys through `bpf_map_lookup_elem` (8-byte words, SEQ, the liveness probe on
  STATE); **the batch poll**; the old poll symbol as a shim with its log lines.
- Keep the oldest; one consumer per map.

### 11.2 Later, each with what would trigger it

- **Inline hint and refusal** (W0, W1, F1 before the call): if C2 shows the four kernels keep
  their warps per SM with it and C5 shows it saves at least 0.012 ns per attempt in both
  passes [v2b: the smallest difference the method has resolved between two forms on that
  cell; SYNTHESIS.md had 0.006, the threshold of hash round 1] (that round's rule, [verified]
  `R/hash-round1-20261126/README.md:45-47`).
- [v2b] **A third reader kernel** that reopens a closed shard in the same pass, and **the
  reversed pass order** (scan first, then switch, so that the buffer sealed by the previous
  pass has had a pass period to quiesce before it must be free): one of the two by the rule of
  C9, which says which; the second changes the pass protocol and goes through C3 first.
- [v2b] **A bytes-per-pass budget below `E`** (partial first scans; from `chunk-pool`, asked
  for by the reader-side judge): if C4 shows that PASS_WORK_NS of a full buffer stretches the
  period (4.7). It needs C3.
- [v2b] **An in-call pass without a scan** (seal and counts inside the synchronize call, scan
  and copy left to the timer pass; the cost judge's "payload-free turn" as the cheapest
  in-call form): if C4 (g) shows a record-moving in-call pass above 0.2 ms per synchronize and
  a tool needs exact counts at every synchronize. It needs C3 (a FIRST job owed by design).
- [v2b] **A 56-B frame header** with the cumulative record count before the frame and a
  per-shard refusal count (decision 22).
- **More than two buffers with writer-driven advance**: more of the device memory usable between
  two passes, and overwrite-oldest as a policy; first if C4 (b) finds an achieved period above
  5 periods [v2b].
- **The per-slot claim** (`single-ring`'s acquire compare-and-swap of the slot word) as the reuse
  edge: only by C1's rule.
- [v2] **An init kernel** that stores every control word (reservation words, commit words, reader
  state, counters) with `st.relaxed.gpu` before the block's address is published: it replaces
  the first-use reading of 5.3 (the bytes of a memset as writes) by kernel stores. Trigger: the
  user does not accept that reading (decision 15), or 1531-1533 get the same repair.
- [v2] **A 4-byte-load variant of the emit function**, for records that are not 8-aligned
  (decision 16): when the first tool shows DROP_ALIGN above 0.
- [v2] **A table of claims for processes without a producer slot** (decision 10), so that a
  killed one is seen at once and not only as NORING_STARTED above NORING_EXITED afterwards.
- **A lane key** ((SM, lane) or a lane's own word, `lane-slot-owned`'s 0.417 ns pair) as a
  declared option for every-thread tools: if C5 shows 8 SM words clearly above 3 ns per record
  and clearly more than 1.0 ns above the lane's own word on an every-thread cell (the cost
  judge's rule, read with the resolution rule of section 13 [v2b]).
- **A pool with a bound on the sum** (`chunk-pool`'s idea) if a tool's load proves skewed across
  SMs beyond the 1.5 allowance; it needs the exhaustive exploration that design asked for.
- **The libbpf `perf_buffer` presentation** through an adapter in the consumer's interposed
  `epoll_wait` (the hook exists, `P/runtime/src/handler/perf_event_handler.cpp:740-766, 800-804`,
  `F/consumers.md` 1.3): if C8 shows 1.74M records/s on one core.
- **A companion ARRAY** mirror of the status words (the 1533 binding), for loaders that want a
  separate map.
- **Abandoning a stuck slot** (commit by compare-and-swap, quarantine); several consumers;
  variable record sizes; helper 130; a warp-level reservation with a constructed mask; scanning
  straight into the registered segment (rests on a reading, so only as a checked path).
- **Payload in registered host memory** (`host-payload`): only after its own first check 1 (the
  same routed writer, both placements), and then only in copy mode.

### 11.3 Out of scope

Changing 1527; draining inside a launch; anything that samples or thins records in the tool;
blocking when full; a GPU reader in another process; multi-GPU; `cudaDeviceReset` or a destroyed
context under the delivery (not handled, as for 1531, `F/delivery.md` gaps).

---

## 12 Risks, and what would falsify the design

### 12.1 Weakest points, most serious first

1. [v2] **The combination of 2.3, 4.4 and 4.5** (lap bits in the reservation word, the take by
   compare-and-swap, the `done == n` quiet test) has now been reviewed by seven lenses and
   explored in two models. What they found in it: the table as printed lost a reopened lap for
   good (row O1 without `lap[it]++`), published OPEN twice, let a counters-only pass take
   records and had a self-check that could not be computed; all four are repaired here (4.3,
   6.2) and the repaired rules show no violation in any bounded run (C3). What stays open: the
   switch table, the room rules of 4.2 and the stuck-slot definition of 4.5 are **new in this
   revision and were seen by no reviewer** [v3: until the verification round, whose protocol
   verifier found the table encoded in the model as written and whose accounting verifier
   recomputed the room rules at the default and the smallest queue]; the room rules and the stuck slot are outside the
   state model. Falsifiers: a counterexample in a rerun of C3; any of TAKE_FAULT, CHAIN_FAULT,
   TAG_MISMATCH, UNACCOUNTED_MAX, DROP_NO_ROOM above 0 in C6 or in the field. **No field
   falsifier exists for the payload half of the reuse chain** (5.4): a hole in link (a) or (b)
   could deliver a record with the commit word of one lap and payload words of another with
   every one of these words at 0. Only C6's harness, whose records carry a check word, sees it.
   [v3] The verification round found two major holes in the exit sequence (a second counting
   pass that could take a record already booked as lost, and a stop condition that one slot
   that never commits held to the deadline) and repaired both; the exit runs were repeated
   with more closing passes (C3).
2. [v2] **The reuse chain has two composed links** (5.3 a, b). The memory-model reviewer read
   both as literal applications of the quoted clauses (with one reading in (b) when a task that
   is not a kernel stands between two reader kernels). If the user judges otherwise, the
   fallback for either link is the per-slot claim (one more atomic per record), and for (b)
   also reader state passed from pass to pass through the agent; neither stops the design
   (C1, corrected: SYNTHESIS.md had "no storage may be reused inside a run" for (b)).
3. **The writer's cost on a real kernel is unmeasured**: a value-returning `atom.acq_rel.add`
   contended by shard was never timed there (its SASS adds `CCTL.IVALL`, `F/basis.md` 4.3), and
   every figure in 3.5 is a sum of parts. Falsifier: C5's kept-path rule [v3: as C5 states it:
   clearly above 2 ns per every-thread record on either every-thread cell, or clearly above
   10 ns per lane-0 record on tg128 lane 0, where a value within the resolution of a threshold
   counts as above it]: the build stops there and the question goes to the user. [v2b: SYNTHESIS.md called this a
   falsifier here and "report before building" in C5; C5 now has the outcome.]
4. **The drop path is A3's hot path** and its 0.060-0.068 ns is a sum of three figures measured
   separately; each 0.01 ns is 1.15% of A3. Even as estimated A3 is 7-10% below the probe alone
   writer only, and 9-11% with the pass term at C4's limit [v2b]. Falsifier: [v3] C5's drop
   path clearly above 0.10 ns per attempt (d - r > 0.10); C5 then takes the inline form if C2
   allows it and it is cheaper by at least 0.012 ns in both passes, and stops otherwise. A
   value not clearly at or below 0.09 and not clearly above 0.10 goes to decision 13.
5. **No pass that moves records was ever timed**, and nothing shows that a timer-driven pass
   completes inside a tg128 graph replay. If passes complete only per replay, A2's kept share at
   the default is 12% or less [v2b], A7 is buffer-limited, and designs with more usable
   capacity per byte (a single ring, a pool) would have done better. Falsifier: C4's third
   region (an achieved period above 5 periods, 10 ms at the default).
6. **One word for the whole device** (the provisional `NSH` = 1) is the worst contention key
   (up to 128 warps within 1 us on p32, `F/shardload.md` C.2). If C5 moves the default to 8
   shards, A1's memory rests on an allowance and the per-process total order is gone.
7. **Half of the device memory is usable between two seals** (2.6).
8. [v2] **A writer that never commits** degrades its shard for the life of the process, and [v3, final check] a second such lane in
   the other buffer closes it for good (4.5); two in one buffer do not. Counted, visible, not repairable in stage one. One such slot also
   stops SYNCS_COVERED, A9's only certainty signal, until an application context synchronize
   lets it be classified stuck, and for good in an application that never makes one; and it
   keeps one pass per synchronize gap running while the application synchronizes [v3: and the
   queue has room for a scan kernel] (4.5 lists
   all of it; decision 9). Whether llama.cpp makes context synchronizes is not recorded (C7).
   [v2b] A milder form may be common, the late slot: the first scan follows its seal closely
   (the two kernels are enqueued back to back; [estimate] microseconds, never measured), so
   under load some slots reserved just before the seal may not be committed, or not visibly
   so, yet. Their buffer then stays retired for a pass: one held seal (row B1) or one closed
   period (B2, O1) per event, and DROP_FULL_PENDING or DROP_CLOSED grows. No first check before
   the build can give its rate on a real workload (C4 has no writers, C5 no reader, C6 no
   application); C9 measures it and holds the rule between the two remedies. The remedy
   SYNTHESIS.md offered here, "scan the buffer sealed by the previous pass before sealing the
   next", does not work as a drop-in: with two buffers and the kernel order of PS3 (switch,
   then scan) the buffer sealed in the previous pass is never FREE at the switch, so every
   second pass would be B1 or B2 (the interleaving reviewer's remark). It needs the reversed
   order, scan then switch, which is a change of the pass protocol (11.2). Closed mode itself
   is priced in section 8.
9. [v2] **Four classes are visible and bounded for records but not counted** [v3: three in the
   second revision] (6.4): a killed
   process; a pass that fails or never completes; and the attempts of application kernels that
   run after the counting pass of a normal exit (all refusals; SYNTHESIS.md did not declare this
   one and published EXIT_DELIVERY = 1 as exactness). Only in-call delivery shrinks the first
   two. A killed process without a producer slot is seen only after the fact (2.5). [v3] The
   fourth: a live process whose producer claim another process took after a liveness test
   found it dead (CLAIMS_LOST, LOST_WITH_CLAIM); besides its uncounted later attempts, a frame
   copy under way at that moment can overwrite the new owner's first frame (decision 24).
10. [v2] **Readings**, complete in 5.8: shared with 1531-1533 are the driver's `cuStreamQuery`
    and `cuStreamSynchronize` edges (D9), the CPU load of staging, first use (a memset's bytes
    as writes), and the hop through the hook's counter; this design's own are a non-kernel task
    between two reader kernels when staging is in device memory, and the stuck-slot
    classification, on which no safety property rests. One memory synchronization domain is read
    at start-up. The staging alias is removed by 4.6. **A precondition that nothing checks**: no
    mixed-size data race anywhere in the process's GPU program (5.1); a probe that makes a plain
    64-bit access through a 1531 or 1532 lookup result would void the model for the whole
    process.
11. [v2b] **The fail-closed route** leaves a whole fatbin unprobed, including probes on other
    maps (6.5; decision 21). The late attach path, which the author of SYNTHESIS.md had not
    read, ends the same way (the buildability reviewer read it). Besides the refusal there
    are routes that leave a fatbin unpatched with a log line only; they get a status word
    through one listener (6.5), which is new code on the attach side.
12. **The kept records are a biased sample** (6.3).
13. **One delivery thread per process**: a long stream pass delays the same process's 1531 and
    1533 deliveries (one stream, one mutex, `F/delivery.md` a4).
14. [v2b] **A queue of two buffers** holds a shard as soon as the consumer is about 1.5 buffers
    behind [computed, FIG-9, by room rule 3: grants stop above `Q` - FINAL_RESERVE - WRAP - G =
    793,208 B used, and a dense buffer of 16-B records is 524,336 B: 1.51 buffers, 49,572
    records; SYNTHESIS.md printed 1.3]; `consumer-first` asked for four. C8's rule.
15. [v2] **COUNT with a reader that does not run.** Nothing lowers COUNT while a pass is in
    flight or after the reader failed (2.3). A wrap then needs 2^58 adds that all passed a stale
    W1 hint on one shard (3.67 years at A3's peak rate [computed, 2.3]); with one stream the
    [inferred] bound of 5.5 keeps it at one kernel's threads. It is the one event in the model
    that delivers a wrong record, and no fault counter sees it. The 48 bits of SYNTHESIS.md gave
    31.4 hours, in the same states for which R.1 rejected `host-payload`'s 44 bits.
16. [v2] **The room rules (4.2) are arithmetic nobody reviewed.** They were enumerated on
    narrowed queues (C3) and recomputed for the reviewers' cases; the state model does not
    contain them (its credit is one bit). Falsifier: DROP_NO_ROOM above 0, or a frame that
    overruns unread data in C8's consumer check.
17. [v2b] **The pass term is unmeasured** (section 8). Every tokens/s figure of this document is
    writer only; C4's acceptance limit is 2 points on tg128 and 1 on pp512, and the whole is
    first measured in C9, possibly only after the first milestone of the build. Falsifier: C4
    above its limits at every tested period, or C9 below section 8's ranges.
18. [v2b] **The consumer's capacity under load is unknown**; 19M records/s is a lower bound from
    a run that was limited by production. A7's binding order, the queue size and A4's
    all-delivered configuration wait for C8 (d).
19. [v2b] **The second revision's own additions were seen by no reviewer**: the record timer's
    hold-off, the definition of `overshoot_after`, the frame number with FRAME_GAPS, the
    listener for unpatched fatbins, CLAIMS_LOST, the 8-byte status words with a per-thread
    lookup buffer, and the rewritten rules of C4, C5, C8 and C9. None of them changes a row of
    4.3, a room rule or an exit step, so the state model's result stands (C3); none has been
    built or run.
20. [v3] **The verification round's own additions were seen by no reviewer**: the exit's stop
    rule after a round of rescans without a take, its deadline reserve of 0.2 s [estimate] and
    the second counting pass as a switch kernel alone; where the exit charges a taken record;
    the cadence rule while no scan kernel can run; the in-call cap of four passes [inferred];
    the copy owed to PS0 and READER_STATE 4; STATE and GENERATION in one word; the idempotent
    fold with two banks per slot; LOST_WITH_CLAIM and the claim checks of PS1 and PS5; the
    rewritten C5 drop-path regions and the block width of C8 (e) and C9. Of these only the
    exit's stop rule is in the state model (C3).

### 12.2 What is deliberately not better than today

A tool whose map or size is not constant at patch time gets counted refusals, not records. One
consumer per map (decision 20). Stage one's record path is a bpftime-only poll. [v2b] A record
that is not 8-aligned on the probe's stack is delivered today and refused here, counted
(decision 16). Through the old poll symbol an unmodified loader is shown loss as a log line, as
today, and no more (7.3).

### 12.3 Estimates in this file that no first check replaces

[v2b] The build size (10.5). The cost of two streams adding to one shard at once (A5: C6 counts
under two streams and does not time). The claim check's three system calls per pass
([estimate] 3-15 us [v3: three checks per pass now, 9-45 us]; the C4 shim holds no claim, so
it is first seen in the build's PASS_WORK_NS). [v3] The exit deadline's reserve of 0.2 s for
the counting passes (6.4) and the block length of 500 passes in C8 (e). The shim's and the batch poll's rates under a real producer (C8 measures them
against a CPU producer thread). How often a kernel is torn down between W2 and W4, which
decides how often closed mode (section 8) is entered at all: no check can produce that rate.
The in-call cost of a record-moving pass, which SYNTHESIS.md listed here, now has a cell and a
rule (C4 g); the combination of writer, reader and application has C9, which may have to wait
for the first milestone of the build.

### 12.4 Figure ledger: what I verified, and what is untraced

Opened by me for this file (path and line are in the text, tagged [verified]): the compiled
atomic forms (grep over `P/attach/nv_attach_impl/devhash/devhash.cu`, `P/runtime/src/bpf_map/gpu`,
`W/step0b/*/build`, `R/hash-round1-20261126/c3/forms.ptx`: no `exch` with a written semantics
other than `.relaxed`, no `atom.acquire...add`; `atom.acq_rel...add` 74 times; `atom.acq_rel...cas`
once; `atom.release...cas` 46 times; `atom.relaxed...cas` 176 times [v2b: 187 by the figures
reviewer's count and by my own recount over the same file set; the other counts reproduce, and
`atom.acquire...cas` occurs 24 times]); `devhash.cu:132`;
`syscall_context.cpp:911, 969-970`; `MM:493-507, 679-682, 751-755`; `RT:479, 537-538, 822-837,
1099, 1325, 1838-1853`; `nv_attach_impl.cpp:1054-1055`; `TR:25-29`;
`bpftime_shm_internal.cpp:1785`; `bpftime_shm.hpp:150-158`;
`P/runtime/src/bpf_map/gpu/README.md:168`; `R/map-model-proto-20261116/README.md:38, 218-221`;
`R/hash-round1-20261126/README.md:45-47`; `R/hash-build-20261127/s0/S0.2-result.md:22-24`;
`R/rec-current-20261128/README.md:46-48, 54, 57-59, 110-112, 117, 134-135, 157, 159-161,
194-195, 210, 217, 245, 250-252`;
`R/step0-checks-20261115/README.md:84, 98, 115`. All `F/...` references are to the readers' reports,
which I read in the digest and, for `basis.md`, in full for sections 1-6.

[v2] Opened for revision 2: `T/ptx-isa.txt` L5672, 7187, 7385, 7443, 7493, 7497, 7499, 7501,
7503, 7593-7597, 7719, 7752, 7754, 26537-26551 and the same clauses for P92 and P93 in the 13.2.2
copy (L7159, L5451); `T/cpg-asynchronous-execution.txt` L556; `RT:372-417` (`stack_slot`,
`has_frame`); `TR:525-590` (helper 25, the non-1527 branch at 534-537, the byte copy at 575-577);
`MM:664-684, 852-882, 962-984`; `P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:630-650, 694-716`;
`P/attach/nv_attach_impl/probed_launch_activity.hpp:40-100`; `F/delivery.md` a3; `F/basis.md`
sections 1-3, 5-7; `F/consumers.md` 3.1; `c3/recmc.py`, `c3/recmc_runs.py`, `c3/README.md`
completely and the result lines of `c3/recmc-output.txt` (which ends inside run P2, without a
summary). Taken from the reviewers and not opened by me: the ptxas run on the exchange forms
(MM-2), the clang output and the PTX dumps behind the alignment finding (BLD-1), `MM:583` and
`MM:1210-1216, 1428-1433` (MM-4), `nv_gpu_device_hash_map.cpp` (the claim code, R2, R3),
`R/map-model-proto-20261116/README.md:110` (the `pt_exitfast` row, R1), `F/delivery.md` a7.
Every figure the model or the room arithmetic gave is from `c3/v2-output.txt`.

[v2b] Opened for the second revision (the lines are in the text, tagged [verified] inside
`[v2b]` passages): `R/rec-current-20261128/README.md:40-62, 100-262` and `analysis-llama.txt`
(the p32, pp and tg sections: `none-w`, `none-t`, `o-word`, `rec-w`, `rec-t`, and the bracketed
resolutions); `R/step0-checks-20261115/README.md:78-90, 98-105, 124-130` and
`e6-drain/README.md:130-136`; `R/map-model-proto-20261116/README.md:30-40, 104-114, 144-150,
208-224`; `R/step0b-checks-20261116/c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md:8-48,
86-100`; `R/hash-round1-20261126/README.md:38-54`; `R/probe-cost-20261117/README.md:198-216`;
`F/basis.md` sections 4 and 5; `F/shardload.md` C.0, C.1d, C.4, D.5, E; `F/delivery.md` a3, a4,
b5, c9 and its gaps; `F/consumers.md` 1.7, 3.1 and lines 125, 432, 448; `F/external.md` 11.2;
`F/DIGEST.md` (its headings and lines 13, 51, 68, 106); `TR:525-540`;
`nv_gpu_model_maps.hpp:120-136`; `MM:88-124, 745-764, 824-846, 1015-1018, 1282-1293`;
`nv_attach_impl.cpp:1045-1060, 1186-1230, 1246-1276, 2085-2101, 2576-2608`;
`nv_attach_private_data.hpp`; `probed_launch_activity.hpp:36-105`;
`nv_gpu_device_hash_map.cpp:20-24, 55-75, 262-300, 505-545, 724-738, 983-1006, 1056-1069`;
`RT:1312-1330`; `bpf_attach_ctx.cpp:194-198`; `map_handler.hpp:402-406`;
`bpf_attach_ctx_cuda.cpp:676-690, 776-784`; `per_cpu_array_map.cpp:196`;
`W/proto/rec/pt_loader_rec.c:33-36, 264-270, 306-316, 408-428`; `kernelretsnoop.c:86-112`;
`nv_gpu_ringbuf_map.cpp:56-104`; `designs/consumer-first.md:796-806, 981-996`;
`designs/switched-buffers.md:862-912`; the cost judge's checks D1-D3 and the buildability
judge's drop-path rule in `panel.json`. Every figure tagged "FIG-n" is in `c3/v2-figures.txt`
[v3: FIG-1 to FIG-12; FIG-13 to FIG-19 are in `c3/v3-figures.txt`].

[v3] Opened for the verification round (the lines are in the text, tagged [verified] inside
`[v3]` passages): `P/attach/nv_attach_impl/nv_attach_fatbin_record.cpp:250-356` and
`nv_attach_fatbin_record.hpp:41`; `nv_attach_impl_frida_setup.cpp:310-360, 415-440`;
`P/runtime/src/attach/bpf_attach_ctx_cuda.cpp:630-680`;
`P/runtime/include/bpf_attach_ctx.hpp:160-176`; `RT:370-420`; `MM:930-946`;
`nv_gpu_device_hash_map.cpp:274-302`; `F/basis.md` 4.1-4.4; `c3/v2_runs.py` (its runner and
the exit substitutions), `c3/recmc.py:760-1000` (consume and moves), `c3/v2-figures.txt` and
the room and V3 sections of `c3/v2-output.txt`. Every model figure this round quotes is from
`c3/v3-output.txt`; the listener wrapper in `nv_attach_impl_frida_setup.cpp`, listed below as
untraced by a reviser, has now been opened.

[v2b] **Traced by the figures reviewer.** SYNTHESIS.md listed the following as untraced. The
figures reviewer opened every one (`refute-findings.md`, lens F, "12.4 untraced items, each
traced"); where a reviser opened the source as well, the paragraphs above name it. Result per
item:
- the size of the 1533 round (35 files, 11,799 inserted lines; 10.5): **holds** (`git diff
  --shortstat 7d02d677 004216068`, his run);
- `MM:101-116, 143-147, 207-209, 275, 424, 433-437, 459-463, 468-488, 493-507, 612-619, 679-682,
  689-709, 751-755, 889-894, 977, 986-996, 1296-1304, 1419-1437` and `TR:25-29, 71-95, 265-277,
  529-585`: **all hold**. `MM:1296-1304` takes the device pointer with
  `cuMemHostGetDevicePointer`, so today's pattern does not assume equal pointers (4.6);
- `nv_attach_impl.cpp:1018-1055, 1250-1264, 2580-2588` (what a throw of the pass leaves behind)
  and `test_gpu_devhash_device.cpp:2946-3027`: **hold**;
- `R/step0-checks-20261115/README.md:39` (76,032 warp gaps of about 2.5 ms) and
  `R/hash-round2-20261127/README.md:9-28` (the precheck argument): **hold**;
- "C5 table row 5" (`R/step0b-checks-20261116/README.md:85`): **holds**; its class cell reads "D
  for copy after copy" and its relied-on column names a copy ordered after the writer's
  completion;
- the rule "a one-lane instruction costs about 32 times the per-thread figure": **holds for
  fences only**; 3.5 now states it as an upper bound with the measured ratios;
- 720,896 threads as llama.cpp's largest launch, and "one stream": **one stream holds** for the
  three census kernels (`F/shardload.md` E.7); **720,896 does not**: it is mul_mat_vec_q's
  largest launch, llama.cpp's is 4,194,304 (5.5 corrected);
- the figures quoted from the designs' own arithmetic (`host-payload`'s 13-26% and 14.3-28.6
  ms, `lane-slot-owned`'s 20.0 MiB, `chunk-pool`'s 9-15%, `switched-buffers`' 8.55 MiB,
  `consumer-first`'s 10.52 MiB and four buffers): **all present in their sources**;
- `W/proto/rec/pt_rec.bpf.c:133`, `kernelretsnoop.c:89-111`, `pt_loader_rec.c:268-330`: **the
  lines hold**; what SYNTHESIS.md concluded from the last does not (that loader polls only a
  1527 map; 7.3);
- `R/step0-checks-20261115/e6-drain/README.md:28-42`: **the claim holds, the lines do not**:
  they are the method section; the figures are at `:134-135` and at
  `R/step0-checks-20261115/README.md:103` (7.1 corrected);
- he also re-opened the items SYNTHESIS.md tagged [verified] (all hold) and matched every quote
  number used in sections 3-7 against `F/basis.md` section 1 (the quoted words match).

[v2b] **Still untraced by a reviser** (taken from a reviewer or a reader's report, who did open
them): the ptxas run on the exchange forms (memory-model reviewer); the clang output and the
PTX dumps behind the alignment finding, and the throw sites `RT:42, 85, 529, 596, 630, 637,
1313, 1452, 1461, 1845` and the late listener wrapper in `nv_attach_impl_frida_setup.cpp`
(buildability reviewer); `MM:583, 1210-1216, 1428-1433` (memory-model reviewer); `F/delivery.md`
a7; `P/runtime/src/handler/perf_event_handler.cpp:479-527, 740-766, 800-804` (`F/consumers.md`;
the figures reviewer confirmed only that the first range is the cited code);
`W/proto/rec/pt_rec.bpf.c:133`; the census databases `W/llama/census/*-graph.sqlite` (whether
they hold the synchronize calls is the first question of C7).

---

## Rejected, and why

[v2] In R.1 and R.2, "4.2 P0", "P1", "P3", "P5" and "P6" are the pass steps that 4.2 now labels
PS0, PS1, PS3, PS5 and PS6. Rows and bullets that were changed in substance are marked.

### R.1 Designs not taken as the base

- **`host-payload` (payload in the registered segment).** (1) In-place consumption lets the tool's
  process read GPU-written memory on inference I1, which no fetched text states; the design
  itself says a strict rule 1 means copy mode, and then "no second copy" is not delivered. (2)
  The host read needs a completion proof from launch hooks; `cuGraphLaunch` and
  `cuLaunchKernelEx` are hooked nowhere today (my grep over `P/attach/nv_attach_impl/*.cpp` finds
  neither name), 99.2% of tg128's kernels run in graph replays (`F/delivery.md` a3), and the
  proof delays publication by 14.3-28.6 ms there, so its default pool stores 13-26% of A2 (its
  own arithmetic). (3) It has no rule for a turn whose wait reaches the deadline; the
  correctness and buildability judges both constructed the interleaving in which two shards hand
  out slots of one chunk. (4) Its routed immediates do not fit `map_info`. (5) A 44-bit count
  with a dead reader. Kept from it: the bit order of the shard word, ATTEMPTS as a published
  word, and its placement check as a later, separate question (11.2).

  [v2] On reason (5): it is a difference of degree, not of kind. This design has the same
  dead-reader states (a pass in flight, a failed reader) in which nothing lowers its count; its
  count had 48 bits in SYNTHESIS.md, 16 times `host-payload`'s, and has 58 here (12.1 item 15).
- **`lane-slot-owned` (one in-order head/tail ring per lane slot).** In-order publication: a
  reservation left open by one kernel's lane withholds the committed records of other kernels
  behind it in that ring without bound (its case I5), which BRIEF section 3 and `F/basis.md`
  section 6 item 9 rule out; the damage is bounded only by measured residency (no two warps on
  one (SM, warp slot) within 471.8 us), which no document promises. The ring length is one
  number per map and cannot follow lane usage (a factor of up to 32 between a lane-0 tool and an
  every-thread tool); the default allocates 20.0 MiB; SYNCS_COVERED is written unconditionally;
  with a full queue its counters stop advancing; its protocol does not move to a coarser key.
  Kept from it: device staging with a stream-ordered copy (4.6), the reader's thread-to-storage
  map fixed by launch constants (4.3, 4.4), the adaptive pass size (4.2 P3).
- **`chunk-pool` (shared pool of chunks).** The chunk change (claim, open, publish, undo, free)
  is argued by hand over three shared words, with two unconditional exchanges whose precondition
  cannot be checked at run time and a claim scan that is lock-free, not wait-free (a watchdog
  exit inside an application kernel); the design itself asks for an exhaustive exploration that
  has not run. The commit is a count per chunk, so one stalled lane withholds up to 63 committed
  records of others and they cannot be delivered partially at exit. Two shared read-modify-writes
  per kept record and three loads on the drop path (A3 9-15% below the probe alone, the dearest
  of the six by the cost judge's table). Its refusal counter is one array per module, not
  attributable to a map, and needs a registry that does not exist. Kept from it: "a launched pass
  is never abandoned", status words advanced by deltas, the consumer check's rule (C8), and the
  bound on the sum as a later option.
- **`single-ring` as the default** (kept as the fallback protocol of C1). Two read-modify-writes
  per kept record (the device-wide add and the slot claim); a scan and a CPU walk proportional to
  the ring at every delivery; a gate that opens into slots the scan has not freed yet; "no scan
  while staging holds records" freezes every drop counter exactly when the consumer is absent
  (the reader-side judge's confirmed break); an unconditional free; an uncounted -ENODEV. Kept
  from it: a burst known from the grid (the provisional single shard), the self-check word, the
  rule "no pass earlier than 4 times the last pass's duration", the loss callback's shape.

### R.2 Break ledger: every break and must-fix against the two kept designs and the grafts

| judge, design | break or must-fix | answer |
|---|---|---|
| correctness, `switched-buffers` | records gathered into staging and never consumed are in no term | declared and bounded: IN_FLIGHT, IN_FLIGHT_BOUND, READER_STATE (6.2, 6.4) |
| [v2] | `atom.acquire...add` and `atom.acq_rel...exch` never compiled | the writer uses the shipped `atom.acq_rel...add` (3.2); the exchange is `atom.acq_rel.gpu.global.exch.b64`, which the memory-model reviewer assembled for sm_87 (the `.u64` spelling of SYNTHESIS.md is not a form); its SASS is read in C2, with a compiled compare-and-swap fallback |
| [v2] | the commit tag carries no lap; no run-time net for the inferred chain | answered in half: lap bits in the reservation word and the commit word and CHAIN_FAULT check the commit word (2.3, 5.4); the payload half of the chain has no run-time net and rests on links (a) and (b) (5.4, 12.1 item 1, decision 15) |
| | a lane that never commits retires its buffer for good | kept as the stated policy of stage one, visible (4.5); decision 9 |
| | the position sits below the selector | COUNT in the high bits (2.3) |
| [v2] correctness, `consumer-first` | a carry of the 32-bit count selects the other buffer; detection only | 58-bit COUNT above the selector; clamp by compare-and-swap in every row that does not exchange the word (2.3 says when nothing lowers COUNT); the [inferred] bound of 5.5 |
| | taken-stamp collision after an epoch wrap | no taken stamp: the take writes 0 and `done` counts takes (4.4, 5.4) |
| | one stuck slot stops the whole producer when `NSH` = 1 | the close, scan, reopen cycle (4.3 B2, O1; 4.5) |
| | an outstanding delivery that never completes | as the first row |
| correctness, grafts | `single-ring`'s unconditional free rests on an unprotected inference | the take is a compare-and-swap; a failed take is counted and never raises `done` (5.4) |
| | staging alias (D5 against D6) | the rule of 4.6 |
| [v2b] cost, `switched-buffers` | the call is missing from the drop price; lane-0 low ends have no source | the call is a part of every row of 3.5; the lane-0 rows are printed with the bound as their upper end and say that nothing was measured for their lower ends |
| [v2b] | A2's 16.4M/s assumes a completed pass every 2 ms | two branches in section 8, branch (i) with both of its conditions (completion within the period, own CPU work at most 0.5 ms); C4's rule covers every achieved period |
| [v2b] cost, every design | "no design's tokens/s contains a delivery term" (the judge's check D1 calls it "the term missing from every design's tokens/s") | not answered in SYNTHESIS.md. Section 8 now prints every figure as writer only, with the figure at C4's acceptance limit beside it; C9 measures the whole |
| | power-of-two capacity times headroom 2; 8.55 MiB with one missed pass | no rounding; one shard needs no headroom: 3.78 MiB (2.6) |
| | a 1 ms synchronize gap doubles the passes | 2 ms, plus the 4-times guard (4.1) |
| [v2b] | closed mode is in no case figure | priced for a slot that never commits in section 8 ("Closed mode, priced"); the rate of late slots is unknown until C9 |
| cost, `consumer-first` | no record timer; A2's "60% accepted" | 2 ms record timer (4.1); two branches |
| | 10.52 MiB default, 6 MiB of it queue | floor 32,768 and `QB` = 2: 3.78 MiB; the disagreement on `QB` goes to C8 and decision 11 |
| | the scan launches one thread per slot of `CAP` | strided scan with an adaptive thread count (4.2 P3) |
| | "all delivered" on A4 | restated for a two-buffer queue (8, A4) |
| buildability, `switched-buffers` | the fail-closed rule has no hook where it was put | the pre-pass writes the refusal word; the pass throws only for a refused map (6.5) |
| | queue size needs the SM count, which the server does not have | `NSH` comes from the declaration (2.1) |
| | `L` in `map_flags` bits 0-2 overlaps uapi bits | `map_extra` (2.1); no lane groups in stage one |
| | lookup shape; a non-plain block must go to the trampoline | 7.2; 3.1 |
| | a counters-only process needs a delivery registration | 6.5 |
| buildability, `consumer-first` | a non-plain block both throws and is counted | counted, not thrown on; the one exception is a process in which a stream map was refused (3.1) [v2b] |
| | PRODUCERS_REFUSED cannot be set from the pass | written by the pre-pass (6.5) |
| | the consumer wake needs the suppression scope | 4.2 P5 |
| | the drop path sits behind a call | stated for stage one; the inline form has a rule (11.2, C5) |
| | "size differs" forces declaration changes | size at most `S`, carried in the commit word (3.1) |
| reader side, `consumer-first` | SYNCS_COVERED written while covered records are still on the device | only on a complete pass (4.2 P6) |
| | the perf view's 4-byte update and status keys 0-5 share numbers | status keys from 0x40000000; the queue format is not declared final for that view (7.2, 7.6) |
| [v2b] | the split of DROP_FULL is by interval | exact as sums. Placed per lap only for the overshoot part, which is the small part under overload; the hint part, and with it nearly all of the loss, is split and placed by pass interval (2.4, 6.2, 6.3) |
| reader side, `switched-buffers` | a non-owner's pass sums only one column | it sums every row (2.5, 6.5) |
| | no rule for a successor owner's counts | deltas; the dead owner's totals folded into map-level words (6.4) [v3: folded idempotently into two banks per slot, which the map-level lookup sums] |
| | the budget has no default; the per-pass cap binds before the consumer | server floor with a byte cap (2.1); stated in A7 |
| | one in-call pass rechecks at most 64 late slots | no late area: a rescan covers the whole buffer; in-call passes repeat (4.2); A9 conditional on SYNCS_COVERED |
| reader side, all | counters must keep advancing with a full queue and at exit | a pass on every due trigger [v3: that can launch a scan kernel; otherwise counters-only passes at 20 / 200 ms, 4.1]; counting pass at exit (4.2 P1, 6.4) |
| | no time window may be claimed for the kill class | none is (6.4) |

Dropped without replacement: lane groups per SM in the declaration (`switched-buffers`); the
`todo` bitmap and the 64-entry late area (`switched-buffers`; replaced by rescans); the
per-process directory default of four slots (`single-ring`; `NP` is the user's decision 10); the
stats symbol named after gpu_ext's (`chunk-pool`; the struct's definition was never found,
`F/consumers.md` gaps).

[v2b] Raised by a source design or a judge and left without an answer in SYNTHESIS.md (the
completeness reviewer's list); each now has its line:
1. A bytes-per-pass budget apart from the buffer size (reader-side judge, from `chunk-pool`):
   later (4.7, 11.2); in stage one `E` is both, and A7 says so.
2. A gapless per-shard sequence as a consumer-side self-check (reader-side judge, from
   `lane-slot-owned`): adopted in another form. Epochs cannot be gapless (a lap none of whose
   slots commits writes no frame), so `seq` numbers an owner's frames without gaps and the
   polls count FRAME_GAPS (2.4, 7.2).
3. The relaxed-capture scope for the staging copy, stated for the in-call path (buildability
   judge): adopted (4.2 PS3).
4. `consumer-first`'s check T0 (CPU only, from the census: launches and records between two
   synchronizes and per 2 / 20 ms window): adopted as the first step of C7.
5. `switched-buffers`' K7 threshold, 10^-4 of seals: replaced by C9's rule at 1% of passes,
   with its basis there (a tg128 item has about 7,000 passes, so 10^-4 is less than one event
   per item and cannot be read from one).
6. A payload-free in-call pass as the cheapest in-call delivery (cost judge): later (11.2).
7. `lane-slot-owned`'s start-up check for probed kernels on a second stream: not possible for
   graph launches, which are not hooked; carried as a stated condition (5.5).
8. The buildability judge's drop-path rule ("call-only at or above 0.90 of the probe alone",
   else the inline form enters stage one) against C5's band, in which stage one proceeds at up
   to 12% below [v3: up to 12.5-14.3% writer only at the band's measured edge of 0.12 ns,
   FIG-14; where the band ends is decision 13]: the difference is decision 13's option (b), and
   C5 says what it means in ns.

---

## 13 First checks, with decision rules written now

[v2b] Ordering principle: first what can replace the protocol (C1-C3), then what sets parameters
every acceptance case depends on (C4, C5), then what confirms on the GPU and sizes the defaults
(C6-C8), then the whole together (C9). C1 is a review; C2 needs ptxas, PTX dumps and three
attribute reads; C3 runs on the CPU and has been run twice (below) [v3: and its exit runs a
third time, in the verification round]; C8 runs on the CPU, its
part (d) beside a running llama-bench; C4-C7 use standalone harnesses or the PTX override
directories (`BPFTIME_CUDA_PTX_OVERRIDE_DIR`, `F/delivery.md` c9), with the block borrowed from
a 1531 map's device copy. None of these needs a bpftime build. C9 may need the first milestone
of the build; it says when. Apart from C3 none was run for this document.

[v2b] **Every rule below has an outcome for every result, "within resolution" included.** Timed
checks follow the rec-current rules (two passes, zero point `none`, resolution stated). A
threshold is not set finer than the resolution that method has shown on the cell where the
rule is read:

| cell | attempts or records per timed run | resolution shown | source ([verified]) |
|---|---:|---|---|
| tg128 mul_mat_vec_q, every thread | 3,137,339,392 | 0.02 ns per attempt against the zero point, for items near the zero point (`rec-t`, which ran 50 times slower, showed 2.69); 0.012 ns between two override forms of one session | `R/rec-current-20261128/analysis-llama.txt`, tg section (`decl`, `empty`, `none-t`: "[0.02, A/A]"); `R/probe-cost-20261117/README.md:213-216` ("below 0.012" is not resolved) |
| tg128 mul_mat_vec_q, lane 0 | 98,041,856 | 0.67 ns per attempt | same file, tg `none-w-aa` |
| pp512 RoPE-K, every thread | 11,534,336 | 0.12-0.17 ns per attempt | same file, pp `none`, `none-aa`, `decl`, `krs-def` |
| pp512 RoPE-K, lane 0 | 360,448 | 4.95-5.54 ns per record | same file, pp `rec-w`, `rec-gx` |
| p32 rms_norm, every thread | 705,536 | 0.19 to 1.26 ns per attempt (1.04 for `rec`) | same file, p32 section; `README.md:110-117` |
| llama-bench tokens/s against no shim (the method of C4) | | 0.6% with 3 rounds; 0.19% spread with 6 rounds | `R/step0-checks-20261115/README.md:84, 104` |
| p32 tokens/s between two passes of one item | | up to 2.3% | `analysis-llama.txt`, p32 `decl`: 1,350.11 / 1,381.56 |

[v2b] Reading rule, used by every timed rule: d is the measured value, r the resolution of its
cell from this table, or the difference between the check's own two passes if that is larger.
"Clearly at or below T" means d + r <= T; "clearly above T" means d - r > T; anything else is
"within the resolution of T", and each rule says what happens then. Count ratios (shares of
passes) carry their own statistical width, given where they are used.

- **C1, the two composed links of 5.3, decided on the text before any run.** (a) Does a release
  exchange synchronize with a later acquiring add whose read reaches it only through other
  writers' adds (P43, P45, P46)? (b) Do P48, P47, P48 order an earlier reader kernel's acquires
  before a later reader kernel's exchange?
  - Both accepted as compositions of quoted clauses: the design as written (one shared
    read-modify-write per record).
  - [v2] The memory-model reviewer's reading, recorded as input to the user's judgement
    (decision 15): (a) accepted as a literal application of P45 and P46; (b) accepted, literal
    between kernels (P48 twice, P47, transitivity P54-P56), with one reading when a copy or
    memset task stands between two reader kernels (5.3).
  - [v2] (a) rejected: the per-slot claim. After W2 the writer claims its slot with
    `atom.acquire.gpu.global.cas.b64` from the free value, and the reader's take becomes
    `atom.release.gpu.global.cas.b64` (both forms compiled); the claim reads the take's write
    directly (P44). One more read-modify-write per record (the pair cost 0.417 ns per thread on
    the lane's own slot, `F/basis.md` 4.1). Not "everything else stands", as SYNTHESIS.md had
    it: the commit word gets a third value, claimed and not committed, which the scan of 4.4
    must treat as not committed (as printed it would count TAG_MISMATCH), and a claim that
    fails needs its own counted return for the writer.
  - [v2] (b) rejected: also the per-slot claim. With it the chain from one lap to the next runs
    X's stores -> X's release -> scan acquire -> payload loads -> the take as a release
    compare-and-swap -> Y's claim, which reads the take's write directly -> Y's stores: no
    kernel end and no stream order is in it. What (b) carried besides, reader state from one
    reader kernel to the next, is then passed by value through the agent over the edges the
    staging hand-over uses anyway (P48, P50 / P52, P49). SYNTHESIS.md's rule here ("no design
    may reuse storage inside a run ... stop and re-plan") did not follow from its own fallback;
    and rejecting (b) outright would reject P48's "End of all threads in a kernel synchronize
    with end of the kernel", on which the hand-over to the CPU rests as well.
- **C2, forms, registers, call shape and board facts (no timing).**
  - [v2] Forms, assembled inside a `.func` at `.version 7.0` for sm_87, SASS read:
    `atom.acq_rel.gpu.global.exch.b64` (in no compiled text; `.exch` takes `.b32`, `.b64` or
    `.b128`, and the `.u64` SYNTHESIS.md wrote is rejected by the assembler for its type suffix
    alone, which would have sent this rule into its fallback over a spelling). The memory-model
    reviewer assembled the `.b64` form, with every other form of 3.2, 4.3 and 4.4, for sm_87
    without a diagnostic; what is left for C2 is its SASS (a strong exchange with the
    synchronizing instructions the `.acq_rel` add shows). Accepted: as written. Refused or
    wrong SASS: the seal becomes a bounded loop of `atom.acq_rel.gpu.global.cas.b64` on the
    peeked word (still one read-modify-write on the word): 4 tries, then the row is treated as
    HOLD and counted, so the reader never spins on writers. If no semantics-qualified exchange
    or compare-and-swap is accepted for the seal: C1's per-slot claim.
  - Registers: ptxas on the four llama.cpp kernels with the three-argument call. Warps per SM
    stay 48 / 8 / 36 / 48: go. A kernel loses a step: geometry from the block's header (two
    arguments), repeat. [v2b] Still lost: the build does not start on that basis; the writer's
    cost on that kernel is measured in C5 with the lost occupancy, and the user decides with
    that figure whether the type may attach to it (mul_mat_q is at the limit with 60 spills
    either way, 10.4). The same run with W0, W1, F1 inline decides whether the inline form of
    11.2 is allowed at all: any kernel that loses a step with it rules it out.
  - [v2b] Call shape. SYNTHESIS.md asked for a dump "with the pass switched on" because every
    helper-25 dump so far comes from builds in which the pass did not run. The pass copies a
    helper-25 block byte for byte today ([verified] `RT:1319-1328`: ids outside 1-3), so
    switching it on cannot change the block; only a tool's source can. What one dump is still
    for: a `pt_rec` build that also declares a 1530 and a 1531 map, and each surveyed tool, to
    confirm that call block 25 has a single-definition decimal `mov` for param1 and for
    param4, that param3 is `%SP` plus a constant that is a multiple of 8, and that the block
    passes the plain-block test. All yes for a tool: constant-map routing is its normal path.
    Any no: that tool's calls end as DROP_UNROUTED or DROP_ALIGN by 3.1, the tool is named in
    the report, and the pass is extended first only if it is one of the seven surveyed tools.
  - Board: memory synchronization domain count is 1, else the type is refused (6.5);
    `cuMemAllocHost` host pointer against `cuMemHostGetDevicePointer`: equal selects pinned
    staging, different selects device staging (4.6).
- **C3, exhaustive interleaving exploration on the CPU.** The control-word state machine of 3.2,
  4.2-4.4 as C11 atomics: 3 writers (one that never commits), 1 reader, `CAP` 2, COUNT narrowed
  to 3 bits and LAP to 2 so that wraps are reachable; the rows R, B1, B2, O1, O2; a pass left in
  flight; a full queue; an absent consumer; exit. Invariants: one writer per slot per lap; **a
  slot is taken at most once per lap**; the reader copies only slots whose commit word of that
  lap it read; a buffer is offered only when `done == n`; every attempt ends in exactly one
  count; the identity is exact at quiescent points; SYNCS_COVERED moves only on a complete pass;
  the drop words advance with a full queue and at exit. Rule: a counterexample that needs a wait
  or a new drop exit to repair removes the design; any other is fixed and the exploration rerun.
  Zero counterexamples is the entry condition for C4-C7. (A sequentially consistent explorer
  cannot test the links of C1; it tests the bookkeeping, which is where this synthesis is new.)
  - [v2] **Run by the review, on SYNTHESIS.md.** The seventh lens wrote this check as an
    explicit-state model (`c3/recmc.py`, `c3/recmc_runs.py`, `c3/README.md`: every step of 3.2,
    4.3, 4.4 and of the CPU's consume one atomic transition, breadth-first over all
    interleavings, any number of passes by closure) and compared it with an earlier model by
    another reviewer (`c3/xcheck.py`: identical projected state sets in all its cases). Its
    result: the table as printed fails (row O1 without `lap[it]++`: CHAIN_FAULT and a shard
    closed for good; OPEN published as the peek: ATTEMPTS overstated; a counters-only pass that
    takes records; row R with job words left untouched: a stall) [v3, final check: 12.1 item 1 lists the
    self-check that could not be computed as the fourth defect instead of row R's stall; both were
    found and both are repaired, so the review found five defects in all]; with those four readings
    repaired no closure run up to 18.9 million states showed a violation; a COUNT wrap is the
    one event that delivers a wrong record. None of the repairs needed a wait or a new drop
    exit, so by the rule above the design was repaired and the exploration is rerun here.
    `c3/recmc-output.txt` as it lies on disk ends inside its run P2, without a summary.
  - [v2] **Rerun for this revision:** `c3/v2_runs.py`, output `c3/v2-output.txt` (one core,
    771 s in all, exit status 0; no file of `c3/` was edited). Where each rule of the revised
    text comes from in the model:

  | [v2] rule of this revision (4.2-4.4, 6.2, 6.4) | in the model |
  |---|---|
  | [v2] row O1 as row S; OPEN = `left`; row O2's job under `late_ok`; no scan kernel in a counters-only pass; `hold` cleared at a close; an owed job is a FIRST job; row R gives the job this pass's number | existing switches of `recmc.py`: `o1='as_s'`, `open_gauge='post'`, `o2_late=True`, `co_scan=False`, `hold_reset='B2'`, `r_kind='first'`, `r_refresh=True` |
  | [v2] row R before row X; CLAMP and harvest in row R; `heldq` cleared at a close; row X's overshoot by the other buffer's state; the cumulative `taken` and the self-check one pass late; the identity checked at every quiet pass; closing passes until the word is closed and nothing is owed | substitutions: `v2_runs.py` reads the text of `recmc.py`, replaces 15 passages that each occur exactly once, each behind a new switch whose default is the old behaviour, and runs the result in memory |
  | [v2] `scan_pass` stored whatever the job; a job run only when `job_pass` is this pass; row X without a job when `n` = 0; A = `open` | not separate rules of the model, which does the equivalent: it marks the job as run whenever the scan kernel ran, refreshes the job words in every row, runs a FIRST job over zero slots, and reads the open buffer from the peeked word |
  | [v2] the three kinds of pass a shard can see: grant and late bit, late bit only, neither (4.2 room rule 3) | the model's three CPU moves per pass (`grants=(1, 0)` with `late_ok` 1, and `late0`) |
  | [v2] the room rules of 4.2 | not in the state model (its credit is one bit per pass, an over-approximation); enumerated separately as arithmetic, below |
  | [v2] `NSH` > 1 (grant and late masks, round robin, one scan kernel for all shards); the stuck-slot classification and the context-synchronize marks; the rescan back-off and every timer; SEQ, claims, kill, succession, several processes; EXIT_QUIET and the second counting pass; a failed staging copy; `epoch`, `ep[b]` and the order of frames; READER_STATE after two launch errors (the model lets a scan launch fail any number of times, a superset); more than one further closing pass for pending slots at exit (the text repeats them until PENDING is 0 or the deadline; the exit runs explore one) [v3: no longer: the stop rule changed and the exit runs V3k, V3bk, V9bk, V10k explore up to 7 or 8, which covers it in these bounds, for V3bk with at most one failed scan launch]; everything the PTX memory model allows beyond interleaving (links (a) and (b), late visibility). [v3] Also: the in-call loop of 4.2, its stop conditions and its cap of four passes (the model has no in-call loop); the bound of 2 x `NSH` x `CAP` after a failed reader (the model's kind for the in-flight bound checks the per-pass bound only, and READER_STATE is a superset that checks no bound); room rule 3's "a shard with an owed FIRST job is not granted" (the model may grant it; row R comes first, so no seal follows); the second counting pass in its v3 form (a switch kernel alone; that it takes nothing is the counters-only rule `co_scan=False` of every run); the exit deadline's share and reserve; where the exit charges a taken record (LATE_RESERVE or `avail`; the model's `exit_nofit` lets any staged record fail to fit, a superset); the copy owed to PS0 and the header check of PS5 (the model has no copy task); the claim checks of PS1 and PS5 with LOST_WITH_CLAIM, STATE and GENERATION in one word, the idempotent fold, the START frame that waits; the split of DROP_FULL's hint part by row (the model keeps one sum) | not covered |

  - [v2] **Is the patched model still the model?** With every new switch at its default it
    reproduces `recmc-output.txt` [v3: with the same state and transition counts; the state
    sets themselves were not compared, so "state for state" said more than was checked]: run A1 (its M1) 235,142 states and 573,585
    transitions, run A2 (its T0b, the text as printed) 239,114 states with CHAIN_FAULT at depth 34
    and the liveness failure, run A3 (its M3, exit) 2,797,196 states, all identical. Run A4 is the
    unmodified `recmc.py` under the v2 rules it has switches for: no violation in 346,022 states,
    and 480 quiet passes in row R with a published ATTEMPTS that is not exact, the hole the
    harvest of row R closes (control VC6).
  - [v2] **Runs under the rules of this revision.** `CAP` 2, COUNT 3 bits, LAP 2 bits, one shard,
    two buffers, three writers; "closure" = every interleaving with any number of passes;
    invariants (1)-(6) of `c3/README.md` (one writer per slot and lap; taken once and equal to
    what was stored; offered only when every slot of the last lap was taken; one count per
    attempt and the identities; nothing lost between take and consume; liveness with one writer
    stopped for ever), the cover test of A9, and the two kinds added here, SELFCHECK and
    ID1_quiet. Hints: fresh unless the row says stale (W1 may say "go" on a full or closed word,
    as a relaxed load may).

  | [v2] run | what | states | transitions | result |
  |---|---|---:|---:|---|
  | [v2] V1-closure-111 | closure, writers (1,1,1), credit granted or not; liveness | 184,427 | 452,997 | no violation |
  | [v2] V2-closure-111-cpu | closure, every CPU choice: grant or not, the counters-only pass, any number of scan launch errors; liveness | 347,660 | 989,185 | no violation |
  | [v2] V4-closure-121 | closure, writers (1,2,1); liveness | 1,500,274 | 3,912,990 | no violation |
  | [v2] V7-closure-211 | closure, writers (2,1,1): the stopped writer may stop in its second attempt; liveness | 1,500,274 | 3,912,990 | no violation |
  | [v2] V5-closure-pw2 | closure, two payload words stored and copied in separate steps; liveness | 336,296 | 895,008 | no violation |
  | [v2] V6-closure-stale-hint | closure, stale hints, every CPU choice, any number of scan launch errors (row R meets COUNT above CAP); liveness | 347,660 | 995,725 | no violation |
  | [v2] V6b-closure-112-row-R-clamp | closure, writers (1,1,2), stale hints, one scan launch error: an owed job while three adds land on the other buffer (the CLAMP of row R fires); liveness | 4,310,952 | 11,559,694 | no violation |
  | [v2] V8-closure-122 | closure, writers (1,2,2), the largest bounds (96-bit digests of states, no traces); liveness | 13,055,854 | 35,818,112 | no violation |
  | [v2] V3-closure-111-exit | EXIT at any pass boundary: row R before row X, closing passes until closed and nothing owed, the counting pass; records that may not fit; one scan launch error; liveness | 1,752,920 | 4,059,772 | no violation |
  | [v2] V3b-closure-111-exit-cpu | EXIT with every CPU choice and any number of scan launch errors (digests) | 1,370,989 | 3,377,075 | no violation |
  | [v2] V9-absent-consumer | ABSENT CONSUMER: no credit in any pass, late room or not, any number of scan launch errors, writers (2,2,1) | 54,860 | 189,808 | no violation |
  | [v2] V9b-absent-consumer-then-exit | ABSENT CONSUMER, then EXIT with records that may not fit; stale hints; writers (2,2,1) (digests) | 3,142,525 | 9,869,944 | no violation |
  | [v2] V10-late-credit | a consumer that comes and goes, stale hints, one scan launch error, EXIT (digests) | 1,846,572 | 4,503,890 | no violation |
  | [v3] V3k-closure-111-exit | V3 with up to 7 further closing passes for pending slots (`exit_extra` 7; V3 had 1), digests | 5,849,144 | 13,013,890 | no violation |
  | [v3] V3bk-closure-111-exit-cpu | V3b with up to 7 (failed scan launches included) | 4,233,727 | 9,894,515 | no violation |
  | [v3] V9bk-absent-consumer-then-exit | V9b with up to 8 | 14,575,303 | 44,526,652 | no violation |
  | [v3] V10k-late-credit | V10 with up to 7 | 5,942,796 | 13,727,810 | no violation |
  | [v2] VW1-count3-stale-once-reader-clamps | COUNT: hints stale at most once per writer and lap (5.5, first statement), writers (3,3,3), passes without credit | 388,914 | 1,399,314 | no violation |
  | [v2] VP1-lap-repeat-switch | LAP repeats through SWITCH: one writer, 10 attempts | 1,316,225 | 2,827,818 | no violation |
  | [v2] VP2-lap-repeat-reopen | LAP repeats through close and REOPEN with a slot held for ever; liveness | 3,218,073 | 7,520,778 | no violation |

  - [v2] **What the runs show beyond "no violation".** The exit run reaches the class 6.4 now
    declares: 26,149 transitions end an exit with attempts counted after the counting pass was
    launched, 25,786 of them with the published ATTEMPTS below the attempts made (never above).
    Under the v2 rules the coverage line "row X seals while an earlier FIRST job is unscanned"
    is absent from every run (it stands at 1,503 in A3, the old row order), and 13,219
    transitions of V3 ask for one more closing pass because a job is owed or the word still
    open. The CLAMP of row R fires in V6b (384 transitions) and its harvest in V2, V3 and V6.
    The steady cycle with one writer stopped for ever is `kept/B1 kept/B2 CLOSED/O1` (4.5). The
    largest clean run is
    V8-closure-122 with 13,055,854 states (the same bounds gave 18,913,435 under the readings the review
    repaired; clearing `hold` at a close leaves fewer states); all runs of `v2_runs.py`
    together, regression and controls included, visited 46,380,277 states.
  - [v2] **Controls, each of which must fail and does:**

  | [v2] run | what is taken away | found (shortest depth) |
  |---|---|---|
  | [v2] VC1-no-quiet-test | the `done == n` test | ID3 (8), early_offer (10) |
  | [v2] VC2-row-O1-as-printed | row O1's `lap[it]++` (as SYNTHESIS.md printed the row) | CHAIN_FAULT (39); LIVENESS |
  | [v2] VC3-no-in-flight-rule | the in-flight rule of PS0 (explored past the direct kinds: does the self-check notice by itself?) | SELFCHECK (12) |
  | [v2] VC4-seal-not-atomic | the exchange (a load and a store instead) | D1 (7) |
  | [v2] VC5-open-gauge-as-printed | `left` (OPEN published as the peek) | ATT_overstated (6), ID1_complete (11) |
  | [v2] VC6-row-R-without-harvest | CLAMP and harvest in row R | ID1_quiet (19) |

  - [v2] **What a sequentially consistent search cannot tell apart** (clean, as expected): no lap
    bits at all (VP3, 183,191 states), no lap compare in the scan (VM1), the take as a plain
    store (VM2; VM1 and VM2 have V1's state and transition counts exactly). These three parts of
    the design are justified by the memory-model argument of section 5 only; C6 is where they
    are tested.
  - [v2] **The declared exclusion.** A COUNT wrap is reachable in the narrowed word when hints
    are unrestricted, with CLAMP running in rows H, B1 and R (VW2: count_wrap at depth 18), and
    past the wrap a wrong record is delivered (VW3: bad_record_delivered at depth 22, with 2
    COUNT bits). 2.3 says so: the design does not exclude a wrap, it bounds it by the width of
    COUNT and by 5.5. Under the rule above this is not a counterexample to repair: it is the
    stated limit, and it is why COUNT got 58 bits. With hints stale at most once per writer and
    lap, which is what a single stream gives (5.5), no wrap is reachable (VW1).
  - [v2] **The room rules, as arithmetic** (`v2_runs.py room`; not an interleaving search and not
    part of the state model). The agent's byte arithmetic of 4.2 PS1 and PS5 on narrowed queues
    (the 48-B header as designed; `S` 8 or 16, `CAP` 2 or 3, fixed frames of 64 or 128 B, `Q` of
    640 to 912 B with varied remainders; up to three sealed buffers at once, as if from several
    shards): every choice the rules leave open (which pending buffers are due, how many seals
    are granted and how many slots each turns out to hold, how many slots each job takes, each
    framing, a scan kernel that is not launched, a LOSS frame or none, a consumer that frees any
    amount or nothing). Asserted in every state: `avail` >= 0 at the pass boundary; every taken
    record placed outside FINAL_RESERVE in its own pass; no frame wraps; at most one crossing
    per pass, costing at most WRAP. 7 configurations, 49,887 to 162,824 agent states each:
    no rule broken in any state. The smallest `avail` reached is 0 B, so rule 6 has no slack to
    spare. Not in the enumeration: the exit's forced grants and DROP_EXIT_QUEUE_FULL, START
    frames and succession, FRAMES_SKIPPED; that the final frames fit is implied there by
    `avail` >= 0 and the size of FINAL_RESERVE and is not an independent test. The same section
    of the output recomputes the reviewers' cases at the default geometry (the split of the full
    DENSE frame at offset 1,100,000; grants stopping at 1.51 dense buffers; 248 B left where the
    old rule gave -120; one unread LOSS frame instead of 3,160).
  - [v2] **Status.** The entry condition "zero counterexamples" is met for the rules of this
    revision within these bounds. It is void again if 4.2-4.5 or 6.4 change: `v2_runs.py` is
    then rerun (its group A says whether the model is still the model).
  - [v2b] **After the second revision.** It changed no row of 4.3, no room rule, no step of the
    exit delivery and nothing in 4.4 or 4.5. What it changed near them lies outside the model:
    a timer condition (the hold-off of 4.1; the model allows a pass at any time), the capture
    scope of PS3, and in PS5 the bookkeeping of `overshoot_after`, the frame number and
    CLAIMS_LOST, which are CPU-side and touch no device word. The runs were therefore not
    repeated, and the status above stands.
  - [v3] **After the verification round** (`c3/v3_runs.py`, output `c3/v3-output.txt`: one
    core, 495 s, exit status 0; it imports `v2_runs.py` unchanged, so the model is the one
    above, and its run A1 again gives 235,142 states and 573,585 transitions). No row of 4.3
    changed. Two exit steps did. (1) Step 2 now stops after a round of rescans without a take
    instead of at PENDING = 0. The model's switch `exit_extra` lets the CPU choose, after every
    closing pass that leaves a pending slot, between the counting pass and one more closing
    pass, up to k of them: a superset of the new rule wherever the rule needs at most k. In
    these bounds it needs at most 6 further passes with writers (1,1,1) and 8 with (2,2,1)
    [computed in `c3/v3_runs.py`: between two passes with a take at most one without, a final
    round of at most two, at most 3 or 4 takes], plus one for each closing pass whose scan
    kernel did not launch (it rescans nothing but uses one of the k). The four exit runs were
    repeated with k = 7 for writers (1,1,1) (V3k and V10k allow one failed launch, so they
    cover the rule fully; V3bk allows any number, so it covers the schedules with at most one)
    and k = 8 for (2,2,1) (V9bk has no failed launch): no violation (table above). The exit
    class 6.4 declares is reached again: in V3k 106,933 transitions end an exit with attempts
    counted after the counting pass was launched, 105,598 of them with the published ATTEMPTS
    below the attempts made, none above. (2) The
    second counting pass is now a switch kernel alone; it was outside the model and stays
    there (the row above). Room rules 5 and 6 changed in wording only (a START frame waits; rule
    6 holds from an owner's first grant on), and the enumeration has no START frame and no
    succession; it was rerun unchanged and gives the same seven configurations and state
    counts, 49,887 to 162,824, no rule broken, smallest `avail` 0 B. The other changes of the
    round are CPU-side or timers and lie outside the model; the "not covered" row lists them.
    The entry condition stands for the rules of this round within these bounds.
- [v2b] **C4, a pass that moves records, inside llama-bench** (no result exists, `F/delivery.md`
  gap 1). The two reader kernels, staging and the CPU copy as a preload shim in the style of
  step 0 e3 (its method: 3 rounds, loss against no shim). The scan takes every slot it copies,
  so a buffer is empty after one pass; before each timed pass a **refill kernel** on the shim's
  stream commits the slots again. That is work the design does not have, so there is a control
  arm "refill only", and the cost of the passes is (refill + pass) less (refill only). Cells:
  pp512, tg128 and p32; 16,384 / 32,768 / 65,536 records per pass, 16-B records; timer 1 / 2 /
  5 / 10 ms and synchronize-triggered only; pinned staging and device staging with the ordered
  copy; and the cells (f), (g), (h). **The rules are read at 32,768 records per pass and the
  staging variant the board fact selects.** Reported: the application's loss L against the
  control; the achieved period; PASS_WORK_NS (median and 90th percentile); completed passes
  per token; on pp512, k = the longest run of consecutive RoPE-K launch gaps without a
  completed pass.
  - **(a) cost, at the 2 ms timer.** Two arms: full buffers, as above, and an **idle arm**,
    passes every 2 ms over empty buffers with no refill kernel, which is what the hold-off of
    4.1 costs after a burst and what an idle pass costs. Both arms are read against the same
    limits. L clearly at or below 2% on tg128 and 1% on pp512: the 2 ms period stands (for
    the idle arm: the 20 ms hold-off stands; if only the idle arm fails, the hold-off's
    interval becomes the period (d) finds for it and A1 is restated). L clearly above either limit:
    (d). Within the resolution of a limit:
    that cell is repeated with 6 rounds and the median decides; a value still within the new
    spread of the limit counts as above it.
  - **(b) rate, at the period that (a) or (d) leaves**, by the achieved period on tg128 (a
    median over thousands of intervals timed by the shim's clock; within 5% of a boundary the
    slower region is taken). At most 1.25 periods (2.5 ms at 2 ms): branch (i) holds; A2 and
    A7 are stated with `E` per achieved period. Above that and at most 5 periods (10 ms at
    2 ms): neither branch; section 8 is restated with `E` per achieved period, and the
    defaults stand. Above 5 periods (passes complete mostly at replay ends): branch (ii) or
    less is the statement;
    writer-driven advance over more buffers moves to the top of 11.2, and the user is told
    that a single ring would hold twice the burst per device byte.
  - **(b2) the guard.** PASS_WORK_NS (90th percentile, the agent's own clock; if the two passes
    fall on both sides of the limit the larger counts) [v3] at most a quarter of the period
    that (a) or (d) leaves (0.5 ms at 2 ms): the guard does not bind. Above: the period becomes
    max(that period, 4 x PASS_WORK_NS) and section 8 is restated with it; the
    largest tested record count whose work stays at or below a quarter of the period is
    reported as the largest `E` the default period serves. (The second revision read this
    rule at 2 ms only; after (d) chose 10 ms, 0.6 ms of work would have set the period to
    2.4 ms.)
  - **(c) A1's memory.** A1's memory is stated for k + 1 launches per buffer: 1.91 MiB for
    k = 0 (floor lowered to 16,384), 3.78 MiB for k = 1 (the default), 120 x 16,384 x (k + 1)
    + 33,984 B beyond. For k of 2 or more the default floor does not give zero drops on A1,
    and the user chooses between a larger floor and counted drops (decision 19).
  - **(d) cost above (a)'s limits.** The default period becomes the shortest tested one (5 ms,
    10 ms, then synchronize-triggered only) whose loss is clearly at or below the limits, and
    section 8 is restated for it. If none is: stop before building; the reader's cost alone is
    above what this check accepts, and the measured table goes to the user (decision 13).
  - **(e) staging variants.** Both are priced; the board fact selects (4.6).
  - **(f) the counters-only pass** (the switch kernel alone, one launch per 20 ms) beside tg128
    and pp512 with no consumer; it replaces the [estimate] of 4.1. L not clearly above 1%: the
    20 ms cadence stands. Clearly above 1% and not clearly above 2%: the cadence for a queue
    without room becomes 200 ms, and 7.5 says that drop counts then reach a lookup up to 200 ms
    late. Clearly above 2%: stop before building; the switch kernel's 64 counter threads are
    the suspect, and the counter sum is redesigned first. (The first revision's threshold of
    0.5% was below the 0.6% the method resolves.)
  - **(g) in-call delivery** [v3: as 4.2 specifies it: the shim repeats passes inside every
    interposed application synchronize by the continue and stop conditions of 4.2, at most
    four per call; the second revision measured one pass per synchronize, a mode the design
    does not have, which is only a lower bound of its price] (tg128 and pp512). Reported: time
    per synchronize by the shim's clock, and passes per call. Time per synchronize at most
    0.2 ms on tg128 in both passes
    (2 s per item [computed, FIG-11]; the cost judge's rule, which SYNTHESIS.md had dropped):
    in-call delivery can be offered as the default for end-of-run completeness (decisions 11,
    12) at its measured price. Above 0.2 ms in either pass: it stays an option that is off,
    and decisions 11 and 12 (b) carry the measured price in place of A9's estimate.
  - **(h) p32** (A4's cell, which SYNTHESIS.md did not have). Reported: completed passes in the
    24.6 ms run and m, the largest number of launches between two completed passes. A4's
    all-delivered `E` is 16,384 x m. A loss within 2.3 points is within what this cell resolves
    and changes nothing; a loss clearly above 2.3% is added to A4's statement. [v3] With
    r = 2.3 a loss above 2.3% and not clearly above it (up to 4.6%) had no outcome: the cell is
    repeated with 6 rounds and read again; if it is still not clearly above, nothing changes
    and the value is reported in A4.
- [v2b] **C5, the writer and the drop path on real kernels** (never timed, `F/basis.md` section 7).
  PTX overrides of helper 25's body, in the method of `R/rec-current-20261128`. Harness, as the
  code allows it: the block is the device copy of a 1531 map the tool also declares (its
  address is `map_info[fd].extra_buffer`). The CPU cannot write that copy (`elem_update`
  returns EPERM, [verified] `MM:118-124`), so nothing is pre-filled: the drop path is forced
  inside the override (a constant `CAP` of 0), and a kept-path override wraps its index modulo
  `CAP` (a harness form; there is no reader). The borrowed map is registered for delivery and
  its snapshot kernel would run in the test arm only, so `BPFTIME_GPU_DELIVERY_BUSY_MS`,
  `_IDLE_MS` and `_SYNC_GAP_MS` ([verified] `MM:1015-1018, 1282-1293`) are set to a minute in
  every arm. Cells: (i) the drop path on tg128 mul_mat_vec_q, every thread and lane 0, inside
  the function and inline; (ii) the kept path, every thread, on RoPE-K pp512 and on
  mul_mat_vec_q tg128, and for lane 0 on mul_mat_vec_q tg128: one word, 8 SM words, and the
  lane's own word as a reference, each with `acq_rel` and with a relaxed control that is never
  shipped; (iii) reported only, because their resolution is coarser than the rules: rms_norm
  p32 every thread (A4's cell) and RoPE-K pp512 lane 0 (A1's cell); (iv) only if C1 ends in the
  per-slot claim: the kept path with the claim, on the cells of (ii), and section 8 is priced
  again with it. SASS read for a merged `ATOMG` and for `CCTL.IVALL`.
  - **Drop path, every thread** [v3: regions rewritten] (cost over `none`, tg128; d the
    measured value and r = 0.02 ns, or the check's own two-pass difference if larger, read by
    the reading rule above; in every branch A3 is restated at the measured d, which FIG-14
    prints for each d). Clearly at or below 0.09 ns per attempt (d + r <= 0.09: at r = 0.02
    every d up to 0.07, which holds the estimate of 0.060-0.068): A3 stands, restated at d
    (7.9-9.8% below the probe alone writer only at d = 0.07 [computed, FIG-14]). Clearly above
    0.10 (d - r > 0.10: at r = 0.02 every d above 0.12): the inline form if C2 allows it and it
    is cheaper by at least 0.012 ns in both passes (the smallest difference this cell has
    resolved between two forms; the call measured 0.016); otherwise stop and take it to the
    user. Between the two (at r = 0.02, d above 0.07 and up to 0.12): by decision 13 [v3: under
    its sub-choice (a2) a measured d above 0.10 is handled as clearly above 0.10]: under
    its option (a) A3 is reported at d, 8.8-10.7% below the probe alone writer only at 0.08,
    10.7-12.6% at 0.10 and 12.5-14.3% at 0.12 [computed, FIG-14], and stage one proceeds
    call-only; under its option (b) the inline form enters stage one above about 0.07-0.09 ns
    (the buildability judge's "0.90 of the probe alone" [computed: 11.1% of a 21.3-21.4 ms
    token, less the kept records' 0.10-0.60 ms, over 24,510,464 attempts = 0.072-0.093 ns]).
    (The second revision counted any value within 0.02 ns of a threshold as above it. With
    its lower threshold at 0.07 the estimate itself, every value of which lies within 0.02 of
    0.07, fell into decision 13's band, and A3 stood only for d up to 0.05; it printed the band
    as "8-12% below", where a band of measured values from 0.05 to 0.08 is 5.9-10.7%
    [computed, FIG-14].)
  - **Drop path, lane 0** (tg128 lane 0, r = 0.67 ns). A2's application figure is restated with
    the measured value whatever it is. Clearly above 2.2 ns: the bound of 3.5 was wrong for a
    one-lane load, and the lane-0 rows of 3.5 are rebuilt from this cell. Otherwise the rows
    stand.
  - **`NSH`** (the difference one word less 8 SM words, per kept record). Thresholds: 0.5 ns per
    every-thread record, read on RoPE-K pp512 (r = 0.17) and on mul_mat_vec_q tg128
    (r = 0.02); 1.0 ns per lane-0 record, read on tg128 lane 0 (r = 0.67). Clearly at or below
    its threshold on all three cells: `NSH` = 1 stays. Clearly above on any cell: `NSH` = 8
    becomes the default, the per-process total order is not a consequence any more, and C7's
    allowance becomes required. Otherwise (a difference within the resolution of its
    threshold on some cell, none clearly above): `NSH` = 1 stays by the tie-break of decision
    18, and the measured differences replace the two proxies in 3.5. (SYNTHESIS.md read this
    rule on rms_norm p32 and RoPE-K pp512 lane 0, where the method resolved 0.7-1.3 ns per
    attempt and 5 ns per record: both thresholds were below the resolution.)
  - **Kept path, absolute** (over `none`). Clearly above 2 ns per every-thread record on either
    every-thread cell, or clearly above 10 ns per lane-0 record on tg128 lane 0: stop before
    building; the SASS says which part dominates (the atomic, `CCTL.IVALL`, the stores), and
    the user chooses between 8 shards, a lane key (11.2) and the cost. Within the resolution
    of a threshold: treated as above it. Otherwise section 8 is restated with the measured
    values.
  - **`acq_rel` against the relaxed control** (the same session; every-thread cells). Clearly
    above 0.3 ns per record: there is no documented substitute for the form, so the cost
    stands, section 8 is restated with it, and decision 13 is asked again if A3 or A4 leaves
    its range. Otherwise: nothing changes.
- [v2b] **C6, the protocol on the GPU under stress** (standalone harness, a child process per case):
  two streams, a second process forcing time slices, a sleep between W2 and W4 on a fraction of
  lanes, one lane that never commits, reader passes at random phases, at least 10^8 attempts,
  records carrying thread, per-thread sequence, lap and a check word. Rule: 0 torn, 0 duplicated,
  0 records of another lap, TAKE_FAULT = CHAIN_FAULT = TAG_MISMATCH = UNACCOUNTED_MAX =
  DROP_NO_ROOM = FRAME_GAPS = 0, the identity exact at every quiet pass, and with the
  never-committing lane every other committed record still delivered: go. One violation by the
  protocol: stop, the design is wrong. Controls that must fail: commit by a relaxed store with
  a relaxed scan load; reopening without the `done == n` test; take by a plain store with scan
  kernels on two streams (duplicates expected; the compare-and-swap take must show none in the
  same setting); a separate selector word without a seal. **A control that passes** means the
  harness cannot see that fault: it is made harder (longer stalls, more streams, the second
  process) until the control fails, and no zero of the main run counts before every control
  has failed (the rule of `switched-buffers`' K3). A relaxed W2 is not a control: it is not
  expected to fail measurably and decides nothing. The share of blocked passes is read in C9,
  on a real workload, not here.
- [v2b] **C7, RoPE-K's burst and the synchronize calls per launch gap.**
  - First, on the CPU, from what exists (`consumer-first`'s check T0): the census databases
    (`W/llama/census/*-graph.sqlite`, not opened by me) give, for pp512, p32 and tg128, the
    largest number of probed launches and records within any 2 ms and 20 ms window (they
    replace the [computed] bounds of A4), and, if the census has the rows of the five
    synchronize functions, the synchronize calls in every RoPE-K launch gap and their split by
    function. If it does not have those rows, both wait for the run below.
  - Then one raw record run on RoPE-K lane 0 with today's path (2,162,688 records, 34.6 MB,
    `F/shardload.md` F.9), synchronize times logged by function.
  - Every launch gap has at least one application synchronize: A1 has a synchronize-triggered
    pass opportunity in every gap. Some gap has none: A1 leans on the record timer there,
    which with its hold-off covers gaps up to 20 ms (4.1); if some pause between two launches
    is longer than the hold-off and has no synchronize, the launches after it have no trigger
    before the 20 / 200 ms timers, A1 says so, and the hold-off is raised to the longest such
    pause if that is below 200 ms.
  - For `NSH` = 8 only: per-SM maximum per launch at most 1.1 times the even spread (2,253):
    the allowance falls to 1.25; above that and at most 1.5 times: 1.5 stays; above 1.5 times:
    8 shards cannot state A1's memory, use one shard. (Counts; no resolution question.)
  - At least one context synchronize per llama-bench item on pp512 and on tg128: the
    stuck-slot classification of 4.5 is available on this workload and decision 9 is taken
    with it. None on either: on this workload a slot that never commits stops SYNCS_COVERED
    for the life of the process, and decision 9 is taken with that stated. On one workload
    only: stated per workload.
- [v2b] **C8, the consumer over the queue format.** The batch poll, the shim and the status keys
  ship in stage one whatever this check shows (11.1); it sizes them. Parts (a)-(c) run on the
  CPU alone: a producer thread writes frames by the room rules as fast as the consumer frees
  them.
  - **(a) the format.** B = records per second of the batch poll with a light callback, 16-B
    records in DENSE frames, idle machine, two passes (r = their difference). B clearly below
    43.6M/s (today's per-record callback, idle): the walk is slower than what it replaces; the
    consumer code is corrected and (a) repeated before the queue format is frozen. Otherwise:
    the format is accepted. Either way the batch poll ships.
  - **(b) the shim.** Its rate replaces the [estimate] in 7.1. No rule.
  - **(c) the room rules from the reader's side.** An absent consumer over 10,000 passes, a
    queue-end crossing forced in every pass, a consumer that comes and goes. FRAME_GAPS and
    DROP_NO_ROOM stay 0, no frame overruns unread data, at most one LOSS frame lies unread:
    pass. Any violation: stop; the room rules are corrected and `v2_runs.py room` is rerun
    before anything is built on them.
  - **(d) capacity under load** (the figure 7.1 and A7 lack). The same producer and the batch
    poll beside a running, unprobed tg128 llama-bench: L records per second, two passes. With
    D = the device budget at the defaults (`E` per achieved period, from C4): L clearly above
    D: the buffer binds at the default, as A7 says. L clearly below D: the consumer binds; A7
    and decision 2 are restated with L, and a larger floor is not offered as a way to deliver
    more. Within resolution: A7 says that the two are about equal.
  - **(e) queue size.** The producer throttled to D against the unthrottled poll of (d), at
    least 5,000 passes; h = HELD_PASSES / PASSES (statistical width 0.4 points [computed:
    3 x sqrt(0.01 x 0.99 / 5,000)]). [v3] That width treats the passes as independent trials;
    held passes come in runs (a queue without room holds consecutive passes until the consumer
    frees a buffer), so the width w used here is three standard errors of the mean of the
    shares in blocks of 500 consecutive passes (1 s at the default period, at least 10 blocks;
    the block length is an [estimate] meant to be longer than such runs, which are not
    measured), and never less than 0.4 points. h below 1% - w: `QB` = 2 stands. h above
    1% + w: the run is
    repeated with `QB` = 4; if h then falls below 1% - w, `QB` = 4 becomes the default (5.28 MiB
    at the default floor); if not, the consumer is the limit, a longer queue only delays the
    hold, and `QB` = 2 stays. Between the two: `QB` = 2 stays (the smaller memory) and
    the value is reported. (With w = 0.4 these are the 0.6% and 1.4% of the second
    revision.) The same run with A4's burst (705,536 records at 28.7M/s) says
    whether `QB` = 4 is needed for A4's all-delivered configuration.
  - **(f) later: the perf adapter** with an unmodified libbpf consumer. At least 1.74M
    records/s on one core in both passes: the presentation is built later. Otherwise:
    requirement 5 stays "status through `bpf()`, records through the bpftime poll".
- [v2b] **C9, writer, reader and application together** (new; BRIEF section 7: "the combination of
  reservation, payload store and delivery has never been measured"; C4 has no writers, C5 no
  reader, C6 no application). C5's override writer and C4's reader shim in one llama-bench
  run, on one block.
  - **When it can run.** Before the build only if the shim can reach the block the override
    writes to. The writer gets the block's address from `map_info` at run time; the shim, a
    separate preload library, must learn the same address. One way that needs no build: the
    shim interposes `cuMemAlloc` (step 0's shim already forwards driver calls it interposes)
    and recognises the borrowed map's allocation by its size. Whether the agent's own
    `cuMemAlloc` call passes through an interposed symbol has not been tried. So: a ten-minute
    trial first. The shim sees exactly one allocation of the chosen size: C9 runs before the
    build. It sees none or several: **the combination is unknown until built**, and C9 is the
    first measurement of the build, at its first milestone (device functions, routing, reader
    kernels, the `MM` kind with status words; 10.5), with the same cells and the same rules.
  - **Cells.** tg128 lane 0 (A2), p32 every thread (A4), pp512 lane 0 (A1), tg128 every thread
    (A3); the default geometry; the 2 ms timer or what C4 left. Reported per cell: tokens/s
    against the probe alone; the kept share; late slots per first scan; BLOCKED_PASSES and
    HELD_PASSES per pass; the achieved period; PASS_WORK_NS. (Before the build the shim has no
    queue and frees at once, so HELD_PASSES is 0 by construction; at the milestone the status
    words give all of these [v3: except two things the first milestone does not have (10.5):
    HELD_PASSES, still 0 there, and the queue copy and per-pass claim checks inside the pass
    term. Both are read at the milestone that adds the queue and the claim code, and rule 1 is
    read again there].)
  - **Rule 1, the whole against its parts.** Tokens/s within the range section 8 gives for the
    cell with the pass term at C4's limit, or better: section 8 stands, restated with the
    measured figures. Clearly below that range on a cell (tokens/s by the 0.6% of the
    llama-bench method, or the cell's own pass shift if larger): the combination costs more
    than its parts; section 8 is restated from C9 alone, and if A3 is then outside the band
    decision 13 accepts [v3, final check: before that decision, outside its recommended band (a1),
    12.5-14.3% below the probe alone at most; the earlier fixed 12% contradicted (a1)],
    decision 13 goes back to the user before the build continues. [v3] Below
    the range but within the resolution of its low end (a region the rule left without an
    outcome): the cell is repeated; still within: section 8 stands, restated with the measured
    figures.
  - **Rule 2, late slots** (no injected stall, no second process). b = BLOCKED_PASSES / PASSES
    over at least 5,000 passes (statistical width 0.4 points [v3: for independent passes;
    blocked passes come in B1, B2, O1 sequences, so the width w is computed over blocks as in
    C8 (e), never below 0.4, and 0.6% and 1.4% below read as 1% - w and 1% + w]). Why 1%: a blocked pass costs its
    shard at most one pass period of seals, so the kept share falls by at most b; 1% is one
    point of kept share, the smallest change section 8 prints.
    `switched-buffers`' own threshold (10^-4 of seals) is less than one event per tg128 item
    and cannot be read from one. b below 0.6%: stage one as written. b above 1.4%: one of two
    remedies, by which loss dominates in the same run: if DROP_CLOSED grew more than
    DROP_FULL_PENDING (closed periods dominate), the third reader kernel moves into stage one;
    otherwise (held seals dominate), the reversed pass order (scan first, then switch) is
    specified and put through C3 before the build continues, at one pass
    period of latency. The remedy "scan the previous pass's buffer first" under the present
    kernel order is not on the list: it would block every second pass (12.1 item 8). Between
    0.6% and 1.4%: the run is repeated with twice the passes; still between: stage one as
    written, with the measured kept share in section 8.
  - **Rule 3, the kept share.** Within 2 points of what section 8's formula gives for the
    achieved period: stands. Lower by more: the difference is attributed by the counters (held
    for credit, blocked, burst), and section 8 is restated with the measured share. [v3] Higher
    by more (no outcome before): the formula's assumptions (every seal finds a full buffer, no
    pass is held or skipped, FIG-6) are checked against the counters, and section 8 is restated
    with the measured share.

[v2b] Added by the second revision to the tests of the build: FRAME_GAPS is 0 at the end of
every test that has a consumer; an unmodified kernelretsnoop on a 1534 map under overload
prints the shim's warning with the DROP differences and a line at the producer's exit; a
forced failure of the routing pass on a tool with a stream map raises FATBINS_UNPATCHED; a
producer whose claim description is closed by the host is not reported DIED, takes its lock
again, and a pass that finds the claim taken by another process counts CLAIMS_LOST and
publishes nothing; a lookup of a status key on a map with 1,024-B values returns the word and
zeros and the slot header stays 4,096 B; a pause longer than the hold-off followed by
launches without a synchronize (counted DROP_FULL_BURST, nothing silent).

[v3] Added by the verification round to the tests of the build: an exit with a slot that never
commits ends its closing passes after one round of rescans without a take, runs the counting
pass and the second counting pass inside the reserve, and leaves EXIT_DELIVERY = 1 and
LOST_PENDING_AT_EXIT = 1; a late commit between the two counting passes is not delivered and
leaves the third identity line exact; a kill inside the fold of 6.4, then a third owner (the
retired totals count the first owner once); a kill inside the store sequence of PS5 (a lookup
of STATE says DIED, SEQ stays odd until the next owner); a second owner with no consumer in
between waits for its START frame and never skips it; a status prober racing a claim (no live
owner reported DIED); a failed enqueue of the staging copy followed by a successful query
(staging is not read before the copy ran); a synchronize call with a stuck slot and a second
stream writing (at most four passes in the call); an absent consumer under tg128 with a
pending slot (one switch kernel per 20 ms, not per 2 ms; DROP_FULL_CONSUMER holds the hint
refusals); a fatbin whose patching fails on the late path (FATBINS_UNPATCHED rises by one).

[v2] Added in revision 2 to the tests of the build below: an absent consumer over 10,000 passes
under load (the queue holds at most one unread LOSS frame, FINAL_RESERVE is intact, the final
LOSS and STATE frames are written at exit, DROP_NO_ROOM is 0); a queue-end crossing forced in
every pass by a queue length that is not a multiple of the frame sizes (no frame overruns unread
data; the consumer walks PAD and CONT frames); a failed enqueue of the staging copy (the pass
stays in flight, nothing is lost); a record at a 4-modulo-8 frame offset (DROP_ALIGN counts it,
nothing faults); `main` returning with kernels still queued (EXIT_QUIET stays 0); a kill seen by
a tool that only does status lookups; a second owner of a slot after a kill (generation in the
frames, LOST_WITH_OWNER, fault words kept).

Tests of the build, not checks before it (each needs the prototype): a forced wait deadline and a
failed scan launch (nothing lost or duplicated, no pass enqueued behind an unfinished one); an
absent consumer from start to normal exit (status words equal the tool's own attempt count);
SYNCS_COVERED with a queue too small and with a second stream holding an uncommitted slot;
`kill -9` during tg128 (DIED within one poll or one lookup of STATE [v2b], records lost
within the stated bound); two
application processes on one map; the status lookup on a 56-B value; the fail-closed route.

---

## 14 Decisions that are the user's

Each with its options; the first option is the recommended one.

[v2b] Decisions 17-22 were added by the second revision. They are choices SYNTHESIS.md took in
its text without listing them here (the completeness reviewer named five) or choices a repair
turned up. Decisions 2, 4, 5, 6, 7, 11, 12 and 13 were restated. [v3] Decisions 23 and 24 were
added by the verification round; 12, 13, 17 and 22 were restated.

1. **A new declared type or a changed 1527.** (a) New type 1534, 1527 untouched as the measured
   baseline, the old poll symbol serving both. (b) Change 1527 in place. Recommended (a):
   `max_entries` changes meaning, lookups on the map return status, return codes change.
2. [v2b] **What `max_entries` means, and the server-side floor.** (a) Records per buffer for the
   whole device and one producer, with a floor of 32,768 and a byte cap of 64 MiB as server
   settings. (b) The same without a floor. (c) A floor of 65,536 (7.53 MiB): twice the device
   budget per pass. Whether it delivers more is not known: it depends on the consumer's
   capacity under load, of which only a lower bound exists (C8 d), and on the pass's own work
   staying at or below 0.5 ms, which is at the edge at that size [estimate, 4.7]. SYNTHESIS.md
   offered (c) as the setting "which makes the consumer the limit"; that is withdrawn.
   Recommended (a): migrated declarations carry 4-288 entries with a per-thread meaning and
   would otherwise drop nearly everything, counted. One more choice sits in the byte cap
   (2.1): the server cannot know whether the board will use device staging, which holds one
   more buffer. (i) The cap counts staging twice in every case (in the design): it is never
   exceeded, and a map whose slots are so large that the cap binds gets fewer entries than
   pinned staging would allow (10,836 instead of 13,004 at 1,032-B slots). (ii) The cap counts
   it once: 13,004 entries there, and the device-staging variant may exceed the cap by one
   staging size (up to 12.8 MiB at the cap). (iii) A server setting that names the variant.
   Recommended (i).
3. **Policy when full.** (a) Keep the oldest, drop the new, for every map in stage one, with the
   bias of 6.3 stated to tool authors. (b) Overwrite the oldest buffer, as a map flag, which
   needs the later writer-driven advance. Recommended (a).
4. [v2b] **Loss channel.** (a) Reason-split cumulative status words on the map's own fd, plus
   in-band LOSS and STATE frames, which place the loss per pass interval for the whole
   producer, and `overshoot_after` per lap, which is the overshoot part only (2.4, 6.3). (b)
   Add a companion ARRAY as 1533. (c) `lost_cb`, which exists only with the later perf
   presentation and carries one number without a reason. Recommended (a) now, (b) when a
   loader asks for it. What (a) is not: a count of every refusal per lap (SYNTHESIS.md
   described `dropped_after` as that; decision 22 has the field that would come nearest), and
   anything in the old callback. The in-band part is carried by the batch poll, which is in
   stage one without condition; through the old symbol alone the loss channel is a log line
   and the status keys (7.3).
5. **Ordering promise.** (a) Reservation order per (producer, generation, shard) by (epoch,
   index), late
   records flagged; nothing across shards, producers or per thread. (b) A total order per
   process, which fixes `NSH` = 1 whatever C5 shows. Recommended (a): with one shard the total
   order holds as a consequence, and the promise survives a move to 8 shards. [v2b] "Flagged"
   means flagged in the batch poll; through the old symbol a late record arrives unmarked
   (7.3, 7.4).
6. [v2b] **Consumer API, and the meaning of requirement 5.** (a) Status lookups through `bpf()`,
   a batch poll under a new symbol, the old symbol as a shim, all three in stage one without
   condition; `perf_buffer` later if C8 (f) allows; no `ring_buffer`, no record pulls through
   `bpf()`. (b) The standard presentation first. Recommended (a), with requirement 5 accepted
   in the meaning of 7.6. Two things inside (a) are the user's:
   - *What the old symbol does on a stream map.* (i) The shim of 7.3: records to the old
     callback and nothing else in it; loss, exit and death as warning lines in the tool's own
     process, which is what a 1527 loader is shown today. (ii) No shim: the old symbol returns
     EINVAL on a stream map, so that no loader runs without the loss channel in its data path,
     and every loader moves to the batch poll. Recommended (i): (ii) stops loaders that work
     today for a reason their users did not ask about, and an unmodified loader makes no
     status lookups either way.
   - *The harness loader.* `pt_loader_rec.c` selects its map by type 1527; with a 1534
     declaration it polls nothing and reports 0 records (7.3). (i) Change its type test (one
     line) and let it read the status keys: a change to the measuring tool's loader, not to
     the BPF program, the traced application or any statistic. (ii) Leave it: a stream map is
     then measured with a loader that takes the map by name, or with a new loader on the batch
     poll. Recommended (i), as the loader-side counterpart of "a map declaration may name a new
     type" (BRIEF rule 2); it is listed because rule 2 is the user's to apply.
7. **Return codes.** (a) Negative errno on the new type (-28, -11, -7, -14 [v2b: for a record
   that is not 8-aligned, 3.3], -95, -105), as the uapi
   text and 1533. (b) Today's 0-3. Recommended (a); tools that return or count the helper's
   result will see the difference.
8. **Record size.** (a) Any multiple of 8 up to `value_size`, the size carried in the commit
   word; tools whose value is larger than the record keep working and pay the slot size. (b)
   Exactly `value_size`, else a counted drop. Recommended (a).
9. [v2] **A writer that never commits.** (a) Its buffer stays retired, the shard runs the close,
   scan, reopen cycle, everything is counted, nothing is reclaimed while the process lives. (b)
   Hold instead of closing, which delays the other buffer's records. (c) Reclaim after a hooked
   context synchronize with no launch since, which needs a commit by compare-and-swap and a
   quarantine. Recommended (a) for stage one, (c) as later work. What (a) means in full, which
   SYNTHESIS.md did not say (4.5): besides the lower kept share of its shard, one such slot
   stops SYNCS_COVERED (the end-of-run completeness signal of A9) until an application context
   synchronize lets the agent classify the slot stuck, and for the life of the process if the
   application never makes one (C7 counts them for llama-bench); INCOMPLETE_PASSES then grows
   with every pass, and every application synchronize keeps triggering a pass [v3: while a
   scan kernel can run, 4.1]. The self-check
   and the identity are not affected in this revision. The stuck-slot classification itself
   rests on a reading (4.5); it decides what counts as complete, never what is reused.
10. [v2] **A second application process.** (a) `NP` = 1 by default: it gets a counters-only block
    and every attempt is DROP_NORING in the map-level words; `NP` up to 16 by `map_extra`. (b)
    `NP` = 4 by default, each with its own queue (8.32 MiB instead of 3.78 MiB at the default
    floor). The reader-side judge prefers (b), memory argues for (a). Recommended (a). With
    (a), how the death of a process without a slot is seen: (i) two map-level counts,
    NORING_STARTED and NORING_EXITED, which show it after the fact and cannot name the process
    (2.5; in the design as written); (ii) a table of claims in the map header, one lock byte
    per such process, which shows it at once at the price of generalising 1533's claim code to
    more holders. Recommended (i) for stage one.
11. [v2b] **Defaults of the delivery.** Record timer 2 ms with a hold-off of 20 ms, synchronize
    gap 2 ms, queue of two buffers, in-call delivery off. Alternatives: a queue of four
    buffers (`consumer-first`'s minimum; 5.28 MiB at the default floor); a longer hold-off (it
    covers longer launch gaps at the price of more idle passes); in-call delivery as the
    default for end-of-run completeness. The price of in-call delivery is unmeasured for a
    pass that moves records: the measured floor is +4.6 to +4.7 points on tg128 for a 2,080-B
    delivery, and the one estimate that exists is 0.4-1.0 ms per synchronize, 3.9-9.7 s on a
    tg128 item of about 14 s, as a lower bound for this design (A9). Recommended as listed,
    each subject to its rule in C4 (a, b, g) and C8 (e).
12. [v2] **The classes that are visible but not counted**: a killed process, a pass that fails or
    never completes, and the attempts of application kernels that run after the counting pass
    of a normal exit (6.4; the third was not declared in SYNTHESIS.md, which published a normal
    exit as exact); [v3] and a live process whose producer claim another process took, after
    a liveness test found it dead (CLAIMS_LOST, LOST_WITH_CLAIM; with the window of decision
    24). (a) Accept them as declared, with EXIT_QUIET as evidence for the third. (b)
    Require in-call delivery to bound the first two [v2b: at the price stated in decision 11,
    until C4 (g) has measured it]. (c) For the third, make the exit handler
    wait for the application's kernels: not possible on documented ground (a context
    synchronize from the agent is invalid, G15; CUDA calls after `main` are undefined), so it is
    not offered. Recommended (a).
13. [v2b] **Whether A3 is "near" enough.** What the user is asked about: A3 writer only at
    7-10% below the probe alone [estimate], 9-11% with the pass term at the limit C4 accepts
    (2% on tg128); neither is a prediction of the whole, which C9 measures first (section 8).
    SYNTHESIS.md asked about "7-10%" alone, a figure its own acceptance rule allowed to be 2
    points worse. (a) Accept up to 12% below, writer only (C5's band up to 0.10 ns per dropped
    attempt), with the inline form as the first later step. [v3] Restated with C5's corrected
    regions: (a) accepts A3 at its measured value while the drop path is not clearly above
    0.10 ns, which at the cell's resolution of 0.02 ns is a measured value up to 0.12: up to
    12.5-14.3% below the probe alone writer only [computed, FIG-14]; [v3, final check] a measured
    0.10 gives 10.7-12.6%, so even at 0.10 the figure is "about 11-13%", not "up to 12%". Where the band ends is part of this decision: (a1) at "clearly
    above 0.10", because the method cannot tell a value up to 0.12 from 0.10 (in the design;
    section 13 sets no threshold finer than its method resolves); (a2) at a measured 0.10, a
    value between 0.10 and 0.12 then going to the inline form or a stop although the method
    cannot tell it from 0.10. Recommended (a1). (b) Require at least 0.90 of the
    probe alone (the buildability judge's rule): the inline form enters stage one if C5
    measures the call-only drop path above about 0.07-0.09 ns per attempt. (c) Require the
    inline form to be shown before any build. Recommended (a).
14. **Calls the pass cannot route.** (a) A counted refusal. (b) A second, weaker write path in
    the trampoline, which would rest on the `fence.sc` reading. Recommended (a).
15. [v2] **The outcome of C1, and what goes unchecked with it.** Whether the two composed links
    of 5.3 are accepted as compositions of documented clauses is a judgement on the text; it
    decides between this protocol and the per-slot claim (C1; not "no reuse inside a run", which
    SYNTHESIS.md offered and which does not follow). Link (a) is the argument round two's hash
    precheck already rests on (`F/basis.md` step 5); link (b) is P47 and P48 applied to two
    kernels on the agent's one in-order stream; the memory-model reviewer read both as literal.
    The user should decide knowing that **the field has no check for the payload half of the
    chain** (5.4): if a link were wrong, a record with words of two laps would be delivered with
    every fault counter at 0. Options: (a) accept both links as they are, with C6 as the only
    place where such a record would show; (b) accept them and add the partial trailer check of
    5.4 (8 B per slot and one more store per record, unpriced: it would need a cell in C5); (c)
    the per-slot claim, a direct read-from edge, at one more read-modify-write per record
    (0.417 ns per thread for the pair on a lane's own slot, `F/basis.md` 4.1). Recommended (a).
    Separately, the readings of 5.8 are the user's to accept: those shared with 1531-1533, and
    this design's first-use reading, which an init kernel would remove (11.2).
16. [v2] **A record that is not 8-aligned on the probe's stack** (a record of `u32` fields, or a
    sub-object, at a frame offset of 4 modulo 8; none of the seven surveyed tools). The 8-byte
    loads of the routed writer are undefined behaviour on it (P93), so the pass decides at patch
    time. (a) A counted refusal: DROP_ALIGN, -EFAULT, as written in 3.1. (b) A second device
    function that loads 4-byte halves and delivers the record, one load more per word, one more
    function to build and test. Today's path delivers such records (byte copy), so (a) makes a
    tool that works on 1527 lose every record on 1534, counted. Recommended (a) for stage one
    with (b) as soon as a tool shows DROP_ALIGN above 0 (11.2), because no surveyed tool needs
    it.
17. [v2b] **Where the payload lives** (BRIEF section 4 calls this axis open and gives both sides;
    SYNTHESIS.md decided it in its text). (a) Device memory, a scan kernel and a CPU copy (the
    design). Its stores are [estimate] 0.10-0.56 ns per record for three 8-byte stores (3.5);
    its delivery is two kernels and one CPU copy per pass, unmeasured (the nearest figure: a
    copier moving 1 MiB per ms cost 0.3% / 0.6%); the tool reads only CPU-written memory, so
    the hand-over needs no reading beyond those of 1531-1533. (b) Registered host memory read
    in place by the tool (`host-payload`): no delivery copy. But hand-written per-thread
    stores there cost [v3] 1.0-2.0 times the device figure for an 8-B store (0.060 against
    0.060 ns at the large shape, 0.065 against 0.032 at the anchor) and 3.5-4.0 times for a
    32-B record (3.01 against 0.867 ns at the full shape, 2.99 against 0.748 at the anchor)
    [computed, FIG-17, from `F/basis.md` 4.4; the second revision printed only the dearest
    shape, 2.0 to 4.0 times]; today's real-kernel path with word copies costs 14.6-14.75 ns
    per record there (3.5), [v3] which is registered memory, one ring per thread, the busy
    word and a system fence: an upper anchor, not a prediction for (b); and the tool's process reading
    memory the GPU writes rests on an alias assumption that no document states (BRIEF section
    3). (c) Registered memory with a copy by the agent: the dearer stores of (b) and the copy
    of (a), with no reading saved. Recommended (a). `host-payload`'s own first check (the same
    routed writer with both placements) stays a later, separate question (11.2).
18. [v2b] **One shard or eight by default** (the judges disagree: the cost judge prefers 8 SM
    words, the reader-side judge one word; SYNTHESIS.md broke the tie itself). (a) `NSH` = 1
    provisionally, decided by C5's rule; where C5's difference lies within its resolution, one
    shard stays, because only one shard states A1's memory from the grid alone (3.78 MiB, no
    allowance) and gives one reservation order per process as a consequence. (b) `NSH` = 8
    unless C5 shows one word clearly no dearer: [estimate] 0.1 to 0.7 ns less per every-thread
    record by the two proxies of 3.5, 5.66 MiB at two launches per buffer with an allowance of
    1.5 that rests on an unmeasured per-SM maximum, and no total order. Recommended (a).
19. [v2b] **A1's zero drops** (BRIEF: each shard must hold one launch's burst "with ZERO drops";
    this design: expected at the default, not claimed). (a) Accept that: two launches per
    buffer at the default, a pass in every launch gap expected from an application synchronize
    or the record timer, every missed pass a counted DROP_FULL_BURST; C4 (c) and C7 size `E`
    from the measured k. (b) A larger floor against missed passes: 1.875 MiB per further
    launch per buffer. (c) Zero drops from memory alone, with no assumption about passes: a
    whole item in one buffer, 247.5 MiB for pp512 lane 0 [computed], more than today's 204.0
    MiB; not offered as a default. No option can promise a pass in a gap: no document says
    when a reader kernel completes (G1, G3). Recommended (a).
20. [v2b] **One consumer per map.** (a) One, by a claim; a second gets EBUSY (stage one). (b)
    Several consumers, later (11.2); it needs a position per consumer in every queue and room
    rules on the slowest of them. Recommended (a).
21. [v2b] **A stream map without a device block in a process, and a fatbin left unpatched.** (a)
    Fail closed for the whole fatbin, by the only route the code has (a throw leaves the
    fatbin unpatched): no probe of that fatbin runs, also not those on other maps;
    PRODUCERS_REFUSED says why; and every other route that leaves a fatbin unpatched raises
    FATBINS_UNPATCHED through one listener from the attach side (6.5; in the design). (b)
    Patch the fatbin and turn the calls on the refused map into a constant error return: the
    probes on other maps run, but those attempts are counted nowhere (there is no block to
    count in), a silent class by this document's own definition. (c) As (a) without the
    listener: the other unpatched routes stay visible in the log only, and A6 lists them as
    such. Recommended (a).
22. [v2b] **The frame header: 48 B or 56 B.** (a) 48 B as designed: `overshoot_after` per lap,
    every other loss per pass interval and per producer in LOSS frames; CONSUMED may be low by
    one frame after a consumer crash and ENQUEUED one pass behind the queue after a kill (6.2,
    6.4; both declared) [v3: both for good, and QUEUE_RECORDS one pass behind with ENQUEUED,
    so the slot line of 6.1 may stay off by that pass's records]. (b) 56 B: one more word per frame, used for the cumulative record
    count before the frame (CONSUMED becomes that value at `cons_pos` and is exact after any
    crash; the reader-side reviewer's repair) or for a per-shard count of all refusals in the
    pass interval (the completeness reviewer's) [v3: the same count would let a new owner set
    QUEUE_RECORDS from the last frame in the queue]. Every byte formula of 4.2 changes with it (G
    = 3 x 56 + `CAP` x REC) and the room enumeration is rerun. Recommended (a) for stage one.
    Inside the 48-B header one field changed its meaning in the second revision, and that is
    the user's too: `seq` is (i) the frame's number within its owner's generation, so that a
    consumer can see a missing or overwritten frame (FRAME_GAPS), at the price that a frame no
    longer carries its pass number (in the design); or (ii) the pass number, as SYNTHESIS.md
    had it, with no reader-side check of the queue. Recommended (i): nothing in the document
    uses the pass number on the consumer's side.
23. [v3] **A stream map in the direct run** (`bpftimetool cuda`, `direct_run`; 1533 makes no
    device copies there by design, [verified] `P/runtime/include/bpf_attach_ctx.hpp:168-174`,
    and its pre-pass returns at `bpf_attach_ctx_cuda.cpp:637` without a log line). (a) Refuse
    type 1534 in the direct run: the pre-pass writes PRODUCERS_REFUSED and leaves
    `extra_buffer` 0, so the throw rule of 3.1 leaves the fatbin unpatched (in the design). (b) Run the 1534 pre-pass in the direct run
    too, which needs the delivery thread, the queue and the claim in that mode, none of which
    was examined. Recommended (a) for stage one: the direct run is not on any path the
    acceptance cases use.
24. [v3] **A successor's waiting period after a claim** (6.4, the fourth class). A claimer
    that wrongly found a live holder dead writes its START frame where the old agent may still
    be copying its last frames. (a) Declare that window with the class (in the design): it
    needs a false "dead" verdict of 1533's liveness test and the old agent standing still
    between its claim check and the end of its copy. (b) The successor writes its first frame
    only after a waiting period of a few of the old owner's pass works (its last PASS_WORK_NS
    is in the slot): it narrows the window but cannot close it, because no document bounds how
    long a CPU thread can stand still, and it delays every successor, the normal case of a dead
    owner included. Recommended (a).
