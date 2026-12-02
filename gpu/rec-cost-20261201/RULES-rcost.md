# The record writer's own cost and the framework's cost (rules, 2026-12-01)

User 12-01 ("先把这些都测出来 明确map本身开销和框架开销"): measure, on real kernels, what
the record-stream design's writer (rec-design-20261129, SPEC 3.2) costs by itself, and what the
probe framework costs, by the method agreed in the NUC session (memory
map-cost-measurement-method): baseline = the empty probe; a minimal probe with one operation;
differences reported as throughput drop against the empty probe; real kernels first.
These rules are written before any run. Nothing in bpftime is built or changed.

## Questions

- F: what does the framework cost? (agent loaded with no probe on llama.cpp's kernels; the
  empty probe; both against no agent)
- T: what does the tool's side of the minimal probe cost? (the lane read, the lane test, a
  constant 16-B record built on the stack, helper 25 present but not called)
- C: what does the call into helper 25 cost by itself? (body returns 0 at entry)
- D: what does one dropped attempt cost? (the design's writer with its word full: hint load,
  tests, one `red` on an (SM, lane) counter)
- K1 / K8: what does one kept record cost, with one reservation word for the device (NSH = 1)
  or one per SM (NSH = 8)? (hint load, `atom.acq_rel.gpu` add, two 8-byte loads from the
  probe's record and two stores, `st.release.gpu` of the commit word)

The reader side (the delivery passes, SPEC 4) is not in this round: it needs a shim that runs
reader kernels inside the application; it is the next round (L4).

## Ladder and items

Per kernel set (one exit probe on one kernel), per rate:

| item | object | helper 25 body | difference read |
|---|---|---|---|
| `base` | empty probe, no agent (NO_AGENT) | | |
| `agent` | empty probe on test kernels llama.cpp does not have | | F1 = agent - base |
| `empty`, `empty-aa` | empty probe on the kernel (exit only) | | F2 = empty - base (the framework, L0) |
| `none-t` / `none-w` | lane read, [lane test], record built, call behind `lane == 99` | | T = none - empty |
| `ret-t` / `ret-w` | call on every passing thread | returns 0 (override `ret`) | C = ret - none |
| `drop-t` / `drop-w` | the same | design writer, word full (override `drop`) | D = drop - ret |
| `kept1-t` / `kept1-w` | the same | design writer, NSH = 1 (override `kept1`) | K1 = kept1 - ret |
| `kept8-t` / `kept8-w` | the same | design writer, NSH = 8 (override `kept8`) | K8 = kept8 - ret |

The map's own cost per attempt is D (dropped) and K1 or K8 (kept), plus C, the call, which the
design counts as the map's interface (routed call; inline later). Reported both with and without
C. T is the tool's and F2 the framework's: both reported, neither charged to the map.

Cells (kernel set, workload, rate):
- **tg-t**: `mul_mat_vec_q`, `-p 0 -n 128`, every thread (the worst kernel).
- **tg-w**: the same, lane 0.
- **pp-w**: RoPE-K, `-p 512 -n 0`, lane 0 (an ordinary workload, A1).
- **pp-t**: the same, every thread.

`base`, `agent`, `empty` and `empty-aa` are per workload (tg / pp), shared by the two rates.
26 items per pass.

## Override validity

- The overrides are made from PTX dumped by untimed runs of the four `call-*` objects
  (`BPFTIME_CUDA_PTX_DUMP_DIR`), one variant directory per body, keyed by the dump's sha256
  (`make_rc_ovr.py`). Every dump of an object gets every body.
- Before the timed passes, every override is assembled with ptxas for sm_87 and its SASS is
  read: `kept*` must show ATOMG (or a predicated, warp-aggregated ATOMG) with
  `MEMBAR.ALL.GPU` before it and `CCTL.IVALL` after, `MEMBAR.ALL.GPU` before the commit store,
  and `drop` must show the strong load and `RED.E.ADD.64.STRONG.GPU`. Recorded in
  `forms.txt`.
- A timed item with an override is valid only if its client log shows "PTX override" once
  per dumped module and the sha matches; otherwise the item is invalid and reported as such.
- Untimed pre-checks (one run per override item, `-r 1`): rc 0, the override applied, tokens/s
  printed. A body that crashes or hangs stops the round.

## Runs

- Two passes (`c1`, `c2`), each item once, order shuffled per pass (seed = pass label).
- llama.cpp 7874988, TinyLlama 1.1B Q4_K_M, llama-bench `-r 5 -o json` with warm-up, graphs on,
  build `bpftime-proto-70f7/build-cuda` (004216068), loader `../rec/pt_loader_rec` (map 1527,
  no live drain, thread count 1: the ring is never written), segment 1024 MiB.
- Before every item: cpu5 at 1,728,000 kHz, GPU at 1,020 MHz, EMC unchanged from the pass start;
  apt idle; MemAvailable minus the segment at least 1,024 MiB. A change stops the pass.
- The GPU lock (`flock -o` on the session lock file) is held for the whole pass; every run is
  bounded (`timeout`), and no other CPU-heavy work runs during a pass.

## Reading the numbers

- Per item: the median tokens/s of the 5 samples. Per difference: drop = 1 - t(item) / t(zero),
  in percent, per pass; the reported value is the range over the two passes.
- Resolution of a difference (as rec-current addendum 1): the largest of the pass shifts of the
  two items, the max-min of samples 3-5 of either item, and the A/A pair (`empty` against
  `empty-aa`), in percent. A difference within its resolution is reported as "within
  resolution", with both values.
- ns per attempt, secondary: the time difference per run divided by attempts per run, attempts
  from rec-current-20261128 (tg every thread 24,510,464 per token; lane 0 765,952 per token;
  pp RoPE-K every thread and lane 0 from `analysis-llama.txt`). Marked [computed].
- Not concluded from this round: the reader's cost; contention at other shapes; anything about
  correctness (the measurement form reuses slots without a reader).

## Addendum 1 (written after passes c1, c2 and before c3, c4)

In c1 and c2 the items `agent`, `empty` and `empty-aa` of both workloads never ran: the item
list was built in zsh, where `$c:a` and `$c:e` are path modifiers (the driver logged
"unknown cell"). The other 22 items per pass ran and are valid. F1, F2, T and the A/A term
are therefore taken from two supplementary passes c3 and c4, each with `base`, `agent`,
`empty`, `empty-aa`, `none-t`, `none-w` of both workloads (12 items, shuffled), so that every
one of those differences is read inside one pass. The differences of c1/c2 (C, D, K1, K8 and
"map vs record built") stand as read there, with the resolution computed without an A/A term;
the A/A pair of c3/c4 is reported beside them. The item lists are now built with bash.

## Addendum 2 (written before passes c5, c6): the reader (L4) and an attribution of the kept path

**L4, the reader's cost to the application.** `rc_reader.c` (an LD_PRELOAD shim beside the agent,
pattern of step 0's e3 copier) runs the design's reader inside llama-bench: its own thread,
the application's primary context retained, relaxed capture mode, a non-blocking stream, waits
by `cuStreamQuery` every 50 us, never a synchronize. Kernels `rc_reader_k.cu` (PTX, loaded with
`cuModuleLoadData`): `rc_switch` (one exchange `atom.acq_rel.gpu.global.exch.b64` on the word,
64 threads summing counter rows), `rc_scan` (per slot `ld.acquire.gpu` of the commit word, copy of
16 B into pinned staging, a compare-and-swap take, a count), and `rc_refill`, which commits
`RC_E` slots as the writers would (a stand-in for them). Every period: `full` = refill, switch,
scan over `RC_E` = 32,768 slots, wait, then the agent's CPU work (walk the tags, copy taken records
into a queue in host memory); `refill` = the refill kernel only (control arm); `idle` = switch and
a one-block scan over nothing committed, no copy. A pass never starts before the previous one
ended.
Items (probe: the empty probe, agent loaded): `l4-idle-2000`, `l4-refill-2000`, `l4-full-2000`,
`l4-refill-5000`, `l4-full-5000` (period in us), with `empty` as their zero point, on tg and pp.
Read: R = full - refill (the reader's cost when every pass moves 32,768 records), I = idle -
empty (the fixed cost of passes with nothing to move); refill - empty is the stand-in's cost,
reported, not charged. The shim's JSON gives passes, skipped periods, records, untaken slots,
mean and largest pass time and CPU copy time; a run with err_stage != 0 or untaken != 0 in
`full` is invalid. Limits: the records are the stand-in's, not the probes'; nothing is written to
the shared segment (a host buffer stands in for the queue); one shard.

**Attribution of the kept path (tg only).** Bodies `kept1a` (reservation add relaxed), `kept1c`
(commit store relaxed), `kept1n` (both relaxed): measurement forms only, NOT correct protocol
forms (the reuse chain needs both). SASS in `forms.txt`: `kept1a` drops the CCTL.IVALL and one
MEMBAR, `kept1c` drops one MEMBAR, `kept1n` drops both MEMBARs and the CCTL. Items
`kept1a-t/-w`, `kept1c-t/-w`, `kept1n-t/-w`, with `ret-t/-w` and `kept1-t/-w` in the same pass.

Passes c5, c6: tg: empty, l4 x 5, ret-t, kept1-t, kept1a-t, kept1c-t, kept1n-t, ret-w,
kept1-w, kept1a-w, kept1c-w, kept1n-w; pp: empty, l4 x 5. 22 items, shuffled. Untimed pre-checks
(`-r 1`) of every new item first.

## Addendum 3 (2026-12-02, written before passes m1, m2): the four other prototype maps

User 12-02 ("开搞"): the same method for the other four maps of the model (1530 thread-local
area, 1531 sum array, 1532 device per-thread array, 1533 device hash map), so that all five
(with 1534 above) sit in one table. They run as built on `proto/map-model-70f7bc1f` (004216068,
the routing pass and the delivery thread included), not as overrides.

- Probes `pt_mo.bpf.c`, built by `build_mo.sh`: one operation, constant key 0, every thread:
  `mo1530` the entry stores a constant 8-B value into the thread-local area, the exit loads and
  compares it (entry and exit probes); `mo1531` the exit adds 1 to key 0 (result unused);
  `mo1532` the exit adds 1 to the thread's own key 0 (plain load and store); `mo1533` the exit
  looks up key 0 of a 64-entry hash map, prefilled by the loader (`PT_PREFILL=m:1`), and adds 1
  (a hit; the companion status array declared as 1533 requires).
- Zero points: `empty` (exit-only empty probe) for 1531-1533; `empty2` (entry and exit empty
  probes) for 1530; `empty2 - empty` is reported as the entry probe's framework cost.
- Cells: tg (`mul_mat_vec_q`, thread count 720,896) and pp (RoPE-K, 524,288); every thread only.
  Items per cell: `base`, `empty`, `empty-aa`, `empty2`, `mo1530`, `mo1531`, `mo1532`, `mo1533`;
  16 per pass, two passes m1, m2, shuffled; loader `../tools/pt_loader`; driver `run_mo.sh`.
- Validity: rc 0; the map dump after the run (`maps.json`, `m.kv`) shows the operation happened
  (1531 and 1533 sums above 0, 1533's companion error words 0; 1532 values above 0; 1530 has no
  CPU view and is taken as valid if the run is). The delivery threads of 1531, 1532 and 1533 run
  as by default: their cost is part of the map's.
- Pre-check: every new item once, untimed (`-r 1`), with the dump check.

## Addendum 4 (2026-12-02, written before passes p1, p2): why 1532 is dear

User 12-02 ("查1532 为什么最贵"). What the code says: a 1532 lookup is not inlined by the
routing pass (it inlines 1530, 1531 and 1533; for 1532 it only rewrites adds); it is a call of
the trampoline's helper 1, which goes through the map-type dispatch, computes
`getGlobalThreadId()` (`z * width * height + y * width + x`) and returns
`base + key * threads * value_size + tid * value_size`; the probe then loads and stores its
slot. The array is grid-sized in device memory (5.5 MiB for tg's 720,896 threads, 4 MiB for pp's
524,288). Launch shapes (llama.cpp census): `mul_mat_vec_q` blocks are 32 x 4 x 1, so a warp's 32
lanes take 32 adjacent slots; RoPE-K blocks are 1 x 256 x 1 on grids of 2,048 or 16,384 blocks,
so neighbouring lanes differ in `threadIdx.y` and their slots lie 2,048 or 16,384 apart (16 or 128
KiB): every lane of a warp touches its own cache line [inferred from the formula; checked below].

Hypotheses: H1 the call and its dispatch; H2 the footprint (an array larger than the cache, read
and written once per thread); H3 the scatter (lanes of a warp not adjacent: RoPE-K).

Items (helper 1 replaced in `mo1532`'s patched PTX, `make_1532_ovr.py`, each body valid only for
this probe): `mo1532` as built; `o-null` (returns 0: the call alone, no access); `o-faithful`
(the 1532 path without the type dispatch); `o-tidmod` (the same index modulo 32,749: same
lane pattern, 256 KiB footprint); `o-lane` (one of 256 (SM, lane) slots: neither index nor
footprint); `o-warpmajor` (index = block's linear number x block size + thread's linear number
in its block: a warp's lanes adjacent for any block shape; same bounds and footprint). With
`empty`, `empty-aa` and `mo1531` (a reference), on tg and pp: 18 items, two passes p1, p2.

Read (each against `empty` unless named): dispatch = mo1532 - faithful; H2 = faithful - tidmod;
H3 + index = tidmod - lane; access alone = lane - null; call = null - empty; and warpmajor
against faithful (what the fix would save). Validity: rc 0, the override applied once;
`faithful` and `warpmajor` must count every thread execution in the map dump (sum = thread
executions, nonzero words = threads); `tidmod` and `lane` share slots between threads and lose
increments (not a defect of the form). Pre-check (`-r 1`) of every override item first.

Addendum 4a (before p1, p2): `o-tidmod`'s 64-bit remainder is itself dear (pre-check on tg:
slower than `o-faithful`), so it cannot isolate the footprint. Added `o-tidmask` (the index
ANDed with 32,767: one instruction, 256 KiB): H2 on tg is read as faithful - tidmask. On
RoPE-K the mask keeps 16 distinct slots per warp, still scattered. Items: 20 per pass.
