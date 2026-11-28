# Record streams from GPU probes (1527): the current state. Rules, DRAFT, written before any run, 2026-11-28

The user asked to start record streams ("做记录流"). As with hash maps (gpu/hash-current-20261126), the first round measures today's record path before anything is designed or fixed. That path is map type 1527 (GPU_RINGBUF_MAP), written by helper 25 (bpf_perf_event_output) on the GPU and read by the syscall server's poll function.

- **No fixes this round**, including the defects in section 0.
- **Rules are written before the passes.** Later changes go in dated addenda, each written after one pass and before the pass that follows it, as in RULES-hash-current.md and S8-RULES.md.

Path prefixes used below:
- `P` = /home/jetson/src/bpftime-proto-70f7 (branch proto/map-model-70f7bc1f, HEAD 004216068)
- `W` = /home/jetson/src/bpftime-gpu-work
- `R` = /home/jetson/src/results/gpu (branch benchmark-results/jetson)

Tags:
- [computed]: arithmetic done for this draft.
- [estimate]: a projection.
- [choice]: a rule picked for this round, not derived from any figure.
- [inferred]: read from code and not yet observed in a run.

**Build.** Agent and server for every item come from the worktree build `P/build-cuda` at 004216068 (.so files dated 2026-11-28 16:19). It is set explicitly with `GPU_BUILD`, because `W/run.sh:11-12` otherwise runs the old 4708f409 candidate.
- The record path is identical in three places: this build, tvf-7d02d677, and dev's d4e73d884. Between 7d02d677 and HEAD only 1533 code changed; `nv_gpu_ringbuf_map.*` and `gpu_helper_protocol.h` did not.
- The routing pass leaves a module alone unless it holds a 1530-1533 map (`P/attach/nv_attach_impl/nv_attach_impl.cpp:1018-1054`). The record tools declare none, so they run dev's path.
- No bpftime source is changed or rebuilt this round.

## 0. Today's record path (read from code; nothing here is measured)

- **The call.** A probe's bpf_perf_event_output is a same-module call to `_bpf_helper_ext_0025` (`P/attach/nv_attach_impl/trampoline/default_trampoline.cu:524-585`). It is the only record helper the GPU compile registers (`P/attach/nv_attach_impl/pass/ptxpass_core/src/core.cpp:235-253`).
- **One fixed ring per thread.** The ring is chosen by `getGlobalThreadId()`, the launch-linear index z*W*H + y*W + x (`default_trampoline.cu:194-202`).
  - Each ring is a 24-B header {head, tail, busy, dropped} followed by max_entries slots of (8 + value_size) bytes (`gpu_helper_protocol.h:86-103`).
  - The map reserves thread_count x ((value_size + 8) x max_entries + 24) bytes, plus one unused entry (`local_buffer`), all in the shared segment (`P/runtime/src/bpf_map/gpu/nv_gpu_ringbuf_map.cpp:11-23`).
  - The segment is registered with `cuMemHostRegister`, so the records live in pinned host memory (`P/runtime/src/bpftime_shm_internal.cpp:1563-1621`).
- **Return codes.** Three are counted in `dropped`, one is silent:

  | return | case | counted in `dropped`? | where |
  |---|---|---|---|
  | 1 | tid >= max_thread_count, or the map is not 1527 | no (silent) | :538-543 |
  | 3 | record larger than value_size | yes | :550-553 |
  | 2 | busy-word CAS failed (collision) | yes | :554-559 |
  | 2 | ring full | yes | :560-568 |

  - All three counted cases share one uint32 per thread, so the counter cannot tell them apart.
  - Return codes are positive, not negative errno, and `ctx` and `flags` are never read [inferred].
- **Successful write.** In order: a CAS on the busy word, membar.gl, volatile loads of tail and head, a byte-by-byte copy of an 8-B size word plus data_size bytes, membar.sys, a store of tail+1, membar.gl, and an exchange to release busy (`:574-584`, byte loop `:188-192`).
- **Thread count.** `BPFTIME_MAP_GPU_THREAD_COUNT` in the server's environment, else 1024 (`P/runtime/src/handler/map_handler.cpp:1107-1117`).
  - On `bad_alloc` the server retries with half the count and logs a WARN (`:1589-1616`).
  - A request larger than the whole segment probably throws Boost's length_error, not bad_alloc, and ends as ENOMEM without halving (`:1222-1256`, see the comment there) [inferred]. The readers disagreed on this, so pre-check P2 settles it.
- **Drain.** `bpftime_syscall_server__poll_gpu_ringbuf_map`, found with dlsym (`P/runtime/syscall-server/syscall_server_main.cpp:744-758`), calls `drain_data` (`nv_gpu_ringbuf_map.cpp:56-104`).
  - Every call walks all thread_count headers.
  - Each record is passed as (data, size) only, with no tid, sequence number or drop count. Delivery order is thread-major.
  - Drops reach the tool only as a server log WARN, "the GPU dropped N records since the last poll (M in all)" (`:97-101`). Earlier runs show that line in `server.log`, for example `W/runs/fin-B-sample-r1/server.log`: "dropped 2 records since the last poll (2 in all)".
  - Lookup, update, delete and next_key return ENOTSUP (`:110-137`).
  - Creating a 1527 map creates a CUDA context in the loader (`map_handler.cpp:1574-1587`).
- **The harness has no record consumer today.**
  - `W/proto/tools/pt_loader.c` never polls.
  - At exit it would look up every key of a 1527 map, and each lookup fails with an error line (`pt_loader.c:149-203`).

## 1. Questions and the rule for each (fixed before any run)

**Q1. Accounting.** Does every helper-25 call end as exactly one of three outcomes, with nothing left in a ring after the final drain? The outcomes are: delivered, counted drop, or silent (return 1).
- **Measured by:**
  - Pass k1 (pt_victim, `REC_CHK`): the program adds 1 to per-kernel words for each probe run and for each return code 0/1/2/3.
  - The loader's counts.
  - The last "(M in all)" in `server.log`.
  - On llama.cpp, the census constants (section 3.5).
- **Rule (pt_victim):** delivered = ret0; M = ret2 + ret3; ret1 = the computed silent count; ret0+ret1+ret2+ret3 = probe runs = expected attempts (table 3.4).
  - Exact equality is expected.
  - Any difference is reported first, before any cost, and that item's cost numbers are not used.
- **Rule (llama.cpp):** delivered + M + silent must equal expected attempts. Silent is 0 where thread_count >= the probed kernel's largest launch; for rec-silent it is computed from the census per-launch sizes. A non-zero remainder is reported as "unaccounted N of E".
- **Content checks** (every item): tid < thread_count, size = the data size, each tid's `val` non-decreasing in delivery order, and no tid with more records than its expected attempts. Any violation is a protocol finding.

**Q2. Cost of a successful record (write path).**
- **Measured by:**
  - pt_victim: rec-t against none-t by slope (D16 against D, G8 against G).
  - llama.cpp: p32 rec-store against none-t, as s per run per delivered record. Its counts are never-full by construction (section 3.5).
- **Rule:**
  - The pt_victim figure is reported with its resolution (section 4); a figure below resolution is reported as "< resolution". The p32 figure is then the cost.
  - "Per record" is reported only for items with dropped = 0 and silent = 0. Everything else is reported "per attempt (mixed)".
  - A slope differing by more than 10% between passes is reported, not re-run (as in hash-current and S8).

**Q3. Cost of a dropped call (ring full) and of a silent call (tid >= thread_count).**
- **Measured by:** pt_victim rec-t-full and rec-t-silent, each against none-t by slope.
- **Rule:** reported per attempt with resolution. When both the drop slope and the write slope are above resolution, their ratio is reported.
- **Expectation from the code:** a dropped call takes a CAS, two membar.gl, two volatile loads and an atomicAdd on registered memory (`default_trampoline.cu:554-568`). This sets no threshold.

**Q4. Placement and rate.** Entry against exit: pt_victim rec-te against rec-t (each against its own none), and p32 rec-te-store against rec-store. Per warp leader against per thread: pt_victim, p32, pp and tg.
- **Rule:** a difference greater than max(10%, resolution) is reported as a difference; otherwise "the same within resolution".
- **Entry coverage on llama.cpp:** p32 rec-te-store must deliver exactly 4,233,216 records with dropped = 0 (the Q1 rule). This is unverified today; only exit probes were count-checked (`R/llama-census-20261113/README.md:66-79`).

**Q5. Record size and ring layout.**
- **Size:** pt_victim rec-t (16 B), rec-t-56 and rec-t-128, against none-t. none-t builds the same 128-B record for all three, so only the copy length differs.
  - Rule: ns per byte [fit] is reported if the 128-B and 16-B slopes differ by more than resolution; otherwise it is a bound.
- **Layout:** p32 rec-krsx (kernelretsnoop's map: 56-B record, 1024-B value, 16 entries) against rec-56x (56-B value).
  - Both drain only at exit, so their delivered and dropped counts are the same by construction.
  - Rule: |difference in s per run| greater than the larger pass-to-pass spread of the two items is reported as a layout (stride) effect; otherwise "none found at this size".

**Q6. Cost on llama.cpp.** For each cell, the t/s of base, decl, none and rec items, split three ways:
- decl - base: the map, the loader's CUDA context and the drain loop;
- none - decl: the probe, the rate filter and the record build;
- rec - none: helper 25 and what it causes.

Cross-check with gpu_ext, which measured on an RTX 5090, not the Orin (RESEARCH_DIRECTIONS origin/main:61-69): warp-leader records on 1527 lost 90.7% of throughput there.
- Rule: if pp:rec-gx's throughput loss (1 - t/s / base t/s, gpu_ext's definition) is >= 50% in both passes [choice], RESEARCH_DIRECTIONS states "reproduced in kind on the Orin" with the Orin number.
- If it is < 50%, it states "does not carry over to the Orin", with the Orin number.

**Q7. Completeness at the examples' settings** (16 entries, 10 ms poll; `example/gpu/kernelretsnoop/kernelretsnoop.c:101`). Delivered, dropped and silent are reported per cell, plus a 1 ms poll on p32.
- **Rule:**
  - "Keeps up" means dropped = 0 in both passes; otherwise the dropped share is reported.
  - The 1 ms poll "helps" if its dropped share is below the 10 ms item's in both passes.

**Q8. Memory.**
- **Reported:**
  - reserved bytes (formula, at the effective thread_count);
  - segment size;
  - MemAvailable before, after and at its lowest during the item;
  - the loader's RssAnon and RssShmem;
  - the loader's CUDA context (decl against empty on pt_victim);
  - delivered bytes (delivered x data size);
  - reserved/delivered [computed];
  - rows for storage bounded by the hardware [computed].
- **Rule:** an item whose effective thread_count (server INFO, no "Clamped" WARN) differs from the request is invalid.

**Q9. Consumer.**
- **Reported:**
  - Part D: the idle poll time against thread_count.
  - The final drain's throughput (records/s, pt_victim D16).
  - The consumer's CPU on llama.cpp.
- **Rule:**
  - Fit median t_poll(N) = a + b·N and report b in ns per header [fit].
  - A poll interval I is "achievable at N" iff median t_poll(N) < I.
- **Drain-mode rule:** a zero point that polls every 10 ms may serve an item that drains only at exit only if part D shows the idle poll at that N below 1% of the interval [choice]. Otherwise a matching zero point (none-x, drain at exit) is added by addendum before the llama passes.

**Q10. Start-up.**
- **Reported:**
  - The loader's load_ms (`bpf_object__load`: map construction with zero-fill, plus cuCtxCreate) against reserved bytes (part D and the llama cells).
  - On pt_victim D: client_ms(decl) - client_ms(empty).
- **Rule:** report ms per GiB [fit]. If load_ms >= 1 s at any size used, record that `run.sh`'s ready check is unsafe at that size; it waits only for 1 s of log silence (`W/run.sh:26-31`). This round avoids the problem with `run_rec1.sh` (section 6).

**Q11. Sizing behaviour (pre-check P2).** Three requests at a 128 MiB segment: one that fits; one above free space but below the segment size; one above the segment size.
- **Rule:**
  - Each outcome (created, halved with WARN, or ENOMEM) is reported as observed.
  - RESEARCH_DIRECTIONS's statement that the server halves its thread count (line 45) is corrected to the observed behaviour.
  - No timed item depends on the outcome: every timed item's segment is larger than its map, and validity requires effective = requested.

**Q12. Busy collisions where a ring cannot fill.** The leader cell probes four tg128 kernels, with only thread 0 writing, thread_count 1, and 131,072 entries.
- The process makes 78,202 calls (`W/proto/hashdesign/build/s8/analysis-add3.txt`), so "full" is impossible even with no drain. Oversize is impossible because data equals value_size.
- In this cell, therefore, every counted drop is a CAS collision.
- **Rule:**
  - dropped > 0: collisions are observed; report the count per run with graphs on and off.
  - 0 in both passes: "none observed at one record per launch", not "impossible".
- Elsewhere, return 2 covers both full and busy, and drops are not attributed (section 7).

## 2. Already known, not re-measured

| what | figure | source | use here |
|---|---|---|---|
| Upstream micro "GPU Ringbuf" on the Orin (16-entry rings of 16-B events, 1,024 slots, loader never polls) | dev 34.4-214.4 us per launch; official 37.5-209.7 us; baseline 27.6-159.8 us. Measures the full/drop path and the silent path | `R/compare-20261110/summary.md:7-11,32-37`, `README.md:95-107` | not re-run (old bases 4708f409/c115b33d); pt_victim rec-t-full and rec-t-silent measure both paths on 70f7 |
| dev's drop accounting on a full ring | restoring the full check before the CAS removes 11.9 / 6.2 / 7.8 us per launch | `R/ablate-20261110/README.md:22` | context for Q3 |
| Sampling probe, thread 0, 201 launches, old dev base | 186 delivered + 15 counted = 201; repeats 187/184/184 + 14/17/17; 574-586 us per launch against 170-178 (empty probe) and 162-163 (no agent) | `R/fixes-20261109/protocol/README.md:99-103`; `R/fixes-20261109/README.md:172-180` | accounting at small scale; k1 checks it at up to 1.6M per run |
| kernelretsnoop example on dev | 128 of 128 | `R/compare-20261110/README.md:112-118` | not re-run |
| Hand-written record pieces on empty kernels (not helper 25) | 32-B per-warp record with membar.sys: 10.06 ns per warp (registered), 7.98 (device); unfenced 1.61 / 1.50. Per-thread coalesced 32-B record: 2.99 ns per thread (registered). membar.sys 6.9 ns, membar.gl 1.0 ns per warp. Per-lane add on its own word: 0.291 ns (registered) vs 0.057 ns (device) | `R/step0-checks-20261115/README.md:47-50,68-73`; `R/step0b-checks-20261116/README.md:23,46-55` | reference for reading Q2/Q3 only |
| bpf() drain (ARRAY 40-B, one reader) | 7.18M records/s | step0 e6-a (`R/step0-checks-20261115/README.md`, section 6) | not 1527's path; Q9 measures drain_data |
| Segment limits | 2,047 MiB registers, 2,048 MiB fails; start-to-main 0.27 s at 128 MiB, 1.64 s at 2,047 MiB | `R/step0-checks-20261115/README.md:105` | feasibility cap (section 3.7) |
| Census, exact counts | rms_norm p32 705,536 per run (4,233,216 per -r 5 process); RoPE-K pp512 11,534,336 per run; mmvq tg128 3,137,339,392 per run (15,711,207,424 per process); four-kernel leader 78,202 per tg process | `R/llama-census-20261113/README.md:66-79`; `R/hash-current-20261126/README.md:77-81`; S8 `analysis-add3.txt` | expected attempts |
| Default 1,024 slots on llama.cpp | 99.60% of rms_norm pp512 threads not counted | census README:66-79 | the silent class, measured here for 1527 |
| Filter cost | the rate filter alone costs 16.2-16.3% of tg128 (graphs on) | `R/hash-current-20261126/README.md:69` | why every cell has its own none item |
| Base rates | p32 1376.0 / 1376.1 t/s; tg128 68.00 / 67.84; pp512 2,490 / 2,509 | hash-current README:61,68; `R/map-model-byvalue-20261126/README.md:39` | base still runs in every pass |
| Item walls | pt_victim items 9.4-10 s; p32 rms tools 35-36 s; tg mmvq-only 62-64 s; tg four-kernel 114-118 s; pp512 four-kernel 158-163 s | driver logs under `W/proto/{hash,meas,hashdesign/build/s8}/out/` | time estimates |
| gpu_ext (RTX 5090, not the Orin) | warp-leader RoPE-K on 1527: 90.705% loss, 892 MiB for 22 MiB of records; final-only drain 90.81%; per-warp device array 5.4-5.6%; per-thread 80-B: 99.49-99.91% | RESEARCH_DIRECTIONS origin/main:61-69; `R/buffer-survey-20261111/notes.txt:135-152` | context only; pp:rec-gx is the Orin counterpart |

## 3. Workloads, items and memory

### 3.1 Terms

- **attempt:** one helper-25 call.
- **delivered:** passed to the loader's callback.
- **dropped:** counted in `dropped`.
- **silent:** return 1, counted nowhere.
- **left:** in a ring after the final drain; required to be 0.
- **Regime of an item:**
  - *never-full*: by construction, records per tid ≤ max_entries;
  - *drop by construction*: deterministic drops, for example 1 entry with drain at exit;
  - *mixed*: depends on the drain, so measured.

### 3.2 pt_victim sizes (`W/proto/tools/pt_victim.cu`; probes on both kernels, `PT_SET_TEST`)

| size | command | launches | threads | records per tid |
|---|---|---|---|---|
| D | `pt_victim 1 0` | 1 x pt_kdiv (391 x 256) | 100,096 | 1 |
| D16 | `pt_victim 16 0` | 16 x pt_kdiv | 1,601,536 | 16 |
| G | `pt_victim 0 2` | 4 x pt_kflat (300 x 48) via a graph | 57,600 | 4 |
| G8 | `pt_victim 0 8` | 16 x pt_kflat via a graph | 230,400 | 16 |

- D16 replaces the D4 of hash-current and S8. It gives 1,501,440 extra records instead of 300,288 [computed].
- S8's resolution of 43 ns over 300,288 extra calls implies a D spread of about 12.9 ms [computed]. At that spread D16 against D resolves about 8.6 ns per record [estimate]. G8 against G stays at S8's 127 ns.
- Warp leaders, by `%laneid` == 0: 3,128 per pt_kdiv launch and 600 per pt_kflat launch [computed]. The 48-thread blocks have a partial second warp, whose lane 0 is thread 32.

### 3.3 Tool variants (one object per variant, `pt_rec.bpf.c`)

**Record.** The program always builds a 128-B record on the stack: {u64 tid, u64 val, zeros}.
- tid is the trampoline's 3-D getGlobalThreadId, computed from helpers 503, 504, 505 and 508 (`get_grid_dim`, registered at `core.cpp:250`).
- val is globaltimer (502).
- data_size (`REC_SZ`) defaults to 16 B, so the CPU sees (tid, value) pairs. All value sizes are multiples of 8.

**Variants:**
- **Rates:**
  - t: every thread;
  - w: the warp leader, `%laneid` == 0 via helper 511. tid & 31 is not the lane in RoPE-K's (1,256,1) blocks;
  - l: global thread 0 only.
- **Placement:** exit (kretprobe, the default) or entry (kprobe, the `-te` items).
- **Zero points, each declaring the same 1527 map:**
  - **base:** no agent. The application alone.
  - **empty** (pt_victim only): the existing `empty2_test`, with no 1527. The kernels' own slope.
  - **decl:** probes return at once and 1527 is declared. This isolates the segment, the loader's CUDA context and the drain loop scanning empty rings.
  - **none-\*:** the same placement, rate filter and 128-B record build. Helper 25 sits behind a branch that is never taken (`val == 0`); the never-taken call also keeps the same stack frame. This is everything except the helper.

### 3.4 pt_victim items (segment 512 MiB [choice]; thread_count 131,072 unless stated; map 16-B value)

| item | what | entries | drain | regime | memory [computed] |
|---|---|---|---|---|---|
| empty | `empty2_test` | - | - | - | 0 |
| decl | probes return; 1527 declared | 16 | at exit | - | 51.0 MiB |
| none-t | every thread, exit, record built, no helper | 16 | at exit | - | 51.0 MiB |
| rec-t | every thread, exit | 16 | at exit | never-full | 51.0 MiB |
| rec-t-full | every thread, exit | 1 | at exit | drop by construction | 6.0 MiB |
| rec-t-live | every thread, exit | 16 | every 1 ms | never-full | 51.0 MiB |
| none-te / rec-te | as none-t / rec-t, entry | 16 | at exit | never-full | 51.0 MiB |
| none-w / rec-w | warp leader, exit | 16 | at exit | never-full | 51.0 MiB |
| rec-t-56 / rec-t-128 | data and value 56 / 128 B | 16 | at exit | never-full | 131.0 / 275.0 MiB |
| rec-t-silent (D, D16 only) | thread_count 65,536 | 16 | at exit | never-full, 34,560 silent per launch | 25.5 MiB |
| rec-t-over (k1 only) | data 24 B into value 16 | 16 | at exit | every call returns 3 | 51.0 MiB |

Bytes per thread [computed]: (16+8) x 16 + 24 = 408; 1 entry: 48; 56-B value: 1,048; 128-B value: 2,200.

Expected counts, delivered / dropped / silent [computed from pt_victim.cu]:

| item | D | D16 | G | G8 |
|---|---|---|---|---|
| rec-t, rec-t-live, rec-te, rec-t-56, rec-t-128 | 100,096 / 0 / 0 | 1,601,536 / 0 / 0 | 57,600 / 0 / 0 | 230,400 / 0 / 0 |
| rec-t-full | 100,096 / 0 / 0 | 100,096 / 1,501,440 / 0 | 14,400 / 43,200 / 0 | 14,400 / 216,000 / 0 |
| rec-t-silent | 65,536 / 0 / 34,560 | 1,048,576 / 0 / 552,960 | - | - |
| rec-w | 3,128 / 0 / 0 | 50,048 / 0 / 0 | 2,400 / 0 / 0 | 9,600 / 0 / 0 |
| rec-t-over | 0 / 100,096 / 0 | 0 / 1,601,536 / 0 | 0 / 57,600 / 0 | 0 / 230,400 / 0 |

pt_victim launches on one stream and its graph is serial, so no two threads share a ring at the same time; busy collisions are expected to be 0 [inferred].

### 3.5 llama.cpp cells

All cells: llama-bench TinyLlama Q4_K_M, `-r 5` with warm-up (never `--no-warmup -r 1`; census README:96-98), graphs on as built, llama.cpp 7874988, 16-B value unless stated.

Expected attempts per process:
- per thread: from the census;
- per warp leader: per thread / 32, exact because every llama block size is a multiple of 32 (census SQLite) [computed].

| cell | kernel, workload | thread_count | per thread | per warp leader | most records on one tid | segment [choice] |
|---|---|---|---|---|---|---|
| p32 | rms_norm, `-p 32 -n 0` | 16,384 | 4,233,216 | 132,288 | 270 (45 per run x 6; census slot 0 = 45) | 512 MiB |
| pp | RoPE-K, `-p 512 -n 0` | 524,288 | 69,206,016 [computed 6 x 11,534,336] | 2,162,688 | 132 [computed] | 1,024 MiB |
| tg | mul_mat_vec_q, `-p 0 -n 128` | 720,896 | 15,711,207,424 | 490,975,232 | 35,255 (S8) | 512 MiB |
| ldr | four kernels, tg128, global thread 0 | 1 | - | - | 78,202 | 128 MiB |

Items per pass (base runs with no agent; "10 ms" = the loader polls every 10 ms):

| cell | items (entries, drain) | regime of the rec items | memory [computed] |
|---|---|---|---|
| p32 | base; decl (16, 10 ms); none-t (16, 10 ms); rec-t (16, 10 ms); rec-t-1ms (16, 1 ms); rec-store (288, at exit); none-te (16, 10 ms); rec-te-store (288, at exit); none-w (16, 10 ms); rec-w (16, 10 ms); rec-56x (56-B record and value, 16, at exit); rec-krsx (56-B record, 1024-B value, 16, at exit); rec-silent (thread_count 8,192, 288, at exit) | store, te-store and silent: never-full (270 ≤ 288). 56x and krsx: drop by construction, with the same counts. t, w, 1ms: mixed (about 19 launches per 10 ms on average [computed: 45 per 23.3 ms]) | 6.4 MiB (16 entries); 108.4 MiB (288); 16.4 MiB (56x); 258.4 MiB (krsx); 54.2 MiB (silent) |
| pp | base; decl; none-t; rec-t; none-w; rec-w (all 16, 10 ms); rec-gx (warp leader, 32-B record and value, 44 entries, 10 ms: gpu_ext's sizes) | mixed: at most 6 probed launches per 10 ms window (four-kernel figure, census timeline) | 204.0 MiB; rec-gx 892.0 MiB |
| tg | base; decl; none-w; rec-w (16, 10 ms). none-t and rec-t only in the gated passes t1/t2 (section 5.4) | drop-dominated expected: up to 38 mmvq launches per 10 ms > 16 entries | 280.5 MiB |
| ldr | ldrf-r (filter and record, no helper), ldr-r, each with graphs on and with `GGML_CUDA_DISABLE_GRAPHS=1` (-ng); base-ng. tg:base from the tg cell | never-full by construction (78,202 < 131,072) | 3.0 MiB |

### 3.6 Memory per variant [computed: thread_count x ((value+8) x entries + 24)]

| layout | bytes/thread | 16,384 | 131,072 | 524,288 | 720,896 | 4,194,304 (largest launch) |
|---|---:|---:|---:|---:|---:|---:|
| 16-B value, 16 entries | 408 | 6.4 MiB | 51.0 MiB | 204.0 MiB | 280.5 MiB | 1,632 MiB |
| 56-B value, 16 entries | 1,048 | 16.4 MiB | 131.0 MiB | 524.0 MiB | 720.5 MiB | 4,192 MiB |
| 32-B value, 44 entries (gpu_ext) | 1,784 | 27.9 MiB | 223.0 MiB | 892.0 MiB | 1,226.5 MiB | 7,136 MiB |
| 1024-B value, 16 entries (kernelretsnoop) | 16,536 | 258.4 MiB | 2,067 MiB | 8,268 MiB | 11,368 MiB | 66,144 MiB |

For comparison with the goal, rings bounded by the hardware at the 408-B size [computed]:
- one per warp slot (8 SMs x 48 = 384): 156,672 B;
- one per SM (8): 3,264 B.

### 3.7 Infeasible or not run, and why

- **The binding cap is the 2,047 MiB registration limit** (step0 README:105), not the 3.7 GB /dev/shm.
  - kernelretsnoop's layout at 131,072 threads (2,067 MiB), at 524,288 and above: over the cap.
  - The 56-B layout at 4,194,304 threads (4,192 MiB): over the cap.
- **Per thread on every kernel** at 16-B / 16 entries (1,632 MiB) fits under the cap, but is not run.
  - The harness names kernels per SEC in sets of at most 4 (`pt_common.h:47-71`).
  - Demand is 192.56M records per pp512 run.
  - It stays as computed rows.
- **RoPE-K never-full** needs 132 entries: 1,596 MiB [computed]. It is not run [choice]: llama.cpp's own memory beside it is unknown and there is no swap. p32 rec-store gives the producer-only cost.
- **REC_CHK on llama.cpp's large cells:** about 251 s per tg128 run on mmvq per thread (3.1e9 adds at about 80 ns on registered words; harness reader, from step0's 82-106 ns per op). Counts there come from the loader and the census only.
- **mmvq per thread with drain at exit:** 35,255 records per tid. Not storable.

## 4. Metrics and how each is obtained

- **Throughput:**
  - llama.cpp: median `samples_ts`; s per run = tokens / t/s. RUNS = 6 for p32 and pp, 5 + 1/128 for tg (`analyze_s8_llama.py:19-22`).
  - pt_victim: `client_ms` (`run.sh:35-39`).
- **Per record or attempt by slope (pt_victim):**
  - [ms(X,D16) - ms(X,D) - (ms(Z,D16) - ms(Z,D))] / (n(X,D16) - n(X,D)), where X is the item, Z its zero point and n the counts in table 3.4. The same for G8 against G.
  - Resolution = the spread of Z's D and D16 times across passes / extra records (S8 rule, `S8-RULES.md:55-60`).
- **Per attempt on llama.cpp:** (s/run(X) - s/run(Z)) / (attempts per process / RUNS).
- **Completeness:**
  - delivered: the loader's callback count;
  - dropped: the last "(M in all)" in `server.log` after the final drain, 0 if absent;
  - silent: expected - delivered - dropped [computed]. In k1, exact from chk ret1. For p32 rec-silent it is cross-checked against Σ max(0, threads per launch - 8,192) from `census/p32-*.csv`;
  - left: tail - head after the final drain, which must be 0. The loader polls until a call returns 0;
  - per-tid checks as in Q1.
- **Memory:**
  - reserved: formula at the effective thread_count;
  - segment: client.log "Registered shared memory with CUDA: addr=... size=";
  - MemAvailable: before and after (`state()`), and the minimum from a 1 s sampler during the item;
  - loader VmRSS, RssAnon and RssShmem from /proc/self/status at ready and at exit. RssShmem counts the shared segment in both loader and victim, so it is not added up.
- **Consumer CPU:**
  - the polling (main) thread's CLOCK_THREAD_CPUTIME_ID, not process rusage, because the CUDA context adds threads;
  - per-poll time with CLOCK_MONOTONIC around each call: count, polls with records, most records in one poll, a log2 histogram (median), and the sum;
  - CPU s per wall s, and the busy share = time in polls that returned records.
- **Drain throughput:** records / ms of the final drain (pt_victim D16 and G8).
- **Start-up:**
  - loader load_ms around `bpf_object__load` (`pt_loader.c:90`);
  - server INFO timestamps;
  - pt_victim client_ms(decl, D) - client_ms(empty, D);
  - llama item walls, reported only.

## 5. Validity, order, passes and time

### 5.1 Set-up for every timed item (as S8-RULES.md:10-18)

- **Clocks:** cpu5 cur and min 1728000 and GPU 1020000000, checked before every item; otherwise the pass stops.
- **apt:** daily services idle, waiting at most 40 minutes.
- **Each pass:** `timeout -k 30 10800 flock -o /tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock bash <script> <PASS>`.
  - `-o` keeps the lock's fd out of pt_loader (`W/proto/hashdesign/build/s0/S0.2-result.md:63-68`).
- **Before each pass:**
  - `ps` shows no llama-bench, pt_victim, pt_loader or example processes. `run.sh:48` does not check the first three;
  - no containers;
  - no `bpftime*` segment in /dev/shm, including root-owned leftovers from sudo test runs.
- **Order and logs:** items are shuffled per pass (seed = pass label), and the driver log records board state before and after every item.
- **Memory:** MemAvailable - segment >= 1,024 MiB before an item (the step0 e6 skip rule); otherwise the item is skipped and reported. Today 4,493-4,693 MiB is available (three reads, 11-28).

### 5.2 Validity of a run

An invalid run is excluded and reported, not re-run in the same pass.

1. client_rc 0 and server_rc 0; the outer timeout was not hit.
2. **Attach proof** (strings as in `W/runs/s8l-l6-20261128-165350-tg-ldrf/client.log`):
   - "[ptxpass] kretprobe: matched=" (exit) or "[ptxpass] kprobe_entry: matched=" (entry), with a non-zero count;
   - "loaded the patched image of the fatbin ... (probes on <kernel>" for each probed kernel.
3. Segment line size = BPFTIME_SHM_MEMORY_MB x 1,048,576.
4. Map: server.log "Map ... (nv_gpu_ringbuf_map_impl) has space for thread count <requested>", with no "Clamped GPU ringbuf thread count" and no "Unable to allocate map" (`map_handler.cpp:1590-1592,1612-1616,1256`).
5. No routing or "Device hash maps in" lines.
6. Records:
   - rec items have delivered > 0;
   - none, decl and empty items have delivered = 0 and no drop WARN;
   - no "are more than ... records apart" or "record of ... bytes" WARN.
7. llama.cpp: JSON `samples_ts` with 5 values.
8. rec.json shows the final drain completed with a returned 0.
9. Q1 counts as stated. In k1 a count failure is a finding, not an invalid run.

### 5.3 Untimed pre-checks (recorded, each with its consequence)

- **P1. PTX** (one run each of none-t and rec-t on D, with `BPFTIME_CUDA_PTX_DUMP_DIR`).
  - Expected: rec-t's patched PTX calls `_bpf_helper_ext_0025`; none-t's keeps the record stores and the never-taken call.
  - If none-t lost the record build, the zero point is rebuilt before any timed pass.
  - Optional: ptxas for sm_87 on both, to see whether helper 25 stays a call in SASS. This is not known today.
- **P2. Sizing:** a loader with no victim, 128 MiB segment, 56-B value, 16 entries, at 131,072 threads (51.0 MiB of 16-B... no: 131.0 MiB, above the segment), 125,000 threads (124.9 MiB [computed], below the segment but likely above its free space), and 16,384 threads (fits).
  - Answers Q11. It also checks that the WARN and ERROR lines reach `server.log` under `BPFTIME_LOG_OUTPUT=console` (`run.sh:19`).
- **P3. The drop channel on an exact case:** k1's rec-t-full on D16 must show "(1,501,440 in all)" = chk ret2 (table 3.4).
  - If not, dropped is taken from chk only, and llama drop counts are reported as "not available": Q1 is then unchecked on llama.cpp.
- **P4. Ready wait:** the largest map, pp:rec-gx at 892 MiB, under `run_rec1.sh`. The victim starts only after the loader's "ready", and the attach proof is present.
- **P5. Memory with llama.cpp:** one pp:rec-gx run at the 1,024 MiB segment.
  - If rc ≠ 0, or the minimum MemAvailable falls below 512 MiB [choice], rec-gx leaves the matrix and the pp segment becomes 512 MiB (by addendum).

### 5.4 Run order and passes (no day slots)

1. Build the tool, loader and scripts; then P1, P2.
2. **k1:** pt_victim counts with REC_CHK. 9 items (the rec items of 3.4 plus rec-t-over) on all sizes (rec-t-silent on D and D16): 34 runs. Includes P3.
3. **d1, d2 (part D, consumer alone):** decl map (16-B value, 16 entries), no victim, the loader running 20 s, at thread_count 16,384 / 131,072 / 524,288 / 720,896 and polls of 10 ms and 1 ms. 1,024 MiB segment, 8 items each.
4. **v1, v2, v3:** pt_victim timing, without chk. 13 items, 50 runs per pass.
5. P4, P5.
6. **l1, l2:** llama.cpp, 29 items per pass (3.5).
7. **Gate for t1, t2 (tg per thread on mmvq: none-t, rec-t).**
   - Let c = the larger of:
     - p32 rec-t's per-attempt cost over none-t (l1/l2);
     - pt_victim's drop-path slope, if it is above resolution.
   - Projected Δ per tg128 run = c x 3,137,339,392.
   - Projected item wall = 64 s + 6 x (1.88 s + Δ) [estimate; 64 s from mmvq-only items, 1.88 s = 128 / 68 t/s].
   - t1/t2 run only if the projection is ≤ 1,800 s [choice: 75% of the item timeout]. Otherwise the projection is reported as [computed], not measured.
8. Analysis; README; results under `R/rec-current-<date>/`.

### 5.5 Time bounds and estimate

**Bounds:**
- pt_victim items: outer `timeout -k 10 420`; run.sh server 400 s, victim 300 s, drain 3 s (run_hash.sh).
- Part D items: outer 120 s, DRAIN 20 s.
- llama.cpp items: outer 2,400 s; server 2,300 s, victim 2,200 s, drain 4 s (run_s8_llama.sh). An item that hits a timeout is reported as "> 2,200 s", not re-run.
- Each pass: 10,800 s.

**Estimate** [estimate, from the walls in section 2]:

| step | estimate |
|---|---|
| P1-P5 | about 7 min |
| k1 | about 6 min |
| d1 + d2 | about 8 min |
| v1-v3 | about 25 min (50 x about 10 s per pass) |
| l1 + l2 | about 76 min |
| t1/t2 (only if the gate passes) | at most about 62 min |
| total | about 2.1 h without t1/t2; at most about 3.1 h with them |

llama.cpp per pass: p32 13 items at about 41 s; pp 6 items at up to 165 s plus base; tg 3 items at about 69 s plus base; ldr 4 items at about 123 s plus base-ng. Per-thread record items may run longer than their tool-only walls; their own GPU time is bounded only by the timeout.

## 6. What is built (kept small) and hazards

**Built in `W/proto/rec/`** (bpftime and llama.cpp unchanged):
1. **`pt_rec.bpf.c`**, from pt_hash.bpf.c's skeleton and pt_common.h's kernel sets.
   - Defines: `REC_VS`, `REC_MAX`, `REC_SZ`, rate (`REC_THREAD`/`REC_WARP`/`REC_LEADER`), placement (`REC_ENTRY`), `REC_NONE`, `REC_DECL`, `REC_CHK`.
   - `REC_CHK` adds 1503 words, created as 1513, for runs and ret0-ret3.
   - No 1530-1533 map.
2. **pt_common.h:** declarations for helpers 508 and 511, and `gtid()` (3-D formula).
3. **`build_rec.sh`:** one line per variant.
4. **`pt_loader_rec.c`,** a copy of pt_loader.c with these changes:
   - (a) skip 1527 in the exit dump;
   - (b) poll `bpftime_syscall_server__poll_gpu_ringbuf_map` (dlsym RTLD_DEFAULT) from the main loop every `PT_DRAIN_US` (0 = at exit only), sleeping for whatever is left of the interval;
   - (c) a counting callback (records, bytes, per-tid counts and last val, out-of-range tids, size mismatches, order violations), with no per-record printing;
   - (d) poll statistics and thread CPU;
   - (e) load_ms, VmRSS, RssAnon and RssShmem at ready and at exit;
   - (f) on SIGINT: poll until a call returns 0 (at most 1,000 calls [choice]), timed as the final drain; then dump the other maps and write rec.json;
   - (g) no file opened before `bpf_object__load`.
5. **`run_rec1.sh`:** run.sh with two changes: wait for "ready" in server.log (at most 120 s) instead of 1 s of silence, and log the minimum MemAvailable from a 1 s sampler into meta.txt.
6. **Scripts from the S8 ones:**
   - `run_rec.sh` (pt_victim) from run_s8_victim.sh; `run_rec_llama.sh` from run_s8_llama.sh. Per-item SRV_ENV/VIC_ENV carry BPFTIME_MAP_GPU_THREAD_COUNT, BPFTIME_SHM_MEMORY_MB and PT_DRAIN_US. Validity greps as in 5.2.
   - `run_recd.sh` (part D).
   - `analyze_rec.py`, `analyze_rec_llama.py`, `analyze_recd.py`.
7. **`RULES-rec-current.md`** (this file) and `survey.md` (the four readers' reports).

**Hazards and how each is avoided:**
- **Build:**
  - `run.sh`'s default build is the old candidate: `GPU_BUILD` is set in every item.
  - The frozen builds load the passes from the worktree's build-cuda: this round uses that build itself, and nothing in the worktree is rebuilt during the round.
- **Harness:**
  - The flock fd leak changes map fds: `flock -o`, and the loader opens no file before load.
  - Ready race with large maps (`run.sh:26-31`): `run_rec1.sh` waits for "ready".
  - pt_loader would look up every 1527 key at exit: 1527 is skipped.
- **Map sizing:**
  - Silent halving or ENOMEM: the segment is explicit per cell, larger than the map; validity requires the INFO count = requested, no "Clamped", no "Unable to allocate".
  - BPFTIME_MAP_GPU_THREAD_COUNT applies to every GPU map: the tools declare no 1502/1512/1532. The value is passed to both server and victim as in run_hash.sh; only the server's is used for 1527.
  - Segments ≥ 2,048 MiB fail registration: every segment this round is ≤ 1,024 MiB.
  - No swap: the MemAvailable skip rule, the minimum sampler, and P5.
  - value_size not a multiple of 8 would misalign later rings' u64 atomics [inferred]; max_entries 0 would turn every call into a drop [inferred]. Neither is used.
- **Counts:**
  - Drops are visible only in a log line: final drain before reading; P3 validates it on an exact case.
  - Side counts dominate timing (S8 addendum 1): chk only in k1.
- **Tool construction:**
  - The zero point can lose its record build: checked in P1.
  - In 2-D and (1,256,1) blocks, a 1-D tid is wrong: tid uses the 3-D formula, and the warp leader uses `%laneid`.
  - A non-1527 map makes every thread printf: the tool passes only its 1527 map (P1).
- **Measurement:**
  - The consumer competes with llama.cpp's 6 threads on 6 cores: the decl item in every cell measures the drain loop alone.
  - Start-up landing inside timed runs: always `-r 5` with warm-up.

## 7. Known limits

- One board (Orin, sm_87), one build, no x86. The 11-10 micro on older bases is not re-run.
- Busy collisions are isolated only in the ldr cell. Elsewhere return 2 merges full and busy and is not attributed, and oversize shares the same counter.
- pt_victim slopes are probably resolution bounds (about 8.6 ns for D16 against D, about 127 ns for G8 against G [estimate]). llama.cpp carries the costs: p32 rec-store for per record; pp, tg and p32 for per attempt.
- Mixed-regime cells give per-attempt costs that mix the write and drop paths.
- Silent losses on llama.cpp are computed by difference; there is no device count without chk.
- Entry coverage is checked only on rms_norm. Per thread on every kernel, and RoPE-K never-full, are computed rows only.
- Not measured:
  - record latency (GPU stamp to callback): the relation between globaltimer and any CPU clock is undocumented;
  - several processes or several pollers on one 1527 map;
  - CUDA-graph replays sharing ring indices beyond the ldr cell;
  - pinned consumers.
- Whether the drain's CPU loads of registered memory are coherent and cached on the Orin was not read in code. It is observed only through the content checks.
- Whether helper 25 is inlined at the SASS level is known only if P1's optional step runs.
- The 1% and 50% thresholds and the 1,800 s gate are choices, not derived from any figure.