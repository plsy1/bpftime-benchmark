# Each map's own cost and the framework's cost: the record stream (12-01) and the other four maps (12-02)

User 12-01 ("先把这些都测出来 明确map本身开销和框架开销把这些数据先搞明白"): measure, on real
kernels, what the record-stream design (`gpu/rec-design-20261129`, map type 1534) costs by
itself, and what the probe framework costs, by the method agreed in the NUC session: baseline =
the empty probe; a minimal probe with one operation; differences as throughput drop; real
kernels first. Nothing in bpftime was built or changed: the design's writer is hand-written PTX
put in place of helper 25's body (`BPFTIME_CUDA_PTX_OVERRIDE_DIR`), and its reader runs in an
LD_PRELOAD shim beside the agent.

- Rules: `RULES-rcost.md`, written before any run; addendum 1 (written before c3/c4) and
  addendum 2 (before c5/c6).
- Board: Jetson Orin Nano, sm_87, CUDA 13.2; cpu5 1,728,000 kHz, GPU 1,020 MHz, EMC 3,199 MHz,
  checked before every item. Build: `bpftime-proto-70f7/build-cuda` (004216068). Workload:
  llama.cpp 7874988, TinyLlama 1.1B Q4_K_M, llama-bench `-r 5` with warm-up, graphs on.
- Runs: six timed passes, 112 timed runs, every one rc 0; every override item logged its
  override once; no clock change, no skipped item. Pre-checks (`-r 1`) and the PTX dumps are
  untimed.
- One mistake, repaired by addendum 1: in c1/c2 the framework items (`agent`, `empty`,
  `empty-aa`) never ran, because the item list was built in zsh, where `$c:a` and `$c:e` are
  path modifiers. They ran in c3/c4 with `none` as the bridge; every item's figure against the
  empty probe is the product of a c1/c2 ratio (item / record built) and a c3/c4 ratio (record
  built / empty), pass 1 with pass 3 and pass 2 with pass 4 (`summary_rc.py`).
- Terms: *drop* = throughput drop in percent against the zero point named; *attempt* = one call
  of the record helper; the two figures of a cell are the two passes (or pass pairs). Cells:
  **tg** = `mul_mat_vec_q`, 128-token generation (24,510,464 attempts per token every thread,
  765,952 lane 0); **pp** = RoPE-K, 512-token prefill (22,528 per token every thread, 704
  lane 0); "every thread" or "lane 0" (one record per warp).

## All five maps, one table (added 12-02, addendum 3)

Each map's minimal probe (one operation, constant key, every thread) against its own empty
probe; ns per thread execution [computed]; the two figures are the two passes (or pass pairs).
1530-1533 run as built on the prototype branch (routing pass and delivery thread included);
1534's writer is hand-written to the design, and its zero point is the same probe with the
record built and the call not made (section 2).

| map | operation | tg `mul_mat_vec_q` | pp RoPE-K |
|---|---|---:|---:|
| 1530 thread-local area | entry stores 8 B, exit loads and compares | 2.82 / 2.68%; 0.017-0.018 ns | within resolution |
| 1531 sum array | add 1 to key 0 | 4.75 / 4.31%; 0.028-0.031 ns | within resolution |
| 1532 device per-thread array | add 1 to the thread's own key 0 | **24.73 / 24.55%**; 0.200-0.201 ns | **10.62 / 9.87%**; 1.9-2.1 ns |
| 1533 device hash map | hit on key 0, add 1 | 8.88 / 8.95%; 0.060 ns | within resolution |
| 1534 record stream, dropped | hint load, one counter add, the call | 7.67 / 8.05%; 0.054-0.057 ns | 0.36 / 0.33%; 0.058-0.065 ns |
| 1534 record stream, kept | reservation, record stores, commit, the call | 34.15 / 34.15%; 0.335 ns | 2.18 / 2.33%; 0.40-0.42 ns |

Framework, same passes: the exit-only empty probe 1.96 / 1.94% of tg against no agent, the
entry and exit empty probes 3.20 / 2.79%; on pp within resolution (`analysis-mo.txt`). Every
1531-1533 run counted exactly the thread executions (15,711,207,424 per tg run, 69,206,016 per pp
run; 1533's error words 0). Section 5 has the details.

## Summary

- **Framework.** Loading the agent costs nothing measurable; the empty probe on `mul_mat_vec_q`
  costs 1.8-2.4% of tg throughput against no agent; on RoPE-K it is within resolution.
- **The map's own cost per attempt, measured** (against the same probe with the record built and
  the call not made; the call included):

  | cell | dropped attempt | kept record, one reservation word | kept, 8 SM words |
  |---|---:|---:|---:|
  | tg every thread | 0.054-0.057 ns, 7.7-8.1% | 0.335 ns, 34.2% | 0.349-0.353 ns, 35.1-35.4% |
  | tg lane 0 | 2.54-2.57 ns, 11.1-11.3% | 7.58-7.70 ns, 27.2-27.6% | 7.59-7.65 ns, 27.3-27.4% |
  | pp every thread | 0.058-0.065 ns, 0.33-0.36% | 0.40-0.42 ns, 2.2-2.3% | 0.41-0.42 ns, 2.3% |
  | pp lane 0 | within resolution | 1.5-6.4 ns, 0.3-1.1% (resolution 0.87%) | similar |

- **The reader**, moving 32,768 records per pass (16.3M records/s): 2.6-2.7% of tg throughput,
  0.5-1.4% of pp (resolution 1.1%); every 5 ms (6.5M records/s) 1.0-1.4% and 0.6-0.7%. Passes
  with nothing to move: within resolution. The 2 ms period held inside tg's graph replays: 497-498
  passes per second, one skipped period in the six tg runs at 2 ms, a mean pass of 0.34 ms (0.14 ms of it the
  CPU copy).
- **Where the kept path's cost is** (tg every thread): of 34% for a kept record, the acquire-release
  reservation adds 8.7% over a relaxed one and the release commit 8.4% over a relaxed store; with
  both relaxed (not a correct protocol) it is still 18.5-19.8%.
- **Against the design's estimates:** the dropped attempt matches (estimated 0.060-0.068 ns
  every thread, measured 0.054-0.057; lane 0 estimated at most 2.2 ns, measured 2.5-2.6 with
  the call); a kept record every thread is cheaper per record than estimated (0.34 against
  1.1-1.6 ns), because ptxas merges a warp's 32 adds on the word into one atomic, but its
  throughput cost is large; a kept lane-0 record is dearer (7.6-7.7 against 3.5-6.2 ns).
  Eight words per SM never beat one word.
- **Against the other maps** (NUC table, tg, against the empty probe): 1531 1.6-2.4%, 1533 hit
  about 7-8%. A dropped record every thread costs 7.7-8.1% (map part alone; 11.7-12.5% with the
  tool's own 4.3-4.9%), about a 1533 hit.

## 1. Framework (c3, c4)

| item | tg tokens/s (c3 / c4) | pp tokens/s | drop against no agent |
|---|---|---|---|
| no agent (`base`) | 67.87 / 67.55 | 2,504.6 / 2,503.4 | |
| agent, probe on kernels llama.cpp does not have (`agent`) | 67.93 / 67.62 | 2,504.7 / 2,503.6 | tg -0.09 / -0.10%, pp -0.01 / -0.01% (resolution 0.67 / 0.70%) |
| empty probe on the kernel (`empty`; A/A `empty-aa` 66.64 / 66.21 and 2,520.9 / 2,501.0) | 66.23 / 66.37 | 2,504.1 / 2,504.0 | tg **2.41 / 1.76%**, pp 0.02 / -0.03% (within) |

The NUC table's "about 3%" for the framework on tg (11-17 data) is 1.8-2.4% here.

## 2. Each item against the empty probe (`summary.txt`)

Throughput drop against the empty probe (the two pass pairs), ns per attempt [computed]:

| cell | record built, not sent (tool) | + call, body returns | + dropped attempt | + kept, one word | + kept, 8 words |
|---|---:|---:|---:|---:|---:|
| tg every thread | 4.34 / 4.89% | 4.68 / 5.40% | 11.68 / 12.54% | 37.01 / 37.37% | 37.91 / 38.52% |
| tg lane 0 | 2.05 / 2.61% | 5.90 / 6.30% | 12.94 / 13.60% | 28.70 / 29.49% | 28.88 / 29.19% |
| pp every thread | 0.17 / 0.10% | 0.05 / 0.18% | 0.53 / 0.43% | 2.35 / 2.42% | 2.48 / 2.36% |
| pp lane 0 | 0.16 / 0.09% | 0.24 / -0.42% | 0.62 / -0.24% | 1.28 / 0.35% | 1.26 / 0.29% |

The parts, read inside one pass (c1/c2, `analysis-c12.txt`; resolution in brackets):

| part | tg every thread | tg lane 0 | pp every thread | pp lane 0 |
|---|---|---|---|---|
| the call, body returns 0 | 0.35 / 0.54% (1.71, within) | **3.93 / 3.80%** (0.49); 0.80-0.83 ns | -0.12 / 0.08% (within) | within |
| dropped attempt, without the call | 7.34 / 7.55% (0.43); 0.051-0.053 ns | 7.48 / 7.79% (0.68); 1.71-1.77 ns | 0.48 / 0.25% (0.18) | within |
| kept, one word, without the call | 33.92 / 33.80% (0.29); 0.331-0.333 ns | 24.23 / 24.75% (0.59); 6.75-6.91 ns | 2.29 / 2.25% (0.18) | 1.04 / 0.77% (0.87) |
| kept, 8 words, without the call | 34.86 / 35.01% (0.45) | 24.42 / 24.43% (0.65) | 2.43 / 2.18% | 1.02 / 0.71% |

- The call costs nothing measurable when every thread makes it, and 3.8-3.9% when only lane 0
  does: a divergent call is paid by the whole warp. Inlining the writer would remove it.
- A dropped attempt costs the same per warp whether one lane or all 32 make it (7.3-7.8% on tg
  in both): the warp executes the hint path once either way.
- One word against 8 SM words: the 8 words are never cheaper (tg every thread 0.9-1.2 points
  dearer; lane 0 and pp equal within resolution). The SASS shows a predicated, warp-merged
  ATOMG in both (`forms.txt`), so the word sees one add per warp, not 32.

## 3. Where the kept path's cost is (c5, c6; tg only; `analysis-c56.txt`)

Measurement forms, not correct protocol forms (the reuse chain needs both orderings). Each
against the call alone (`ret`), and the ordering parts as differences:

| form | tg every thread | tg lane 0 |
|---|---:|---:|
| kept, acquire-release add and release commit (the design) | 34.0 / 34.1% | 24.0 / 23.2% |
| reservation add relaxed (no CCTL.IVALL, one MEMBAR less) | 27.7 / 27.9% | 18.7 / 18.0% |
| commit store relaxed (one MEMBAR less) | 28.0 / 28.0% | 20.3 / 19.7% |
| both relaxed (no MEMBAR, no CCTL) | 18.5 / 19.8% | 13.4 / 12.6% |
| the acquire-release add, over a relaxed add | 8.7 / 8.7%; 0.085 ns | 6.5 / 6.4%; 1.8 ns |
| the release commit, over a relaxed store | 8.4 / 8.5%; 0.082 ns | 4.6 / 4.4%; 1.2-1.3 ns |
| both orderings | 19.1 / 17.9%; 0.18 ns | 12.2 / 12.2%; 3.4 ns |

About half of a kept record's cost is the two orderings (two `MEMBAR.ALL.GPU` and a
`CCTL.IVALL` per warp); the rest is the merged atomic, the stores and the extra code.

## 4. The reader (L4; c5, c6)

The shim (`rc_reader.c`, kernels `rc_reader_k.cu`) runs the design's reader in llama-bench: a
switch kernel (one `atom.acq_rel.gpu.global.exch.b64`), a scan kernel (per slot
`ld.acquire.gpu`, 16-B copy to pinned staging, compare-and-swap take), a wait by stream query,
then the agent's CPU copy into a host queue. A refill kernel commits the slots in place of the
writers; `full - refill` is the reader's cost.

| item (empty probe on the kernel) | tg drop | pp drop | passes/s, records/s, mean pass |
|---|---:|---:|---|
| idle passes every 2 ms (against `empty`) | -0.25 / 0.00% (within 0.32) | -0.10 / -0.34% (within) | tg 497-498/s, pp 489/s; 0.17 / 0.23 ms |
| refill stand-in alone, 2 ms (not charged) | 0.81 / 0.95% | within | |
| **reader, 32,768 records per 2 ms** (full - refill) | **2.62 / 2.73%** (0.18) | 1.39 / 0.45% (1.14) | tg 497-498/s, 16.3M records/s, 0.34 ms (CPU copy 0.14 ms); pp 481/s, 15.8M/s, 0.40 ms |
| reader, 32,768 records per 5 ms | 1.43 / 0.99% (0.34) | 0.59 / 0.73% (0.14) | 199/s, 6.5M/s |
| full at 2 ms against the empty probe | 3.41 / 3.66% | 1.01 / 1.22% | |

- Skipped periods: one (refill, c5) in the six tg runs at 2 ms, none elsewhere; untaken slots 0;
  no error. The largest pass was 116-202 ms in every run (one pass; when it happened was not
  examined).
- About 1.6 ns of application time per record moved on tg [computed: 2.6-2.7% of each second
  over 16.3M records].
- This settles the design's open branch: passes complete every 2 ms inside tg's graph replays
  (branch (i), SPEC section 8), at this pass size.

## 5. The other four maps (addendum 3; passes m1, m2; `analysis-mo.txt`)

Probes `pt_mo.bpf.c`, driver `run_mo.sh`, loader `../tools/pt_loader` (1533 prefilled with key 0).
32 timed runs, all rc 0.

| item | tg tokens/s (m1 / m2) | pp tokens/s |
|---|---|---|
| no agent | 67.97 / 67.60 | 2,503.8 / 2,492.2 |
| empty probe, exit (A/A 66.57 / 66.63; 2,518.3 / 2,519.3) | 66.63 / 66.29 | 2,504.2 / 2,518.9 |
| empty probes, entry and exit | 65.79 / 65.72 | 2,500.2 / 2,499.9 |
| 1530 | 63.94 / 63.96 | 2,518.6 / 2,493.1 |
| 1531 | 63.47 / 63.43 | 2,518.3 / 2,493.1 |
| 1532 | 50.16 / 50.02 | 2,238.4 / 2,270.4 |
| 1533 | 60.71 / 60.36 | 2,510.9 / 2,500.2 |

- Resolutions: tg 0.50-0.59%, pp 0.56-1.43%. pp's no-agent run in m2 (2,492.2) sits below the
  empty probe (2,518.9), so pp's framework figure is noise there.
- The entry probe alone (entry and exit against exit only): 1.27 / 0.87% on tg.
- Against the earlier figures of the NUC table (1530 about 0%, 1531 1.6-2.4%, 1533 hit 7-8%
  estimated): those came from the latency tool's forms with other zero points; here, with one
  operation on a constant key against the empty probe, 1530 is 2.7-2.8%, 1531 4.3-4.8% and 1533
  8.9-9.0%. Why 1531 is dearer here than in the 11-18 add-path measurement (0.010-0.015 ns) was
  not examined; every thread adds to one key, so each (SM, lane) shard word takes the adds of
  up to 48 warps.
- 1532 is the dearest by far (0.20 ns per thread on tg, about 2 ns on pp); its cause was not
  examined (its lookup path and its 5.8 MB device array are candidates).

## 6. What it means (inferred)

- For the design: the drop path is as estimated; one reservation word stays (decision 18, C5's
  rule: one word no dearer); the reader's cost is small at 16M records/s and the period holds.
- What is dear is a kept record from every thread (34% on tg) and the divergent call for lane-0
  probes (3.8%). The first is half orderings; a relaxed protocol is not correct by the
  documents, so cutting it needs a different design (for example fewer, larger reservations),
  not a weaker one. The second points at inlining the writer.
- Every-thread records on tg cannot all be delivered anyway (24.5M attempts per token): there
  the hot path is the drop path, 7.7-8.1% (0.054-0.057 ns per attempt).

## 7. Limits

- Hand-written forms of the design in the place of helper 25's body: the real routed call has
  three arguments, not five; the kept form reuses ring slots with no reader (measurement form).
- The reader's records come from a refill kernel, not from the probes; the queue is host
  memory, not the shared segment; one shard; no consumer process.
- One board, one build; two passes per item; lane-0 pp figures sit at the resolution.
- The 8-word form uses `%smid & 7` with all lanes of a warp on one word; a lane key was not tried.

## Files

- `RULES-rcost.md` (with addenda 1-2), `forms.txt` (ptxas + SASS of every override).
- Scripts: `pt_rc.bpf.c`, `build_rc.sh`, `make_rc_ovr.py`, `rc_reader.c`, `rc_reader_k.cu`,
  `run_rc.sh`, `analyze_rc.py`, `summary_rc.py`.
- Analyses: `analysis-c12.txt`, `analysis-c34.txt`, `analysis-c56.txt`, `summary.txt`,
  `analysis-mo.txt`; for the four maps `pt_mo.bpf.c`, `build_mo.sh`, `run_mo.sh`, `analyze_mo.py`.
- `out/` (driver logs per pass), `runs/` (every run's client and server logs, meta, the shim's
  JSON). The dumped and overridden PTX (about 180 MB) stays on the Jetson under
  `W/proto/rcost/dump` and `W/proto/rcost/ovr`; its sha256 names are in `forms.txt`.
