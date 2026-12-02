# Bounded record streams for GPU probes (map type 1534): design (2026-11-29 to 12-01)

> **12-02: the stage one to build is `STAGE1.md`** (reduced from the specification: one shard, one producer
> process, a six-row switch table, a fixed-entry queue, about thirty status words; GPU side unchanged;
> record timer 5 ms by check C4's rule). This file stays the reviewed design behind it.

User 11-29 ("开始设计"): design the record-stream part of the GPU map model, after `gpu/rec-current-20261128` (today's path, map type 1527: one fixed ring per launch-linear thread index in registered host memory, drained by a poll that walks every ring header).

This file is the short version. The specification is `designs/DESIGN-v2.md` ("SPEC" below; "SPEC 4.3" means its section 4.3). Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`; files without a prefix are in `W/proto/recdesign/`.

## Where it stands, and how it was made

**Design only.** Nothing in bpftime was built or changed, nothing ran on the GPU, no git ref was touched. Everything that ran, ran on the CPU: the readers' load script (`analyze_shardload.py`); the review's state models (`c3/recmc.py`, `c3/recmc_runs.py`, `c3/xcheck.py`) and its ptxas and clang-16 runs on PTX forms and small BPF sources; the revisions' model and queue-arithmetic runs (`c3/v2_runs.py`, `c3/v3_runs.py`) and figure arithmetic (`c3/v2_figures.py`, `c3/v3_figures.py`).

| step | what | file |
|---|---|---|
| brief | the task, the user's rules, acceptance cases A1-A9 | `BRIEF.md` |
| 5 readers | memory-model quotes (121 verbatim), consumers, delivery machinery, external designs, load per shard | `facts/basis.md`, `consumers.md`, `delivery.md`, `external.md`, `shardload.md`; digest `facts/DIGEST.md`; raw `readers.json` |
| 6 designs | switched buffers, chunk pool, single ring, payload in host memory, lane-slot rings, consumer first | `designs/switched-buffers.md`, `chunk-pool.md`, `single-ring.md`, `host-payload.md`, `lane-slot-owned.md`, `consumer-first.md` |
| 4 judges | cost, reader side, buildability, correctness | `judgements-digest.txt`, `panel.json` |
| synthesis | one design from the panel | `designs/SYNTHESIS.md` |
| 7 adversarial lenses | figures (12 findings), memory model (9), buildability (9), reader side and accounting (18), interleavings (11), completeness (19), and a state explorer that reported through its model: 78 findings | `refute-findings.md`, `refute.json`; the model in `c3/` (`recmc.py`, `recmc_runs.py`, `c3/README.md`) |
| two revisions | protocol and accounting first, then figures, consumer side, fit with the code, checks; 76 findings accepted, 2 in part (R10, F8), 0 rejected | `designs/DESIGN-v2.md` (SPEC), `designs/LEDGER-v2.md`, `revise.json`, `c3/v2_runs.py`, `c3/v2-output.txt`, `c3/v2-figures.txt` |
| 3 verifiers | accounting, figures, protocol: 6 findings still not fixed and 33 regressions (3 major: two in the exit sequence, one in check C5's drop-path rule); all 39 accepted, 5 in part, marked `[v3]` in the specification | `verify-findings.md`; ledger section "Verification round"; `c3/v3_runs.py`, `c3/v3-output.txt`, `c3/v3-figures.txt` |

Judges' scores (`judgements-digest.txt`, `panel.json`):

| design | cost | reader side | buildability | correctness |
|---|---:|---:|---:|---:|
| switched buffers | 7 | 7 | 7 | 8 |
| consumer first | 7 | 8 | 8 | 6 |
| single ring | 6 | 6 | 7 | 7 |
| lane-slot rings | 5 | 4 | 6 | 6 |
| chunk pool | 4 | 5 | 5 | 6 |
| payload in host memory | 5 | 6 | 4 | 4 |

The base protocol is `switched-buffers` (the one design in which the correctness judge found no interleaving that loses, tears, duplicates or miscounts); the reader's contract is `consumer-first`. Three parts are the synthesis's own and were seen by no judge: lap bits in the reservation word, the take by compare-and-swap, and "quiet" as takes equal to the sealed count. The lenses, the model and the verifiers saw them.

Words used below (SPEC "Words used here" has the full list):
- *producer*: one application process with an agent; it owns one device block and one queue. *Shard*: one reservation word with its two buffers. *Lap*: one use of a buffer between the reader operation that offers it and the one that takes it away (the *seal*). *Take*: the reader's compare-and-swap that moves one record out. *Pass*: one run of the reader (two kernels, then CPU work). *Counters-only pass*: a pass with no scan kernel; it takes no record and only brings the counts to the status words.
- *Pending slot*: reserved in a sealed lap and not yet taken. *Stuck slot*: a pending slot still uncommitted after an application context synchronize that began after its buffer's seal was consumed (SPEC 4.5; a reading, used only for the completeness signal). *Complete pass*: a consumed pass with a scan kernel in which every shard was idle, or sealed with every slot taken, and no untaken slot remained except stuck ones it rescanned; a closed or held shard makes it incomplete (SPEC 4.2, pass step PS6). SYNCS_COVERED: the application synchronize count as of the last complete pass, the end-of-run completeness signal.
- DROP_FULL is split by reason: BURST (the buffer filled between two seals), CONSUMER (the shard was held because the queue had no room), PENDING (the other buffer still held an untaken slot). `overshoot_after`: per lap, only the attempts that reached the reservation word past `CAP`; refusals seen by the writer's first load are not in it.
- *Base*: no agent. *Probe alone*: the probe with the record built and not sent. `lat`: the tool that declares 1530 and 1531 maps (`R/map-model-proto-20261116`). P-numbers (P26, P43-P48, ...) are the quote numbers of `facts/basis.md` section 1. Run names (V8, VC1, ...) are those of `c3/v2-output.txt` and `c3/v3-output.txt`.

## Today against the design

Today is measured (`R/rec-current-20261128/README.md`); the design column is **estimates** (sums of parts measured separately, SPEC 3.5 and 8), never measured in this combination. Every design tokens/s figure is **writer only**: it leaves out what the delivery passes cost the application, which nobody has measured. Beside it stands the figure with that cost (the *pass term*) at the limit check C4 accepts (2% on tg128, 1% on pp512). Neither predicts the whole.

Cells: pp512 = RoPE-K on a 512-token prefill, tg128 = mul_mat_vec_q on 128-token generation, p32 = rms_norm on a 32-token prefill (llama.cpp, TinyLlama 1.1B, llama-bench); "lane 0" = one record per warp leader.

| item | today (measured) | design (estimate) |
|---|---|---|
| kept record, lane 0 | 87.7-92.0 ns (pp512) | 3.5-6.2 ns |
| kept record, every thread | 54.0-54.9 ns (p32) | 1.1-1.6 ns |
| dropped attempt, every thread | 8.8-16.4 ns (p32) | 0.060-0.068 ns |
| dropped attempt, lane 0 | never measured | at most 2.2 ns |
| A1, pp512 lane 0, tokens/s (base 2,509-2,521; probe alone 2,429.9 / 2,450.7) | 2,113-2,115, all delivered | 2,404-2,436 writer only; 2,380-2,412 with the pass term at C4's limit |
| A2, tg128 lane 0, tokens/s (probe alone 45.9-46.7) | 9.7; 474,425,812 / 472,144,177 delivered and 16,549,420 / 18,831,055 dropped (3.4-3.8%) | 41.9-45.6 at 12% kept, 40.2-43.9 at 46% kept (writer only); 41.1-44.6 and 39.4-43.0 with the pass term |
| A3, tg128 every thread, tokens/s (probe alone 46.7-47.0) | 0.80-0.84, all delivered | 42.2-43.8 writer only, at most `E` records kept per completed pass (372,691-377,992 or 94,163-94,317 per token, 1.5% or 0.4%, the two branches below; FIG-7, where branch (i) gives 11.4-11.5 passes per token at this cell's slower token); 41.4-42.9 with the pass term |
| A4, p32 every thread, tokens/s (record built, not sent: 1,350.6-1,353.6) | 513-519 | 1,289-1,311 writer only, if every record were kept; 1,276-1,298 with the pass term at pp512's 1% (C4's p32 cell cannot resolve a limit that fine) |
| A5, two streams through one ring or shard | of 196,608 attempts, 37,552 / 94,351 counted collisions (19.1% / 48.0%); without the busy word 54,864 lost with a success return and 1,723 of 141,744 delivered torn (27.9%, 1.2%) | no collision class, nothing torn (argued, SPEC 5.6 row 6; checked by C6) |
| A6, kernelretsnoop out of the box | p32: 268,164-268,857 delivered, 1,479-2,172 counted drops, 3,962,880 silent (6.3-6.4% delivered); pp512: 135,168 delivered, 69,070,848 silent (0.20%) | no silent class; four declared classes without a count (below) |
| A8, memory for A1 | 204.0 MiB (kernelretsnoop's declaration at that grid: 8,268 MiB) | 3.78 MiB at the default floor; 1.91 MiB with the floor lowered [computed] |
| idle consumer poll | 90 µs at 16,384 threads, 10.75 ms at 720,896 | one slot header per producer and one futex wait, whatever the grid (not measured) |

## The design

**Declaration** (SPEC 2.1). A tool declares type 1534; the call form is unchanged:
```c
struct { __uint(type, 1534); __uint(key_size, 4); __type(value, struct my_record);
         __uint(max_entries, 32768); } events SEC(".maps");          /* optional map_extra: NSH | NP << 8 | QB << 16 */
bpf_perf_event_output(NULL, &events, 0, &rec, sizeof(rec));
```
- `S` = `value_size`, the largest record, a multiple of 8 from 8 to 1,024 B. A slot is an 8-byte commit word and `S` payload bytes.
- `E` (effective entries) = max(`max_entries`, a server floor of 32,768), within a byte cap of 64 MiB. `max_entries` now means records per buffer between two seals, for the whole device and one producer process. A declaration above the cap fails with E2BIG; a floor that does not fit is lowered and reported. Nothing in the geometry reads the launch grid.
- `NSH` = shards per producer, 1 or 8 (one per SM); default 1, provisional until C5. `CAP` = slots per buffer per shard: `E` with one shard, 1.5 times the even spread with eight.
- `QB` = queue size in worst-case buffers (default 2); `NP` = producer processes with their own buffers (default 1).
- Per stream map and producer process, one `cuMemAlloc` block: a header, one 64-bit reservation word per shard (each on its own 128-B line), reader state per shard, counters in 8 rows of 256 (SM, lane) words, and two buffers of `CAP` slots per shard.

**Writer path** (SPEC 3.1-3.3). The routing pass turns a helper-25 call whose map and size are constants, and whose record is an 8-aligned slot of the probe's frame, into a three-argument call of `__bpftime_recstream_emit`. Per lane, no warp collective, no loop, no wait:
- W0: shard = `%smid` & (`NSH` - 1), a hint for spreading load only.
- W1: one relaxed load of the reservation word. Closed or full: one `red` add on the (SM, lane) counter for that reason, return -EAGAIN or -ENOSPC. The word is not touched.
- W2: `atom.acq_rel.gpu.global.add.u64` of 0x40 on the word. It returns the open buffer, its lap bits and the slot index in one read-modify-write. Closed, or index at or above `CAP`: return; the word itself counted the attempt.
- W3: plain 8-byte stores of the record into the slot.
- W4: `st.release.gpu` of the commit word (committed bit, lap bits, record words, slot index).
- Refused at patch time, one counter add each: size 0, above `S` or not a multiple of 8 (DROP_SIZE, -E2BIG); a record not at an 8-aligned `%SP` frame slot (DROP_ALIGN, -EFAULT); a process without buffers (DROP_NORING, -ENOBUFS). A call the pass cannot route reaches the trampoline, which counts it (DROP_UNROUTED, -EOPNOTSUPP) inside its existing non-1527 branch, so 1527 gets no new instruction.

**Reservation word** (SPEC 2.3): COUNT in bits 63-6, LAP (the open buffer's lap number, low 4 bits) in bits 5-2, CLOSED in bit 1, the open buffer in bit 0. Only the reader writes bits 5-0. A carry out of COUNT leaves the word, so no number of adds can change the buffer. A wrap of COUNT needs 2^58 adds on one shard between two reader writes: 3.67 years at A3's whole-device peak of 2,490M attempts/s aimed at one shard [computed: 2^58 / 2.49e9 per s].

**Reader** (SPEC 4.1-4.4). A pass is two kernels on the agent's existing delivery stream, then CPU work on the agent's thread, which never synchronizes; it waits by querying its own stream.
- The switch kernel has one thread per shard and 64 threads that sum the counters. Each shard thread takes the first of nine rows that matches (SPEC 4.3). In plain words: reissue a first scan that did not run; at exit, close the word; seal the open buffer and offer the other, free buffer in one `atom.acq_rel.gpu.global.exch.b64` (the old COUNT is the lap's exact attempt count); do nothing when nothing was reserved; hold the shard when the queue had no room for it, clamping COUNT to `CAP` by compare-and-swap; when the other buffer still holds untaken slots, hold for up to two passes, then close the word; reopen a closed word on a free buffer in the next pass; harvest a closed word's count.
- The scan kernel walks the slots of each sealed buffer below its sealed count. It acquire-loads the commit word; if it is this lap's and this slot's, it copies the record to staging and takes the slot with a relaxed compare-and-swap to 0, adding 1 to the buffer's count of takes. An uncommitted slot is skipped: the reader never waits. A commit word of another lap counts CHAIN_FAULT, a failed take TAKE_FAULT; both must stay 0.

**Reuse rule** (SPEC 4.5): a buffer is offered to writers again only when every slot reserved in its last lap was taken (takes = sealed count). A slot reserved and not yet committed keeps its buffer back; rescans follow at 2 ms, backing off to 200 ms while they take nothing, and the record arrives later in a frame marked LATE. A lane that never commits keeps its shard in a close, scan, reopen cycle for the life of the process (closed one pass period in three or four, one in two under overload); a second such lane in the other buffer closes the shard for good. Nothing is reclaimed in stage one.

**Hand-over and queue** (SPEC 2.4, 4.2, 4.6). Scan kernel, staging, the agent thread after a successful query of its stream, a single-producer single-consumer queue per producer process in the shared segment, the tool. The tool never reads memory the GPU writes. Staging is pinned host memory if `cuMemAllocHost`'s host pointer equals its device pointer on this board, else device memory with a copy ordered after the scan (a board fact, C2). One pass is in flight at a time; nothing is enqueued behind an unfinished pass, and staging is read once. Frames carry a 48-B header with the owner's generation, a frame number and the shard's epoch: DENSE and SPARSE records, LOSS (cumulative counts by reason), STATE (start, exit), PAD.

**When passes run** (SPEC 4.1): after an application synchronize (at most one pass per 2 ms), on a 2 ms record timer that stays on for 20 ms after the last pass that moved records, otherwise every 20 ms or 200 ms. No pass starts earlier than 4 times the previous pass's own CPU work. While no scan kernel could run (no room in the queue, nothing late), the triggers only read the consumer's position and counters-only passes run at 20 / 200 ms. In-call delivery (passes inside the application's synchronize call, at most four per call [inferred from rows R, B1, B2; not in the model]) is off by default. Exit passes run from `atexit`, best effort.

**Room rules** (SPEC 4.2, seven rules). A shard is sealed only if the queue has room for a whole buffer in its worst framing (three headers and `CAP` records in the SPARSE form); room stays reserved for every record still on the device in a sealed buffer; a rescan needs room for its header; frames never wrap (a data frame is split at the queue end, a PAD fills the tail); a LOSS frame is written only if it changed, the last one was read, and room remains, so an absent consumer leaves at most one unread LOSS frame at the end of the queue; 1,024 B are kept for the exit's last frames and the next owner's START frame, which is never skipped. From these [inferred; the arithmetic was enumerated, C3] a live process that holds its claim never takes a record it cannot enqueue; DROP_NO_ROOM, which must stay 0, counts it if it ever does. A slow or absent consumer becomes counted refusals at the writer, for as long as it stays away.

**CPU view** (SPEC 7).
- Status keys through the standard `bpf()` API: `bpf_map_lookup_elem` on key 0x40000000 + 256 x p + w returns word w of producer slot p (0x7FFF0000 + w for the map-level words) in the first 8 bytes of a `value_size` buffer. Keys below 0x40000000 are reserved. A word SEQ is odd while the agent stores a pass's words, so a tool can read a consistent set. The lookup of STATE probes the owner's claim (1533's liveness rule), so a tool that only does lookups sees a dead owner.
- Batch poll, a new symbol `bpftime_syscall_server__poll_gpu_stream`: one callback per frame with producer, pid, generation, shard, epoch, first index, the LATE and REPLAY flags, `overshoot_after`, and LOSS and STATE batches. An idle poll reads one slot header per producer and waits on a futex.
- The old symbol `bpftime_syscall_server__poll_gpu_ringbuf_map` as a shim: one callback per record with the record's own length, in frame order. The callback carries nothing else: no loss, no late flag, no producer. Loss, exit and death appear as warning lines in the loader's own process, as on 1527 today. kernelretsnoop runs unchanged with only the map type changed in its declaration; the harness loader `pt_loader_rec.c` selects type 1527 and needs one line (decision 6).

**Accounting** (SPEC 6). Every attempt performs exactly one atomic count: the reservation word or one counter.
```
per owner of a producer slot:
ATTEMPTS  = RESERVED + OPEN + DROP_FULL + DROP_CLOSED + DROP_SIZE + DROP_ALIGN + DROP_UNROUTED
DROP_FULL = DROP_FULL_BURST + DROP_FULL_CONSUMER + DROP_FULL_PENDING
RESERVED  = ENQUEUED + PENDING + IN_FLIGHT + DROP_NO_ROOM + DROP_EXIT_QUEUE_FULL + LOST_PENDING_AT_EXIT
per producer slot:            QUEUE_RECORDS = CONSUMED + records still in the queue
map level, no producer slot:  ATTEMPTS_NORING = DROP_NORING + their DROP_SIZE + DROP_ALIGN + DROP_UNROUTED
```
- OPEN and PENDING are gauges, and IN_FLIGHT is a flag with a bound, not a count. The first line is exact after every consumed pass during which no attempt was counted on the device; the third whenever no pass is in flight. Must stay 0: TAKE_FAULT, CHAIN_FAULT, TAG_MISMATCH, UNACCOUNTED_MAX (a self-check of takes against copied tags), DROP_NO_ROOM, FRAME_GAPS.
- **Four declared classes without a count**, each visible: a killed process (STATE = DIED); a pass that fails or never completes in a live process (READER_STATE, IN_FLIGHT_BOUND); attempts of application kernels that run after the exit's counting pass (EXIT_QUIET = 0); a live process whose producer claim another process took (CLAIMS_LOST, with the records it held in LOST_WITH_CLAIM). Records stored on the device are bounded by 2 x `NSH` x `CAP` per event; refusals after it are unbounded; no time window is claimed.
- A fatbin left unprobed shows as PRODUCERS_REFUSED (no device block) or FATBINS_UNPATCHED (a failure elsewhere in patching), not as a log line only.

**Memory for A1** (16-B records, `QB` = 2, one producer, pinned staging; SPEC 2.6). With one shard the total is 120 x `E` + 33,984 B [computed].

| setting | `E` | total |
|---|---:|---:|
| one launch per buffer (no missed pass); floor lowered to 16,384 | 16,384 | 1.91 MiB |
| two launches per buffer (one missed pass); the default | 32,768 | 3.78 MiB |
| 8 shards, one or two launches per buffer | 16,384 / 32,768 | 2.85 / 5.66 MiB |
| today's 1527 map for that run | | 204.0 MiB |

## Correctness basis (SPEC 5)

- **Documented** (clauses quoted in SPEC 5.2): the reservation add is atomic and totally ordered with every other operation on the word, across kernels and streams; it is an acquire. The commit is this lane's release for its own stores. The scan's acquire that reads the commit synchronizes with it, so the payload loads cannot return an older write. The seal exchange is a release. Staging reaches the agent through a successful stream query.
- **Inferred** (compositions of quoted clauses): distinct (buffer, lap, index) per reservation and an exact seal count; counter loads as sums of a prefix of the adds; that a commit word's value identifies its one write; at most one successful take per slot per lap; the next pass's exact read of the take counts; the overshoot bound (adds past `CAP` come from one kernel per stream); room rule 6.
- **The reuse chain** (SPEC 5.3), inferred: writer X's stores, X's release, the scan's acquire and take, the end of the scan kernel and stream order, the switch kernel's exchange that offers the buffer again, writer Y's acquiring add, Y's stores. Its two composed links: (a) the exchange's release synchronizes with an add that reaches it only through other writers' adds (P43, P45, P46); (b) kernel end and stream order put an earlier reader kernel's acquires before a later reader kernel's exchange (P48, P47, P48). The memory-model reviewer read both as literal applications of the text, with one reading in (b) when a copy or memset stands between the two reader kernels (device staging). C1 records this; the fallback for either is a per-slot claim.
- **Readings**, complete in SPEC 5.8: the driver's stream query and synchronize carry the edge the text gives the runtime calls; how a CPU load of staging maps to the model; a memset's bytes as writes before the task completes (first use); with device staging, a non-kernel task's start before its completion; the hop from the application's synchronize to the agent's enqueue through the hook's counter; the stuck-slot classification. All but the fourth and the last are shared with 1531-1533. No safety property rests on the last.
- **No run-time check for the payload half of the chain.** The lap bits check the commit word only. If link (a) or (b) failed, a record with the commit word of one lap and payload words of another would be delivered with every fault counter at 0. Only C6's harness, whose records carry a check word, would see it (decision 15).
- **Stated, not checked:** no mixed-size data race anywhere in the process's GPU program (P26). A probe that makes a plain 64-bit access through a 1531 or 1532 lookup result voids the model for the whole process.
- **Measured-only behaviour**, used for performance or with a counted outcome: hardware ids spreading load; reader kernels running beside application kernels; ptxas possibly folding a warp's adds into one atomic; stalls being rare; a late commit becoming visible to a later rescan (PENDING, STUCK_SLOTS, LOST_PENDING_AT_EXIT).
- **State explorer** (C3; `c3/README.md`). Every step of the writer, the two kernels and the CPU's consume step is one atomic transition, explored breadth-first over all interleavings with any number of passes: `CAP` 2, COUNT narrowed to 3 bits and LAP to 2, one shard, two buffers, three writers, one of which never commits.
  - On the synthesis it found four defects (a reopen that did not advance the lap, OPEN published twice, a counters-only pass that took records, a stalled reissued job), all repaired.
  - Under the repaired rules no run showed a violation, apart from the declared COUNT wrap below. Largest runs: V9bk (absent consumer, then exit) 14,575,303 states; V8 13,055,854. All runs of the first revision's `c3/v2_runs.py` together visited 46,380,277 states.
  - Six controls, each with one rule removed, fail as they must (VC1-VC6). The room rules, which the model does not contain, were enumerated as arithmetic: 7 configurations of 49,887 to 162,824 agent states each, no rule broken, smallest room left 0 B.
  - A COUNT wrap is reachable in the narrowed word with unrestricted stale hints, and past it a wrong record is delivered (VW2, VW3): the declared limit, which is why COUNT has 58 bits. With hints stale at most once per writer and lap, as one stream gives, none (VW1).
  - Not covered: 8 shards; the timers and the stuck-slot classification; claims, kill, succession, SEQ and the fold; the second counting pass; the in-call loop; the bound after a failed reader; the split of refusals by reason; anything the memory model allows beyond interleaving (links (a) and (b), late visibility). Under interleaving alone the lap bits and the compare-and-swap take cannot be told from their absence (VP3, VM1, VM2); they rest on SPEC 5 and are tested in C6.

## Expected costs per acceptance case (SPEC 8)

All costs are [estimate] for one shard, from SPEC 3.5; tokens/s are writer only. Two branches for how often passes complete on tg128: (i) a pass completes in every 2 ms period and its own CPU work stays at or below 0.5 ms (10.7-10.9 passes per token); (ii) passes complete only as often as the 1531 deliveries measured with `lat` did (2.9 per token, `R/map-model-proto-20261116`). C4 measures which.

| case | expected | status |
|---|---|---|
| A1 pp512 lane 0 | 3.5-6.2 ns per kept record; 2,404-2,436 tokens/s writer only (0.6-1.0% under the probe alone); zero drops at the default floor while no two consecutive launch gaps (9.4 ms each) both lack a completed pass and the consumer frees the queue (1.74M records/s on average); a missed pass is DROP_FULL_BURST; 3.78 MiB | expected, not claimed (decision 19); the cell resolves 4.95 ns per record, so C5 confirms the order, not the value |
| A2 tg128 lane 0 | 35.2-35.8M attempts/s at the probe-alone speed: loss is certain. Kept: the first `E` reservations after each seal, 351,000-357,000 per token (46-47%) in branch (i), about 94,000 (12%) in (ii) [computed: 32,768 x 2.87-2.88]; refusals at most 2.2 ns each, counted by reason and placed per pass interval by LOSS frames; tokens/s as in the table above | estimate; the lane-0 lower ends have no measurement behind them |
| A3 tg128 every thread | the drop path is the hot path: 24,510,464 attempts per token x 0.060-0.068 ns = 1.47-1.67 ms per token; 372,691-377,992 (1.5%, branch i, at 11.4-11.5 passes per token) or 94,163-94,317 (0.4%, branch ii) kept per token (FIG-7), at 1.1-1.6 ns each; 42.2-43.8 tokens/s writer only, 7-10% below the probe alone; each 0.01 ns on the drop path is 1.15% | estimate; "at the probe-alone speed" is not claimed (decision 13) |
| A4 p32 every thread | 1,289-1,311 tokens/s writer only if all were kept; at the default about 57% delivered in branch (i), the rest DROP_FULL_BURST. All delivered needs `E` = 65,536 with a pass every 2 ms, and `QB` = 4 (10.53 MiB) or a consumer that takes 28.7M records/s | computed from estimates; C4 (h), C8 (d) |
| A5 two streams | every attempt gets its own slot or a counted refusal; nothing torn; no busy word. The cost of two streams adding to one word was never timed | argued (SPEC 5.6); C6 counts |
| A6 no silent class | every class in SPEC 8's table ends delivered or counted with a reason, except the four declared classes | by construction; build tests |
| A7 consumer is the limit | delivered per second = min(attempt rate, `E` / max(period, pass completion time, 4 x the pass's own CPU work), what the consumer frees). 16.4M records/s at the default only under branch (i)'s two conditions; the consumer's capacity under load is unknown, at least 19M/s | parameters with defaults; C4, C8 (d) |
| A8 memory | set by `E`, `S`, `NSH`, `QB`, `NP` and capped in bytes; the only hardware-sized part is 256 (SM, lane) words per counter row; no term contains the grid | computed |
| A9 end of run | certain: every record of the kernels an application synchronize waited for, once a complete pass enqueued after it is consumed (SYNCS_COVERED). It can stand still: a slot that never commits, a full queue. Exit: exact as of the counting pass; later attempts in no word | documented, with the readings above; exit best effort |

**Not in any of these: the pass term**, what the delivery passes cost the application (two reader kernels sharing the GPU, the agent's CPU work, the copy). Nobody has measured it. Nearest figures, not this mechanism: a copier moving 1 MiB every 1 ms inside llama-bench cost 0.3% on pp512 and 0.6% on tg128, with a noise of 0.6% (`R/step0-checks-20261115/README.md:84`); `lat`'s 2,080-B deliveries took 0.30-0.31 ms each on average on tg128 (`R/map-model-proto-20261116/README.md:219`). C4 accepts up to 2% on tg128 and 1% on pp512; C9 is the first measurement of writer, reader and application together. In-call delivery's price for a pass that moves records is also unmeasured: the one estimate is 0.4-1.0 ms per synchronize, 3.9-9.7 s on a tg128 item, a lower bound here.

## What is not claimed

- Zero drops on A1 without a completed pass in each launch gap; A3 at the probe-alone speed.
- Any tokens/s figure as a prediction of the whole: the pass term is unmeasured.
- The consumer's capacity under load: today's 19M records/s is what the slowed application produced, a lower bound.
- Any drain inside a launch; any latency bound.
- A count after a kill, after a failed reader, after a lost producer claim, or of attempts made after the exit's counting pass.
- A run-time check of the payload against the reuse chain.
- Loss shown to an unmodified loader on the old poll symbol other than as a log line.
- Records through a standard libbpf consumer in stage one.
- A uniform sample under loss: the kept records are the first after each seal (keep the oldest).

## Stage one, and later (SPEC 11)

Stage one, all without condition (a check may change a default, a size or a form, not whether an item is built):
- Type 1534 with fixed slots; `NSH` 1 or 8; two buffers per shard; `NP` producer slots; keep the oldest; one consumer per map.
- The device functions; routing of constant-map, constant-size calls with an 8-aligned frame record; the counted refusals; negative errno returns.
- The switch and scan kernels with the full table of SPEC 4.3; staging by the board fact; the queue with the seven room rules; one pass in flight; the guard; the record timer with its hold-off; the rescan back-off; SYNCS_COVERED only on a complete pass, with the stuck-slot classification; in-call mode off by default; the exit passes with EXIT_QUIET.
- Counters-only blocks; the fail-closed refusal; the listener for unpatched fatbins; claims for `NP` producers and one consumer with 1533's liveness rule; succession with generations.
- Status keys, the batch poll, the old symbol as a shim.

Later, each with its trigger (SPEC 11.2): the inline hint and refusal (C2 allows it and C5 shows at least 0.012 ns saved); a third reader kernel or the reversed pass order (C9 rule 2); a bytes-per-pass budget below `E` (C4 shows the pass's CPU work stretching the period); more than two buffers with writer-driven advance and overwrite-oldest (C4 finds an achieved period above 5 periods); the per-slot claim (C1); an init kernel for the control words (decision 15); a 4-byte-load emit function (DROP_ALIGN above 0); a 56-B frame header (decision 22); a lane key; the libbpf `perf_buffer` presentation (C8 (f)); payload in registered host memory (only after its own first check); also a companion status ARRAY (a loader asks), reclaiming a stuck slot (decision 9 (c)), a table of claims for processes without a slot (decision 10) and the rest of SPEC 11.2. Out of scope: changing 1527, draining inside a launch, sampling, blocking when full, a GPU reader in another process.

## First checks, in order (SPEC 13)

Order: what can replace the protocol (C1-C3), what sets the parameters every case depends on (C4, C5), what confirms on the GPU and sizes the defaults (C6-C8), the whole together (C9). None needs a bpftime build except possibly C9. Timed rules use the method of `rec-current-20261128`; "clearly above T" means the measured value less the cell's resolution is above T, and a value within the resolution has its own outcome in every rule.

1. **C1, the two links on the text.** Both accepted: the design as written. Either rejected: the per-slot claim (one more read-modify-write per record; the pair cost 0.417 ns per thread on a lane's own slot, `facts/basis.md` 4.1) and a third commit-word value. The memory-model reviewer accepted both.
2. **C2, forms, registers, call shape, board facts (no timing).** The exchange refused or compiled to the wrong machine code: the seal becomes a bounded compare-and-swap loop (4 tries, then a counted hold). Warps per SM on the four llama.cpp kernels stay 48 / 8 / 36 / 48: go; a step lost and not recovered: C5 measures with the lost occupancy and the user decides. Synchronization domain count other than 1: the type is refused. Host and device pointers of pinned memory equal: pinned staging; else device staging.
3. **C3, the state explorer (CPU; run by the review on the synthesis, rerun for the first revision, its exit runs repeated in the verification round).** Zero counterexamples is the entry condition for C4-C7. A counterexample that needs a wait or a new drop exit removes the design; any other is repaired and the exploration rerun. Rerun whenever SPEC 4.2-4.5 or 6.4 change.
4. **C4, a pass that moves records, inside llama-bench** (a preload shim; a refill kernel with a control arm). (a) Loss clearly at or below 2% on tg128 and 1% on pp512 at 2 ms: the period stands; else (d) the shortest of 5 ms, 10 ms or synchronize-only within the limits, and if none, stop before building. (b) Achieved period up to 1.25 periods: branch (i); above 5: branch (ii) and writer-driven advance moves up. (b2) The pass's own CPU work above a quarter of the period sets the period. (c) Returns k, the longest run of consecutive RoPE-K launch gaps without a completed pass, which sets A1's memory (`E` = 16,384 x (k + 1)). (f) The counters-only pass clearly above 1%: a 200 ms cadence while the queue has no room; clearly above 2%: stop. (g) In-call delivery at most 0.2 ms per synchronize may become a default. (h) p32 gives A4's `E`.
5. **C5, the writer and the drop path on real kernels** (PTX overrides). Drop path on tg128 every thread: clearly at or below 0.09 ns, A3 stands at the measured value; clearly above 0.10, the inline form if C2 allows it and it saves at least 0.012 ns in both passes, else stop; between, decision 13. One word against 8 SM words: clearly above 0.5 ns per every-thread record or 1.0 ns per lane-0 record on any cell, `NSH` = 8; otherwise 1. Kept path above 2 ns (every thread) or 10 ns (lane 0), a value within the resolution of the threshold counting as above: stop and ask the user.
6. **C6, the protocol on the GPU under stress** (two streams, a second process, stalls between reserve and commit, a lane that never commits, at least 10^8 attempts). Zero torn, duplicated or other-lap records, every must-be-zero word 0, the identity exact: go. One violation: stop. Every control (relaxed commit, reuse without the quiet test, plain-store take, a separate selector word) must fail before a zero counts.
7. **C7, RoPE-K's burst and synchronize calls per launch gap** (the census first, then one raw record run). Every gap has a synchronize: A1 has a pass opportunity in each; otherwise it leans on the record timer, and the hold-off is raised to the longest pause without a synchronize if below 200 ms. Context synchronizes per item decide whether the stuck-slot classification exists on this workload (decision 9).
8. **C8, the consumer over the queue format** (CPU). (a) Batch poll clearly below 43.6M records/s (today's per-record callback, GPU idle, `R/rec-current-20261128/README.md:210`): the consumer code is corrected before the format is frozen. (c) Room rules from the reader's side: any violation, stop. (d) Capacity beside a running tg128 against the device budget: says whether the buffer or the consumer binds (A7, decision 2). (e) Held passes above 1% plus the block-wise width: try `QB` = 4. (f) The perf adapter at 1.74M records/s on one core: built later.
9. **C9, writer, reader and application together** (a ten-minute trial says whether it can run before the build; otherwise at the build's first milestone). Rule 1: tokens/s within SPEC 8's range with the pass term at C4's limit: stands; clearly below: SPEC 8 is restated from C9, and decision 13 returns if A3 leaves its accepted band. Rule 2: blocked passes above 1% plus the width: a third reader kernel or the reversed pass order, by which loss dominates. Rule 3: kept share within 2 points of SPEC 8's formula.

## The user's decisions (SPEC 14; numbers are SPEC's, ordered by how much they change)

First option recommended unless said otherwise.

1. **15, the reuse chain's two links (C1).** (a) Accept both, knowing the field has no check for the payload half; (b) accept and add a trailer check (8 B per slot, one store more, unpriced); (c) the per-slot claim, one more read-modify-write per record. Recommended (a). The readings of SPEC 5.8 are the user's to accept too.
2. **17, where the payload lives.** (a) Device memory, a scan kernel and a CPU copy; (b) registered host memory read in place (hand-written per-thread stores cost 1.0-2.0 times the device figure for 8 B and 3.5-4.0 times for a 32-B record; the tool reading GPU-written memory rests on an undocumented alias); (c) registered memory with a copy. Recommended (a).
3. **13, whether A3 is near enough.** (a) Accept A3 at C5's measured drop path while it is not clearly above 0.10 ns (up to 12.5-14.3% below the probe alone, writer only), with the band ending at "clearly above 0.10" (a1) rather than at a measured 0.10 (a2); (b) require 0.90 of the probe alone, which brings the inline form into stage one above about 0.07-0.09 ns; (c) the inline form shown before any build. Recommended (a), (a1).
4. **18, one shard or eight.** (a) `NSH` = 1 provisionally, C5 decides, a tie stays at one (A1's memory from the grid alone, one order per process); (b) `NSH` = 8 unless one word is shown no dearer. Recommended (a).
5. **1, new type or changed 1527.** (a) New type 1534, 1527 untouched as the measured baseline; (b) change 1527 in place. Recommended (a).
6. **19, A1's zero drops.** (a) Expected at the default, not claimed, each missed pass counted; (b) a larger floor, 1.875 MiB per further launch per buffer; (c) a whole item in one buffer, 247.5 MiB, not offered as a default. Recommended (a).
7. **12, the declared classes without a count.** (a) Accept all four, EXIT_QUIET as evidence for the after-exit class; (b) require in-call delivery to bound the first two, at an unmeasured price. An exit handler that waits for the application's kernels is not possible on documented ground. Recommended (a).
8. **9, a writer that never commits.** (a) Its buffer stays retired, the shard cycles, nothing is reclaimed; SYNCS_COVERED stops until a context synchronize lets the slot be classified stuck; (b) hold instead of closing; (c) reclaim after a hooked context synchronize, with a compare-and-swap commit and a quarantine. Recommended (a), (c) later.
9. **6, consumer API and requirement 5.** (a) Status lookups, batch poll and old-symbol shim in stage one; `perf_buffer` later if C8 (f) allows; (b) the standard presentation first. Recommended (a). Inside it: the old symbol as a shim rather than EINVAL on a stream map; and a one-line change to the harness loader's type test (a loader, not the BPF program or the application). Both recommended.
10. **2, what `max_entries` means.** (a) Records per buffer for the whole device and one producer, floor 32,768, byte cap 64 MiB; (b) no floor; (c) floor 65,536 (7.53 MiB), whose gain is unknown. The cap counts staging twice (recommended), once, or by a setting. Recommended (a).
11. **4, loss channel.** (a) Reason-split status words, LOSS and STATE frames, `overshoot_after` per lap; (b) add a companion ARRAY, as 1533; (c) `lost_cb` with the later perf presentation. Recommended (a), (b) when a loader asks.
12. **5, ordering.** (a) Reservation order per (producer, generation, shard), late records flagged in the batch poll; nothing across shards, producers or per thread; (b) a total order per process, which fixes one shard. Recommended (a).
13. **3, policy when full.** (a) Keep the oldest; (b) overwrite the oldest as a map flag, which needs writer-driven advance. Recommended (a).
14. **11, delivery defaults.** Record timer 2 ms, hold-off 20 ms, synchronize gap 2 ms, `QB` = 2, in-call delivery off; alternatives `QB` = 4 (5.28 MiB), a longer hold-off, in-call delivery on. Recommended as listed, each subject to C4 and C8 (e).
15. **10, a second application process.** (a) `NP` = 1: it gets counters only, every attempt DROP_NORING, its death seen afterwards as NORING_STARTED above NORING_EXITED; (b) `NP` = 4 by default (8.32 MiB). Recommended (a), with the two counts rather than a table of claims.
16. **21, a map without a device block, and unpatched fatbins.** (a) Fail closed for the whole fatbin with PRODUCERS_REFUSED, and FATBINS_UNPATCHED through one listener; (b) patch and return a constant error, a silent class; (c) (a) without the listener. Recommended (a).
17. **16, a record not 8-aligned on the probe's stack.** (a) Counted refusal (DROP_ALIGN); (b) a second function that loads 4-byte halves. Recommended (a), (b) once a tool shows DROP_ALIGN above 0.
18. **7, return codes.** (a) Negative errno; (b) today's 0-3. Recommended (a).
19. **8, record size.** (a) Any multiple of 8 up to `value_size`, the size in the commit word; (b) exactly `value_size`. Recommended (a).
20. **14, calls the pass cannot route.** (a) Counted refusal; (b) a weaker write path in the trampoline resting on the `fence.sc` reading. Recommended (a).
21. **22, the frame header.** (a) 48 B, with CONSUMED possibly low by one frame after a consumer crash and ENQUEUED and QUEUE_RECORDS one pass behind after a kill, for good; (b) 56 B with a cumulative record count. Inside (a): the frame number per generation rather than the pass number. Recommended (a).
22. **20, one consumer per map.** (a) One, a second gets EBUSY; (b) several, later. Recommended (a).
23. **23, the direct run** (`bpftimetool cuda`). (a) Refuse 1534 there, counted in PRODUCERS_REFUSED; (b) run the pre-pass there too, unexamined. Recommended (a).
24. **24, a successor's waiting period after a claim.** (a) Declare the window in which a wrongly started successor and the old agent's last copy overlap; (b) wait a few pass works first, which narrows it and cannot close it. Recommended (a).

## Files

All under `W/proto/recdesign/`; the results copy `R/rec-design-20261129/` has the same layout (without `__pycache__`).
- `DESIGN.md` (this file); `designs/DESIGN-v2.md`, the specification (SPEC); `BRIEF.md`.
- `designs/LEDGER-v2.md`: how each of the 78 findings and the 39 verification items was handled.
- Readers: `facts/` (`DIGEST.md` and five reports), `readers.json`.
- Panel: `designs/` (six designs, `SYNTHESIS.md`), `judgements-digest.txt`, `panel.json`.
- Review: `refute-findings.md`, `refute.json`; revisions `revise.json`; verification `verify-findings.md`.
- State model and arithmetic: `c3/README.md`, `c3/recmc.py`, `c3/recmc_runs.py`, `c3/xcheck.py` and outputs; `c3/v2_runs.py`, `c3/v2-output.txt`, `c3/v2_figures.py`, `c3/v2-figures.txt` (FIG-1 to FIG-12); `c3/v3_runs.py`, `c3/v3-output.txt`, `c3/v3_figures.py`, `c3/v3-figures.txt` (FIG-13 to FIG-19).
- Today's measurements: `R/rec-current-20261128/README.md`.
