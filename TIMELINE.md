# bpftime on the Jetson Orin: timeline

What was done to and measured on bpftime, a userspace eBPF runtime, on a Jetson Orin Nano 8 GB
(aarch64), with an x86 NUC as the second platform. The question from the start: how does bpftime
do against kernel eBPF ("bpf" below) on ARM64, where is it slower, and can it be made not to lose.
Each entry says what was done, the numbers that mattered and where the details are. Newest last.

Links: `results/…` is the [`benchmark-results/jetson`](https://github.com/plsy1/bpftime-benchmark/tree/benchmark-results/jetson)
branch; `tag/…` is the tag
[`jetson-results-before-cleanup-20261110`](https://github.com/plsy1/bpftime-benchmark/tree/jetson-results-before-cleanup-20261110),
which keeps the results from before 2026-10-19; `reports/…` is `results/reports/`, the analysis
documents up to 2026-10-30. Commits are on the dev branch
(`dev/uprobe-official-4708f4092d1e`; before 2026-11-10 `archive/uprobe-official-177a1dc465ff`).

## 2026-06-26 – 07-11: test infrastructure

- Runners and GitHub Actions workflows for ARM64 and x64 (uprobe, syscall, ssl-nginx with
  sslsniff, syscount-nginx, MPK), comparing official v0.2.0 and master.
- The Jetson's stock kernel had no BTF: a no-BTF image and build (`archive/official-no-btf`).
- The workflows and that branch were deleted on 2026-11-10; all measuring is done on the boards.

## 07-12 – 07-27: ssl-nginx end to end

- bpftime was 3.8–12.6% behind bpf on the Jetson, with large variance; on x64 it led.
- Three causes, peeled off one by one: software perf records not 8-byte aligned (hidden event loss,
  bimodal results); about 72% from `bpf_perf_event_output` pinning the CPU for every event (four
  extra system calls that protected nothing); `bpf_probe_read_user` reinstalling a SIGSEGV
  handler on every call.
- After the fixes bpftime was 7.6% (16 B) / 9.8% (256 KB) ahead of bpf, variance from 8.7–16.6%
  down to 1–3%.
- [reports/ssl-nginx/bpftime-arm-performance-root-cause-20260727.md](https://github.com/plsy1/bpftime-benchmark/blob/benchmark-results/jetson/reports/ssl-nginx/bpftime-arm-performance-root-cause-20260727.md)

## 07-30 – 08-16: where uprobe map operations spend their time

- Fixed the benchmark's semantics (hash delete mostly deleted missing keys).
- ARM64 and x64 side by side; the bpftime − bpf gap taken apart layer by layer (L0–L3), then
  production-path A/B in one binary, down to the source lines: generic dispatch, `std::function`,
  Boost shared-memory containers, value copies, node teardown.
- [reports/uprobe/bpftime-uprobe-comprehensive-investigation-report-20260813.md](https://github.com/plsy1/bpftime-benchmark/blob/benchmark-results/jetson/reports/uprobe/bpftime-uprobe-comprehensive-investigation-report-20260813.md);
  data under `tag/uprobe/*-202608*`.

## 10-11 – 10-19: C++ map paths

- Per-CPU array and hash paths without `std::function`, fewer copies, integer hashing for 4-byte
  keys, node and value reuse; map-type-specific helpers chosen at load time; hash lookup
  hashing, probing and key compare.
- 8 of the official benchmark's 10 map operations faster than bpf; only the two array lookups left.
- The daily automation starts (10-14): it follows official bpftime, replays our patch list onto
  every new official commit, builds, tests and runs the official uprobe benchmark
  (`automation/jetson-daily`).
- [reports/archive/bpftime-uprobe-optimization-progress-20261011.md](https://github.com/plsy1/bpftime-benchmark/blob/benchmark-results/jetson/reports/archive/bpftime-uprobe-optimization-progress-20261011.md);
  data under `tag/uprobe/*-202610{11..18}*`.

## 10-19 – 10-21: array lookups inlined by the JIT

- Like the kernel's `map_gen_lookup`: array lookups become direct loads in LLVM IR (llvmbpf had
  the code, never enabled). Per-CPU arrays too, on by default, mixed with hash maps, other
  helpers and global data.
- A consuming benchmark of our own (the official one never uses the lookup's result).
- Array lookup 2.5–4.4× bpf → 0.53–0.83×. A survey of libbpf-tools: 93% of lookups are hash
  lookups, so hash maps came next.
- `results/uprobe/array-jit-*-20261019..21`

## 10-21 – 10-23: hash maps (first pass)

- Fixes for programs mixing JIT-specialized and other maps; buckets doubled, tombstones reclaimed,
  bounded probing; a typed delete helper.
- Hash lookup 0.77–1.01× bpf in every shape measured (misses, after churn), update/delete
  0.26–0.34×.
- `results/uprobe/hash-*-20261022`, `hash-typed-delete-20261023`

## 10-23 – 10-24: back to ssl-nginx

- The map work did not show end to end (+0.2%): sslsniff does a few map operations per event.
- Two correctness fixes: inherited JIT programs did not run in fork children (nginx workers lost
  every event, `a90fa447`); perf buffers silently dropped about half the events at 256 KB
  (`db3d475f`, official too). After them all 7 payload sizes beat bpf (+3.4% to +7.6%).
- Path ablation: half of the remaining loss was `bpf_get_current_uid_gid`'s two system calls per
  call (cached, `7ed339ad`), then `getpid`/`gettid` in perf output (cached, `bca2ebce`): 16 B now
  17.4% ahead of bpf.
- `results/uprobe/ssl-nginx-*-202610{23,24}`, `perf-*`, `uid-gid-cache-20261024`

## 10-24 – 10-26: a BTF kernel

- Built L4T R39.2.1's kernel with BTF, syscall tracepoints and kprobes
  (`6.8.12-1021-tegra-btf`); a kernel panic on the stock kernel that night, memtest clean; booted
  and made default on 10-26. bpf baselines remeasured: unchanged within ±3%.
- `results/kernel/`, `results/uprobe/btf-kernel-20261026`

## 10-25 – 10-26: real tools

- Seven real uprobe tools (libbpf-tools funclatency, gethostlatency, memleak, bashreadline;
  bpftime's examples) against bpf, official and dev: memleak and funclatency did not work on
  official either. 18 fixes across the uprobe hooks, syscall server, runtime, maps, helpers and
  the llvmbpf JIT.
- All seven count exactly what bpf counts; gethostlatency 1.45×, memleak 1.28×, funclatency
  3.1–3.6× bpf's throughput. With the BTF kernel the audit grew to 18 tools (sslsniff, USDT in a
  JVM, bpftrace), all exact.
- [reports/realprog/bpftime-realprog-compatibility-20261026.md](https://github.com/plsy1/bpftime-benchmark/blob/benchmark-results/jetson/reports/realprog/bpftime-realprog-compatibility-20261026.md),
  `results/uprobe/realprog-*`

## From 10-26: the x86 NUC

- A second session on an x86 NUC (i5-1240P, Debian 13) builds and measures the same dev commits:
  all 10 map operations faster than bpf there too (0.25–0.81×), ssl-nginx +48% (16 B); it reports
  what breaks on x86 (the x86 hook's registers, an LTO link error, a hash map miss rate).
- [`benchmark-results/x86-nuc`](https://github.com/plsy1/bpftime-benchmark/tree/benchmark-results/x86-nuc)
  (its `reports/` holds the former `summry/x86-nuc`).

## 10-27 – 10-28: map dimensions

- Usage counters in bpftime (`09421773`, off by default) over 16 real tools: insert at entry,
  lookup and delete at exit, 4–8 byte keys, all single-threaded. Then controlled tests along those
  shapes at 1/2/4/6 threads.
- Single thread: equal to or faster than bpf. Multi-thread is the weak spot: 6 threads, 15.5 µs per
  call against 6.7 (one spin lock for the whole hash map, lookups included; Gum's per-function
  usage counter). Per-CPU hash crashed the traced process on concurrent inserts (official too):
  fixed.
- `results/uprobe/map-*-20261028`, `uprobe/dimension-walkthrough-zh.md`

## 10-28 – 11-02: system call tracing on aarch64

- The aarch64 side of bpftime's system call rewriting had been a TODO upstream since 2024
  (`bpftime start -s` could not load). Each `svc` now branches to its own gate in a nearby
  trampoline, all registers kept (`7a7d29b8`). This unblocked the official syscall,
  syscount-nginx and fuse benchmarks and syscall tracepoint tools on ARM64.
- Dispatch without heap allocations (`2e850c45`): +282 → +146 ns per write over no tracing with
  one empty program (bpf +86 ns).
- Coverage: libraries loaded later, the vDSO's fallback paths, only real code sections, an opt-in
  seccomp lazy mode for code never seen. Real runtimes: every dynamically linked Go program
  crashed with the agent loaded (the hook used 18 KB of goroutine stack); the hook now runs on a
  stack of its own (`7d9690c3`); Go, Node and Java run traced.
- `results/syscall/`

## 10-30 – 11-04: maps under threads

- Hash lookups take no lock (per-bucket generation), writers lock stripes (`9c3e0345`,
  `cb3f29d2`, `f4fdcbcd`); per-CPU hash without the map lock (`a73f6753`).
- A survey of the table under realistic keys (clustering, tombstones), then a redesign as the
  kernel's preallocated htab: u32 chains, per-CPU free lists, a seeded hash, updates through a
  spare element so lookups never miss a present key (the kernel itself misses up to 0.63% on x86).
- Stack trace map without the lock: memleak 1.99/1.80/1.22× bpf at 1/2/4 threads; at 6 threads
  still 0.79×, bound by Gum's per-function usage counter.
- `results/uprobe/hash-*-2026{1030,1102,1103}`, `dev-*`, `stackmap-lockfree-20261104`,
  `vs-pre-mt-20261104`

## 10-31 – 11-05: independent reviews

- Five rounds of reviews of the dev branch by agents given only the code and the requirements,
  each finding checked and, where possible, reproduced: fork handlers that never ran under
  `dlmopen`, misaligned hash values (SIGBUS on atomics), use-after-free in the per-CPU hash, the
  hook's unwind information, races in the Frida detach and the hook's stack, and more. Each fix
  came with a test that fails without it.
- `results/reviews-20261031`, `results/reviews-20261105`

## 11-04 – 11-05: real tools again, and what they found

- ssl-nginx with the new maps: 16 B +18.5%, 256 KiB +9.9% against bpf.
- Found and fixed: a detach crashing threads inside a probed function; memleak deadlocking on
  threads; opensnoop delivering half its events (ring buffer without wakeups); ringbuf helpers
  losing their map; libbpf's dead code for read-only options disabling whole programs; logging and
  libbpf poison calls at exit. The harness now also covers opensnoop, javagc through
  `bpftime attach` and get_stack_id.
- `results/uprobe/realtools-20261104` and the 11-04/11-05 directories

## 11-06 – 11-08: the dimensions left, and an improvement round

- Event output by burst, size and consumer speed; then start-up, many probes, probe reads, long
  runs. Findings: every traced process started 22–27 ms late; 0.42 ms per probe per start;
  consumers either woke for every sample (costly for the traced process) or 0.5 ms late.
- The improvement round (16 commits): consumers nap after records and producers wake them only
  past the watermark (ssl-nginx 12,673 req/s against bpf's 12,150; gethostlatency p50 90 µs),
  checked probe reads without scratch copies, module lookups once per process, and more.
- `results/uprobe/output-dims-20261106`, `more-dims-20261106`, `improve-20261106`,
  `remeasure-20261108`

## 11-08 – 11-09: start-up (AOT cache)

- 93% of a traced process's start under memleak was compiling its 22 programs. The syscall server
  now compiles each program once and agents link the object, with per-process symbols for the
  addresses of maps and global data.
- A process starting under memleak 308 → 38 ms (bpf 0.7), with one program 22.5 → 13.6 ms;
  16 processes starting at once, the last 220 → 80 ms. Generated code as fast as the JIT's.
- The intermittent Frida detach test crash: Gum writing a function's first redirect while other
  threads run it (not a detach); the tests hook first.
- `results/uprobe/startup-20261108`, `frida-detach-crash-20261108`

## 11-09 – 11-10: CUDA attach on the Orin's GPU

- bpftime's CUDA attach run on the Orin (CUDA 13.2, sm_87) for the first time: of 18 example
  cases 3 worked; 17 problems found (default nvcc 13 builds and static cudart never instrumented,
  two probes on one kernel breaking the application's results, host calls of all GPU threads
  sharing one thread's arguments, a GPU ring buffer losing events, 1.06 ms per host call,
  1.6 s start-up, every loader crashing at exit, …).
- Fixed: patched images loaded where cudart loads its fatbins, so every launch kind runs the probes;
  host-call and ring buffer protocol (about 10 µs per call; a probe making map calls 21.3 →
  0.35 ms per launch); one GPU stack frame (16 KB → 592 B per thread); start-up 1.7 s → 0.35 s;
  the application's environment and locale left alone; an agent without a usable GPU keeps its CPU
  probes. 19 of 19 example cases pass.
- `results/gpu/feasibility-20261109`, `examples-20261109`, `fixes-20261109`

## 11-10: a new base, and a clean-up

- Development moved to official 4708f409 (`dev/uprobe-official-4708f4092d1e`): the daily list,
  now 236 commits, replays there; the one commit that conflicted with upstream (#709) is kept in
  adapted form.
- Results from before 10-19 moved to the tag; `summry/*` merged into the results branches'
  `reports/`; CI and stale branches deleted. `results/uprobe/base-4708f409-20261110`

## 11-10: the upstream GPU benchmark, official against dev

- Upstream's `benchmark/gpu` run on the Orin with official 4708f409 and dev c115b33d, 3 rounds
  each, next to upstream's RTX 5090 and P40 tables. Official only instruments a victim built with
  the legacy launch call and probes on the host-memory map types; as shipped, every micro case
  fails to load on the Orin and the CUDA Counter runs uninstrumented.
- Host-call cases: official 33.7 ms per launch (the same on the 5090 and the P40), dev 0.32–0.37
  ms; CUDA Counter 337 → 3.5 ms. Device-only probes in the same band on both builds (1.1–1.5× of
  baseline); dev slower on GPU ring buffer small/medium (+12–19%), not explained yet.
- `results/gpu/compare-20261110`

## 11-10: which dev change causes each GPU difference

- Every official-vs-dev difference traced to a dev commit (`attribution.md`), then the open ones
  measured: each candidate change undone on dev, 10 rounds interleaved with official and dev.
- Host calls 100× faster: the watcher's 1 ms sleep removed. Ring buffer small cases slower: dev's
  drop path on a full ring (undone, dev goes below official). Light probes and small map cases
  1–15% faster: patched images loaded at load time instead of redirecting each launch (forcing
  the old path makes dev slower than official everywhere). The 3-round entry+exit and memtrace
  gaps were noise. Open: dev's fallback launch path 5–9 µs per launch slower than official's.
- GPU array update at 1M threads (dev 10% faster) is not a speed-up: 1M threads read and write
  one uncached host value, and how fast that drains depends on when warps arrive. Dev's device-code
  changes together set that timing (undoing all three closes 55% of the gap); with the adds
  removed on the same grid dev is 13% slower instead. Segment size, the value's position, CUDA
  registration and the launch path ruled out; about 90 µs left unattributed.
- `results/gpu/compare-20261110/attribution.md`, `results/gpu/ablate-20261110`,
  `results/gpu/xlarge-20261110`

## 11-11: GPU host calls, layer 1

- Calls that need no host removed: ordinary ARRAY maps read and written on the GPU (dev
  1b3d9c99) and `bpf_get_current_pid_tgid` as a per-module constant (aa6eb973): CPU Array map
  update 320 → 51 µs, lookup 371 → 49 µs, CUDA Counter 3,487 → 2,929 µs.
- The watcher's wake-up measured first: a host call after a pause waited for the watcher's sleep,
  60–950 µs. Dev 46f5a7cb made it wait with WFE while a probed kernel may run: 13.5–16.6 µs at any
  gap, at the price of a core held while such kernels run.
- `results/gpu/hostcall-l1-20261111`, `results/gpu/hostwake-20261111`,
  `results/gpu/wfe-20261111`, `results/gpu/hostwake-fix-20261111`; `RESEARCH_DIRECTIONS.md`

## 11-11 – 11-12: how the host-call watcher waits

- WFE measured under full CPU load: the load lost 13% of its throughput and 11% of host calls
  took over 1 ms. Plain short sleeps did better under full load and worse with a core free (WFE
  14 µs). Policies from other systems (KVM's
  halt-poll window, NAPI's deferred interrupts, load-gated spinning) tried as sets A (park on the
  launch note), C (an adaptive poll window plus short deferral sleeps) and B (WFE only with a core
  free), 504 runs; controls (168) showed the single-call gain is the dropped 200 µs busy poll and
  the window is what keeps bursts cheap.
- Two corrections: a window up to 300 µs polled a whole core at request gaps of 55–115 µs (a
  50 µs limit: 0.07 core), and closing the window on one long gap made 32-call bursts under load
  dearer (22.1 against 15.7 µs per call). The rule kept (AC3, 448 runs): the window doubles from 10
  to 50 µs and closes only on two long gaps in a row.
- AC3 in dev (52126f33, WFE now opt-in): against 46f5a7cb 0.02–0.13 instead of 1.0 core while
  probed kernels run with a core free, the load under full load 0.988 instead of 0.863 of its
  speed, graph launches answered in 70 instead of 534 µs; a sparse call takes 69 instead of 14 µs
  with a core free, and a duty-cycled load still sends 30% of calls over 1 ms (WFE 0.1–0.3%).
- `results/gpu/wfe-load-20261111`, `results/gpu/watcher-sleep-20261111`,
  `results/gpu/watcher-policy-20261112` (with `controls/`, `v2/`, `v3/`, `dev/`)

## 11-12: the watcher policies without jetson_clocks

- Eight cells, seven sets, both clock regimes in every round (448 runs): `jetson_clocks` against the
  boot scripts' frequency scaling with CPU idle states on. With a core free, where scaling and idle
  states act, the sleeping sets run at the 730 MHz floor and AC3 stays below the KVM-style window
  rules at 2 calls per launch in every round (5.0–9.1 µs per call with, 7.4–24.6 without); WFE's
  waiting thread keeps its CPU cluster near 1,700 MHz. Under full load the CPU neither scales nor
  idles in either regime, and the burst and load comparisons hold there too.
- Power: WFE 1–90 mW below the sleeping sets under `jetson_clocks`, no difference resolved without
  (tegrastats steps 40 mW). The EMC rate during the runs was not recorded. Reviewed twice
  (refuters per finding), corrections worked in.
- `results/gpu/watcher-policy-20261112/dvfs`

## 11-13 – 11-14: direction 2's design; the two directions on a real application

- **Call-site survey.** It classed none of the 59 host-call sites in bpftime's GPU examples as
  needing a synchronous answer. This is a static classification of examples only
  (`results/gpu/callsite-survey-20261113`).
- **Direction 2's design.** The design chooses, per call site, to eliminate, aggregate, defer or
  synchronize (`results/gpu/dir2-design-20261113`). It is a design only.
  - Reviewed three times: the core held twice, and the last revision of the lifecycle rules is
    unreviewed.
- **The advisor's question.** He asked to measure the two directions on real applications before
  deciding how far to go. A survey of mainstream scenarios found no published work, among the
  sources read, that measures this. On the Orin, in practice only applications' own PTX kernels can
  be probed (`results/gpu/real-scenarios-20261113`).
- **llama.cpp on the Orin** (TinyLlama Q4_K_M, CUDA graphs off; `results/gpu/llama-census-20261113`):
  - Every kernel is the application's own, with sm_87 PTX. Probes on four of them counted every
    thread exactly.
  - Launches span 256 to 4.19M threads.
  - The default per-thread capacity lost 99.6% of the counts.
  - One host call per thread on a kernel with 1.5% of the GPU time made a prefill 307 times slower
    (10.8 µs per call, as projected).
  - Agent start-up added 14.4-14.8 s.
- **Conclusion.** Per-thread host calls and per-thread storage keep CPU-style eBPF tools from being
  usable on this application (partly measured, partly projected), so both directions are needed. We
  judge direction 1 the harder one: it has to give up per-thread semantics, simplicity or
  completeness. Tiers and a per-CPU-like map model are in `RESEARCH_DIRECTIONS.md`.

## 11-14 – 11-15: one direction, a GPU map model; step 0 on the board

- **Direction 2's research scheme dropped (11-14, evening).** Read from the code, the trampoline has
  only six host-call sites, and no CPU eBPF tool runs on the GPU unchanged (attach points, missing
  helpers; an unregistered helper makes `generate_ptx` end the application). "Keep CPU-style
  programs, make fewer host calls" has no target. Layer 1 stays in dev. This replaces the
  "both directions are needed" conclusion above.
- **Direction 1 widened into a GPU map model:** how device-side map storage is allocated, what
  happens when it is full, how the CPU reads it. The goal set on 11-15: little memory, and every
  thread keeps its own copy. Per-thread semantics stay; storage follows the threads resident on the
  hardware (12,288 on the Orin), not the grid (up to 4.19M in llama.cpp).
- **Design space** (`results/gpu/dir1-design-space-20261115`, paper designs only): four approaches
  (a library over existing maps, per-launch storage, a shared chunk pool, storage by hardware
  position), and the facts that rule out host-side per-launch allocation, per-thread rings and
  keeping every record.
- **Step 0: nine on-board checks, run twice with identical verdicts**
  (`results/gpu/step0-checks-20261115`):
  - `%warpid` is an SM-wide hardware slot: (SM, slot) is unique among resident warps, also across
    two kernels, and did not change across 198 rounds of time-slicing; `%gridid` repeats across
    CUDA graph replays. Both are measured, not documented guarantees.
  - The system fence dominates: a record per warp costs 10 ns with `membar.sys`, 1.6 ns without.
    An unfenced 8-B store per thread execution in device memory projects 3-6% of a pp512, against
    35-41% for today's per-thread map operation; atomics in registered memory serialize at about
    80 ns, against about 1 ns in device memory.
  - One leader fence per warp showed no violation in 10^9 rounds while the no-fence control failed,
    but the result is not separable from the fence's duration.
  - Device memory can reach the CPU (two-step copy, flags first; under 1% at 1 MiB per ms in
    llama.cpp). CAS in eBPF is unusable (the JIT drops the cmpxchg result). One `bpf()` reader
    drains about 7M records/s. Segments register up to 2,047 MiB. llama.cpp's exit probes see whole
    warps; the launch hooks see every geometry before graph replays.

## 11-15 – 11-16: step 0's follow-up, held to documented guarantees

Step 0 measured how the Orin behaves; several of its conclusions are behaviour of that one GPU. The
rule for this round: correctness may rest only on documented guarantees, measured behaviour only on
performance (`results/gpu/step0b-checks-20261116`, two passes, the same correctness verdicts).

- **The documents** (verbatim audit of PTX ISA, the CUDA programming guide and the driver API):
  `%warpid` is promised unique only within a CTA, and `%smid`/`%warpid` "may change during
  execution"; a copy that runs while its writer runs is not ordered by any text; publication to a
  reader in another process rests on an undocumented alias assumption (the CPU's mapping and the
  GPU's device pointer differ), which today's bpftime loader shares.
- **What works within them:** state carried from the entry probe to the exit probe in the thread's
  own local memory (0 mismatches, time-slicing included; accepted on a real llama.cpp module;
  0.104 ns per thread execution with both probes); slots claimed per lane with atomics (correct,
  +0.12 ns over a `%warpid` slot). Warp claims with an `__activemask()` mask are wrong.
- **Costs:** today's per-thread map operation is 63% system fence; without the fence 0.135 ns, the
  memory access alone 0.056 ns. Batching 384-1,536 warps behind one system fence brings a record
  from 10.6 to 3.3-3.8 ns, still about 10% of a prefill [projection]. The pieces were not measured
  together.
- The copier's global-capture problem has a documented remedy that held (the copier switches its
  own thread to relaxed capture mode).

## 11-16 – 11-17: the minimal prototype of the GPU map model

The design that rests on documented guarantees, built (`results/gpu/map-model-proto-20261116`;
bpftime branch `proto/map-model`, local, as patches there): a thread's state in its own local
memory, mergeable results added into device memory, delivery ordered by the application's
synchronizations.

- **New maps:** a thread-local array (a `.local` area in every probed kernel, its address passed
  to the probes), a sum array in device memory spread over (SM, lane) shards (any shard gives the
  same sum, so the hardware ids only decide speed), a per-thread array in device memory. A delivery
  thread reads them with a snapshot kernel after counting the application's synchronize calls.
- **Correct:** every probed thread's exit counted on llama.cpp (four kernels, every measured
  item), 0 mismatches for an entry-to-exit carry on a victim with predicated exits and graphs,
  3,000 global-mode captures left valid.
- **Cost of a per-thread latency histogram:** pp512 4.1-4.3%, tg128 33.2-33.3%; the same tool on
  today's maps 98.7% on pp512. tg128's cost is per-thread memory work on mul_mat_vec_q (3.14 x
  10^9 threads doing about 0.4 ns each): empty probes 3.6 points, the carry 18, the merge 10. One
  word per histogram bucket instead of shards would cost about 1.0 ns per thread.
- **Delivery:** complete for the kernels the application's synchronizations waited for; covering
  the last one by construction needs the delivery inside the synchronize call (+0.7 to +4.7
  points); a grid-sized per-thread array costs three 32 MB copies and, delivered at every
  synchronization, 36-87%.
- Two reviews (the code; the results against their data) found 26 code findings and a counting
  bug in the synchronization hooks (the agent's own calls counted); all fixed or stated as limits,
  and the correctness checks run again on the final build.

## 11-17: where the per-thread probe cost goes; the end shapes on the real kernel

Why the latency tool costs 0.28 ns per thread on mul_mat_vec_q, and how far a design held to
documented guarantees can bring it down (`results/gpu/probe-cost-20261117`; a debug-only PTX
override on `proto/map-model`, local).

- **Where it goes** (tg128, mul_mat_vec_q probed alone, four passes): empty probe calls 0.02 ns,
  the two timer helper calls 0.035 (the `%globaltimer` read itself costs nothing measurable), the
  carry 0.07, the log2 chain 0.035, the sum-map lookup through the generic helper with the add
  0.135. Instructions and calls cost on this kernel too; the prototype's "memory work, not calls"
  was wrong, and its merge-cost "carry only" column had lost the exit's timer to ptxas.
- **Design:** documentation and code-path checks, three independent designs, a refutation pass,
  one ladder: timer inline, the probe switch read once per kernel, the sum-map address computed
  inline, the start carried by value, `clz` for the bucket. Warp-level combining stays out (the
  documents do not say lanes agree on `activemask`, and it saved little).
- **End shapes measured** by compiling hand-edited PTX on the real kernel (counts exact in every
  variant): from 0.28 to about 0.11-0.12 ns per thread with calls kept (46 to about 57 t/s), 0.083
  spliced into the kernel; the target for 5% is 0.029. This tool shape cannot reach 5% on this
  kernel, spliced or not. Register count moves the result as much as the instructions do; capping
  registers alone made mul_mat_vec_q itself 3% faster.
- **How much of that is still the map** (the tool unchanged, so its log2 stays; rules fixed before
  the runs and reviewed; variants at equal register counts): the best calls-kept shape costs
  0.134 ns per thread (55.1 t/s, -18%). Of that, carrying the start in a `.local` word costs
  nothing measurable, the add into the sum map 0.065-0.071, and the rest (switch, calls, the
  tool's own timer reads and log2) 0.064-0.068. The map's part falls from about 0.196 in the
  generated code to about 0.068; the add into the sum map is what is left to design.

## 11-18: the sum map's add path

How short the add into the sum map can be on documented guarantees (`results/gpu/probe-cost-20261117`,
section 7; hand-written shapes through the same debug override, the tool unchanged, rules fixed
before the runs, three passes, counts exact in every variant).

- **Design:** the add becomes a `red` on the global address (device memory from `cuMemAlloc` is
  global memory; PTX allows `red` there), with one test (the agent writes `max_entries` 0 when there
  is no device copy) and 32-bit offsets. The routing pass already rewrites constant-fd lookups of
  the thread-local map, and it would do the same for the sum map. The delivery's load moves to the
  same global form, a cautious choice (it is morally strong with the adds either way).
- **Measured:** the add path falls from 0.061-0.069 to 0.010-0.015 ns per thread, and the shape from
  55.2-55.6 to 59.6 t/s (-18% -> -12% on tg128). In three steps: the atomic's form 0.035-0.042,
  the extra tests 0.005-0.009, the arithmetic 0.006-0.008. How much is instruction count and how
  much is waiting is not pinned down (the cost per instruction varies, 0.7-1.1 ps): the generic
  atomic sets a predicate the path then depends on (so, inferred, the thread waits for its
  reply), and `red` sets nothing. A guard for pointers of unknown origin would cost 0.017-0.018
  more.
- **What is left:** about 13 instructions (shard address, the `red`). The map's part of the shape is
  now about 0.014 ns, against about 0.066 for everything outside the map; with the add at zero
  the shape would still run at about 60.5-60.9 t/s (-10%).

## 11-18: the map side built

The map side of the design built into the prototype (`proto/map-model`, six commits on
c27412f4; results `gpu/map-lowering-20261118`); the tool and the framework's parts (probe
calls, the switch, the timer helpers, the log2) are left as they are (user: tool side).

- **Sum map:** constant-fd lookups become the shard address inline, and their 64-bit adds go
  to the global state space (`red`), as section 7 designed. The delivery reads the same way.
  Register definitions are counted fail-closed (an independent review found the first count
  failing open).
- **Lookup keys:** a lookup takes the key the program just stored instead of reading it back
  from the stack (thread-local and sum map). Of the thread-local map's hand-written forms only
  this one saved (0.028-0.030 ns); local and 64-bit accesses did not show and are not built.
- **Measured** (counts exact everywhere, the same before and after): tg128 with
  mul_mat_vec_q probed 46.1 -> 54.5 t/s, 0.283-0.286 -> 0.147-0.149 ns per thread
  (32% -> 20%); the latency tool on four kernels 33% -> 21% on tg128, 3.7-3.9% -> 2.1-2.7%
  on pp512.
- **What is left, split** on hand-edited forms of the built code: the map 0.035 ns per thread,
  everything else (calls, switch, timer helpers, log2) 0.110-0.114; with the map's work gone
  the shape would run at 57.2 t/s (-16%). Carrying the start by value instead of through the
  thread-local area saves 0.015-0.021 (a candidate, not built).

## 11-26: the prototype on the current dev; upstream not followed for now

Official bpftime now moves about 20 commits a day (60+ a week since 11-09), most of them on the
locks of the map handler, shared memory, ringbuf and agent start-up, where the dev stack changes
the most; a trial merge of the 44 commits after 70f7bc1f into dev conflicted in 30 files. Dev
stays on official 70f7bc1f (`dev/uprobe-official-70f7bc1f3363`) until we choose to follow again
(user); a manual daily run against 35015537 was stopped before its migration, nothing kept.

- **Prototype moved** onto that dev (`proto/map-model-70f7bc1f`; results
  `gpu/map-model-move-70f7bc1f-20261126`): one conflict (upstream's early return for modules
  without a trampoline, where the routing pass is called), resolved to the same behavior.
- **Same code, same numbers:** the generated PTX is identical but for `callseq` comment numbers,
  which ptxas ignores; unit tests and seven pt_victim tools exact; tg128 with mul_mat_vec_q probed
  54.5 t/s on both bases, 0.148 ns per thread, difference 0.0000-0.0001 ns.
- **Found on dev itself:** the CUDA test `[ptx-failure]` fails on the new dev without the
  prototype too: since upstream skips modules without probes, its broken module is never
  compiled. The test needs a module with a probe.

## 11-26: the start by value

The thread-local area passed by value, the candidate left on 11-18 (`proto/map-model-70f7bc1f`,
1d95c160, review fixes c4235347 and 7d02d677; results `gpu/map-model-byvalue-20261126`).

- **What:** where a kernel's probes reach the thread-local area only as `lat` does (constant-key
  lookups, 32-bit loads and stores, one 8-byte word), the kernel keeps it in a `.local` slot and
  passes it to its probes as a parameter; a probe that writes it returns it. Inside, the area is
  two registers. Anything else keeps the address form for that kernel, with the reason logged.
- **Measured:** the text the pass emits was timed first as a hand-written form (0.021-0.024 ns per
  thread saved), then built (byte-identical): tg128 with mul_mat_vec_q probed 54.25 -> 56.1 t/s
  (20% -> 17.2-17.5%), four kernels 20.5% -> 18.1-18.2%, pp512 unchanged, counts exact.
- **Checked:** a one-value tool compares every bit at the exit (0 mismatches over 3.9M thread
  executions; with the halves swapped it reports every exit). An independent review found 14
  issues, 13 confirmed: one reachable from ordinary output (a 16-byte area with a writing probe
  would get two return values, which ptxas refuses; now one word only), the rest hypothetical
  inputs and two older fd and register-count bugs; all fixed, and one more line form of the same
  kind found while checking the fixes.

## 11-26: hash maps from GPU probes, the current state

The map model has only array-shaped maps; before designing hash maps, what a GPU probe gets today
was measured (results `gpu/hash-current-20261126`; a read-only survey first, rules before the runs).

- **What it is:** on the Orin every lookup, update and delete of a hash map from a GPU probe is a
  host call through one request slot and one CPU watcher thread; the GPU hash map type (1501) is
  created as an ordinary hash map here (its device implementation is x86-only).
- **Cost:** 10-13 us per operation back to back (any operation: it is the round trip), about
  18-21 us when calls are sparse, with or without CUDA graphs. On llama.cpp: rms_norm with one
  lookup per thread makes a 32-token prefill 341-351 times slower (the 11-13 census measured 307
  times, 10.8 us per call); one call per block on rms_norm costs 44%; one call per launch on the
  four kernels adds about 10 points on tg128 over the same probe without the hash call.
- **Correctness:** keys inserted beforehand or one writer per key count exactly; the examples'
  first-touch counter idiom loses every increment whose lookup missed before the first insert was
  served (thousands per key at one call per thread), and lookup-then-update (cuda-counter's sum)
  loses about half.

## 11-26: a device hash map, stage one designed and checked

A first stage of hash maps in the map model (results `gpu/hash-design-20261126` for the design,
`gpu/hash-round1-20261126` for the checks; nothing built in bpftime yet).

- **Design:** a device key directory (open addressing, slots claimed for good by a 64-bit CAS in
  the trampoline, a bound on reservations, E2BIG when full) and, for add-only u64 values, the sum
  map's (SM, lane) sharded rows. Lookups never wait; an insert that loses to the same key waits a
  bounded time, then returns EEXIST. Other value layouts (stores, deletes) designed, not decided.
- **Round one, rules before the runs:** the llvmbpf output of the hash examples shows their
  counter maps fit stage one (64-bit adds without fetch, NOEXIST inserts). Hand-written forms of
  the hit path on mul_mat_vec_q (tg128): 56.15 t/s with today's sum array, 53.65 with a directory
  hit, i.e. +0.034 ns per thread (a 1,024-slot directory); a called walk costs 0.016 more and a
  row fixed at patch time saves nothing, so the path goes inline. Registers unchanged (56).
- **Protocol stress (standalone CUDA, 10^6 threads x 10 launches):** claim, reservation bound
  and wait held over 3,900 trials; the wait is what prevents NULL after EEXIST. Open: the map
  reports E2BIG when half full, because threads reserve before their CAS (the order has to
  change), and the release publish could not be observed by the test.

## 11-27: the device hash map, round two

The user took the four open decisions as proposed:
- hash tools declare the device hash type;
- first-touch inserts keep bpf's semantics, with losses counted;
- loss counts go in a companion status array;
- R = min(max_entries, 512).

Round two then checked the changed insert path (results `gpu/hash-round2-20261127`; rules before
the runs).

- **Claim, then reserve:** only the thread that wins the CAS takes capacity, and a winner refused
  at capacity keeps its slot as "refused".
  - In 3,848 stress trials (10^6 threads x 10 launches) there were no violations. E2BIG was 0 in
    all 2,805 trials where the keys fit; round one's order gave 7,061-11,695 per trial.
  - Four broken controls each failed as required.
  - Limit: a refused winner keeps its slot. So a map given far more distinct keys than
    max_entries fills its directory, and misses then walk all of it. With one key per thread,
    10 launches took 1,573 ms against 6.4 ms.
- **Publish order:** in a message-passing test of 10^8 instances, the release publish with a
  fenced reader gave 0 weak outcomes, and dropping both halves gave 78,461.
- **Independent reading:** three reviewers had only the code and the PTX memory-model chapter.
  They made 11 findings and none was refuted. The one contract break, E2BIG while the key that
  took the last place is not yet visible, is the same window the kernel's htab has (checked in
  `kernel/bpf/hashtab.c`). It is documented rather than fixed, which sets aside the rules' "fix
  and check again"; the user chose that (11-27). The rest are documented. A code map of the
  bpftime build lists the items to settle first (CPU seal and index, sharded loss counts, one
  layout definition).

## 11-27 – 11-28: the device hash map, stage one built (S0-S6)

The stage-one plan (revision 4, three review rounds) built on the prototype branch
`proto/map-model-70f7bc1f` of bpftime (map type 1533; results `gpu/hash-build-20261127`, the plan
with what the build changed in `gpu/hash-build-plan-20261127`). Built: one layout header (S1), the
CPU side (S2), the GPU functions and the trampoline's branches (S3), the hash snapshot (S4), the
copy and the delivery in the agent (S5), the routing pass (S6). Not yet: tools and docs (S7),
measurement (S8).

- **Writer slots and the owner's claim** are open file description locks on bytes of the
  segment's file, which the kernel releases at exit, kill and exec in any pid namespace. Two
  reviews of the first versions (19 and 38 findings, all but one upheld) led there.
- **The agent (S5):** before init takes its map-binding lock, it claims each 1533 map, seals it
  and copies it to the GPU; after the application's syncs it delivers the GPU's contents to the
  CPU-side mirror and to a companion status array. 18 GPU test configurations, each in a process
  of its own, among them owner deaths at four points, takeovers and a real exit; 32 of 32
  mutations caught.
- **Found while testing:** the kernel merges one description's adjacent locks, so an owner on
  writer slot 255 read its claim (byte 256) as lost and stopped delivering (1 in 10 runs of the
  GPU suite); fixed and reproduced on purpose.
- **Cost:** the hand-routed hit path on llama.cpp's `mul_mat_vec_q` costs +0.036 to +0.038 ns per
  thread over today's sum array (S0.2); the sum array's own path is unchanged by S5 (+0.1267 ns per
  thread against +0.1273, sum exact).
- **Open:** an independent read of the final slots and claim code and of S5 (after 11-30).

## 11-28: the device hash map's tools and measurement (S7, S8)

Stage one of the device hash map (1533) is built and measured (results `gpu/hash-build-20261127`,
`s7/` and `s8/`).

- **Tools and docs (S7).**
  - The probe tools take the map: `pt_hash` with its companion, and `pt_loader` dumps by key.
  - A README for tool authors, and a CLAUDE.md section.
  - The first run of a real tool on a real program found the routing pass placing the hash
    functions after their callers. ptxas refused every routed module, which then ran unprobed.
    Fixed.
- **Measurement (S8),** with rules before the runs and three addenda before theirs:
  - Every count is exact.
  - Against the sum array (1531), on tg128 with every thread of `mul_mat_vec_q` probed: +0.035 to
    +0.040 ns per thread, as expected (53.2 against 55.7-56.0 tokens/s).
  - Against today's host path, a lookup and add per thread on rms_norm: 0.19-0.31 ns against
    10.3 us. The 32-token prefill runs 0.6-0.9% over its base instead of 316 times it.
  - One call per launch: within the noise.
  - Each delivery reads the whole directory, so the tools' default 262,144-entry map cost
    7.2-7.8 ms per delivery and 0.05-0.07 s per tg128 run. The README now advises sizing the map
    near its key count.
- **Measurement notes.**
  - The tool's own side counts (adds into a GPU array in host memory) at first hid the hash map's
    cost.
  - A review caught an addendum that blamed the routing pass for what was the large map's
    delivery.
- **Open:** an independent read of the final writer-slot and claim code and of S5 (after 11-30).

## 11-28 – 11-29: record streams from GPU probes, the current state

The next direction after the device hash map (user, 11-28: "做记录流"). As for hash maps, today's
record path was measured before any design (results `gpu/rec-current-20261128`; four read-only
readers, rules reviewed twice before the runs, two addenda before the runs they govern, the write-up
checked figure by figure).

- **Today's path:** helper 25 (`bpf_perf_event_output`) into map type 1527, one fixed ring per
  launch-linear thread index, as many as the server's thread count (default 1,024); the consumer's poll
  walks every ring.
- **Correctness:** every attempt is delivered, counted as dropped or silent, exactly; full rings keep
  the oldest records; no torn or duplicated record with one writer per ring. Two streams sharing
  thread indices: 19-48% of attempts dropped as busy-word collisions (without the busy word, 27.9% lost
  with a success return and torn records).
- **Out of the box:** kernelretsnoop's map with 1,024 threads delivered 6.3-6.4% of rms_norm's records
  (p32) and 0.20% of RoPE-K's (pp512); the rest were silent, with no log line.
- **Cost:** about 54 ns per 16-B record, about 40 of them the byte copy into host memory (found by
  overriding the helper's PTX); 128-B slots 238-241 ns. One record per thread: rms_norm p32 1,378 to
  513-519 tokens/s, pp512 RoPE-K 2,509-2,521 to 601-604, tg128 mul_mat_vec_q 68.0 to 0.80-0.84; one per
  warp leader on tg128: 9.7.
- **Consumer:** an idle poll costs 90 µs at 16,384 threads and 10.75 ms at 720,896 threads.
- **Demand per warp slot** at llama.cpp's own speed: 3-203 entries per ms for warp-leader records,
  85-6,485 for every-thread records.
- **Measurement notes:** llama-bench's first timed sample is about 20% slow, so the resolution was
  redefined before the timed runs (addendum 1). A sparse record's cost (one per launch) was not
  resolved; an earlier estimate of about 28 µs had compared against a cheaper filter and was withdrawn.
- **Open:** the design of bounded record rings.

## 11-29 – 12-03: record streams designed, measured and built (stage one)

After today's path was measured (11-28 – 11-29), a new map type for records, the record stream
(1534), was designed, costed on llama.cpp before any code, reduced, built and run end to end.

- **Design** (results `gpu/rec-design-20261129`): six designers, four judges, a refutation with
  seven lenses and a state-model checker, two revisions: one reservation word per device
  (`atom.acq_rel` add), records written in place and committed with a release store, a reader of
  two kernels per pass (exchange seals, acquire scan, compare-and-swap take), storage reused only
  when quiet. The user found the full specification too complex (12-01): `STAGE1.md` keeps the GPU
  side and cuts the CPU side to one producer process, a fixed-entry queue and 29 status words.
- **Cost before code** (results `gpu/rec-cost-20261201`; empty probe as the zero point, one
  operation, throughput drop on real kernels): on tg128 every thread the framework 1.8-2.4%, the
  design's refusal path 7.7-8.1% and a kept record 34% (as a hand-written writer); one word per
  device never dearer than one per SM; the reader's passes 1.0-1.4% of tg at a 5 ms period. The
  other four maps by the same method; 1532's 24.7% traced to its trampoline call, its grid-sized
  footprint and, on pp, an index that scatters a warp's lanes.
- **Built** (bpftime `proto/map-model-70f7bc1f` up to 08ff7993f; steps, reviews and mutation logs
  in `gpu/rec-design-20261129/build`): layout header, writer function, reader kernels, the map
  object in the shared segment (status words through `bpf()`, the batch poll, the old poll symbol
  as a per-record shim), the agent's blocks and delivery thread, the routing pass for helper 25
  and the trampoline's counted refusal. Two independent reviews (no correctness bug in the
  protocol; two integration bugs and two spec deviations fixed); every step's mutations each
  failed a test (two only after a test was added).
- **End to end** (results `gpu/rec-e2e-20261203`): on llama.cpp every attempt is counted once
  (tg every thread: 15,711,207,424 attempts equal to the probe's own count) and every kept record
  delivered once and whole (105 million). The five maps in one table, tg every thread: 1530
  2.1-2.3%, 1531 4.9-5.0%, 1532 24.8%, 1533 8.9-9.6%, 1534 11.7-12.0% with a consumer (10.5%
  without; it keeps 0.41% of the attempts, about 1.4 million records a second); on pp 1534 1.3-2.0%.
- **Next** (user, 12-02): the five maps on more benchmarks, then one optimization plan (1532's
  index and inlining, 1534's inline refusal path and delivery capacity).

## 12-03: the five maps on Rodinia, FAISS and CUTLASS

The five maps as built (08ff7993f) by the same method on eight more kernels (results
`gpu/mbench-20261203`; 900 timed processes, 800 read, rules written before every step): Rodinia hotspot,
srad and lud, FAISS's flat k-selection and IVF scan, CUTLASS's SIMT sgemm, fp16 tensor-op GEMM
and fp16 convolution.

- Where a thread does much work per call (GEMM, convolution, stencil, IVF scan) all five cost
  under 1%, most within resolution. Where it does little (lud_internal, 4.1 million brief
  threads) the call dominates, in llama tg's order: 1532 35%, 1534 19.5%, 1533 16.6%, 1531
  12.6%, 1530 11.2%. 1532 is the dearest in four of the cells with a cost and tied with 1530 on
  the IVF scan; on FAISS's k-selection it is the only map above resolution (3.4%, 7.9 ns per
  call, probably its delivery at syncs rather than the kernel; not settled).
- The record stream delivered records during a run only in applications that synchronize (srad,
  FAISS); with launches queued back to back (hotspot, lud, the three CUTLASS kernels) a run
  delivered one buffer. Not settled why: on hotspot a 1531 snapshot also waited 1.6 s behind the
  queue, but on CUTLASS 1531's snapshots completed 44-50 times while 1534 made 3 passes.
- Found in bpftime (for the plan): patched modules keep the trampoline's PTX `.version 8.1`, so
  CUTLASS's 9.2 PTX was refused and ran unpatched (measured through the override aid, the
  version line changed); with eager loading the agent hands all 2,992 fatbins of libfaiss and
  cuBLAS to cuobjdump, about 2 minutes per start and FAISS out of memory (FAISS ran lazily);
  lazily still 68 s per start compiling the whole 5.4 MB module of one probed FAISS kernel. In the
  workload: srad reads outside its arrays and faults once 1532's allocation moves the layout.
- Next: one unified optimization plan from this and B7's table.

## Where it stands (11-18; the GPU map model 12-03)

- uprobe map operations: all ten of the official benchmark at or below bpf on one thread
  (10-26 figures in [reports/bpftime-research-overview.md](https://github.com/plsy1/bpftime-benchmark/blob/benchmark-results/jetson/reports/bpftime-research-overview.md),
  section 9); hash maps no longer serialize threads.
- Real tools: 18 checked against bpf, counts exact; ssl-nginx ahead of bpf at every payload.
- System call tracing and CUDA attach work on ARM64 with the dev branch; GPU host calls: layer 1
  done but for several CUDA processes on one segment and lookup address translation, the watcher
  sleeps and parks by measured rules (checked with and without `jetson_clocks`).
- GPU on a real application (llama.cpp on the Orin, graphs off): probes on four kernels counted
  every thread exactly; the default per-thread capacity loses 99.6% of the counts. Start-up is
  14.4-14.8 s longer with the agent.
- GPU map model (the one research direction now): the minimal prototype works within documented
  guarantees (thread-local state, sharded sums, synchronization-ordered delivery): exact counts on
  llama.cpp, about 4% on pp512, 33% on tg128 where every thread of a very fine kernel pays about
  0.3 ns. Hand-written end shapes of the documented design bring that to about 0.11 ns (about 16%,
  with clz in the tool; 0.134 ns, about 18%, with the tool unchanged), 0.08 spliced: 5% on such kernels needs another tool shape or budget. With the tool unchanged the
  map's own part goes from about 0.196 ns to about 0.068, nearly all of it the add into the sum
  map; the add's documented design (a `red` on the global address, one test, 32-bit offsets)
  brings the map's part to about 0.014 and the shape to about 12% (59.6 t/s). The map side is
  now built (sum-map adds global, lookup keys forwarded): 0.147-0.149 ns per thread, about 20%
  on tg128 (54.5 t/s) and 21% with four kernels. Of that the map is 0.035 and the tool's and
  framework's parts 0.110-0.114; carrying the start by value saved 0.015-0.021 more in
  hand-written forms, and built on 11-26 0.025 ns (56.1 t/s, -17.2 to -17.5%). Not built:
  per-record output.
- GPU map model, 12-03: five map types built as prototypes on the dev base (thread-local
  area 1530, sum array 1531, device per-thread array 1532, device hash map 1533, record stream
  1534), each exact on llama.cpp; their costs in one table in `gpu/rec-e2e-20261203`.
  On eight kernels of Rodinia, FAISS and CUTLASS (`gpu/mbench-20261203`): under 1% where threads
  do much work, 11-35% on lud_internal; 1534 delivers only at application syncs.
- GPU map model, 12-06: where each map's cost goes (`gpu/ovr-20261206`, PTX override ladders on
  lud_internal and tg mul_mat_vec_q): set by the memory operations each thread issues per probe
  call, not by instruction count. Atomics on per-lane shard addresses are about half of 1531,
  1533 and 1534's drop path on lud (one shared counter, which ptxas combines per warp, is 74%
  cheaper on lud, 20% on tg); one slot per thread is half of 1532; two local stores of 1530's
  value, which nothing reads later, are 90% of 1530 on lud; on tg the pieces that contain a load
  on every call's path (the enable gate; 1533's directory word, its hash only 1-13%; 1534's state
  word and tests) dominate. The empty probe has no gate (ptxas deletes it). Nsight Compute cannot profile
  the patched kernels (the load hook is bypassed under it).
- GPU map model, 12-07: one optimization plan for the five maps and the framework
  (`gpu/opt-plan-20261207`, decisions all as recommended), its checks K1-K7 as PTX overrides on
  lud and tg (`gpu/opt-checks-20261207`, rules first) and two diagnoses (`gpu/gdiag-20261207`).
  By their rules to be built (nothing built yet): 1530's value in registers (66% of a probe that
  uses it on lud, 20% on tg), the gate word in constant memory (passed on lud only), 1533's row
  of a constant key from constant memory (27-37% of 1533), 1534's refusal inlined with one
  counter word per SM (41% lud, 17-20% tg); one shard word per SM for 1531 not (no gain on tg,
  dearer with lane keys); weak loads of 1533's and 1534's state words opened for a memory-model
  argument. 1534's silence mid-run on hotspot and CUTLASS: a pass's launch call is held (3.5 s at
  CUTLASS's start-up load, 1.6 s while hotspot's kernels are queued) and the schedule's guard,
  4 x work including that call, puts the next pass past the run's end. 1532's 3.4% on FAISS
  k-selection stays with its deliveries held off: not the deliveries.
- GPU map model, 12-08: the first built step of the plan and two more checks
  (`gpu/opt-checks2-20261208`, rules first). S2 built (bpftime `proto/map-model-70f7bc1f`
  c4982a786): the probe switch word lives in constant memory; its patched PTX is byte for byte
  the override K2 measured (tg: 136-165 of the gate's 232-237 µs per token); tests, every map's
  exact counts and the detach end to end pass. K8: one counter word for all threads is dearer
  with lane keys in both cells, so 1531 keeps its (SM, lane) shards. K9: 1532's 3.4% on FAISS k-selection is on the kernel side
  (98-101%; the probe with the lookup removed and the map still delivered costs nothing
  measurable); as built ptxas inlines the lookup into the kernel with a 49th register and a 632 B
  frame, and which of these carries the cost is not split yet.
- GPU map model, 12-08 (later): check K10 (`gpu/opt-checks3-20261208`, rules first) split 1532's
  kernel cost on FAISS k-selection with three PTX overrides on the S2 build. The dispatch part,
  everything a hand-written helper without the type switch removes (the switch, a null-base
  check, a warning path with five `vprintf` sites, and with them the 49th register), carries it
  (98-100%, 7.5-7.8 ns per probe execution); the 592 B frame with the call, and the lookup's own
  work, are within resolution, and an inline lookup with a constant key costs nothing measurable
  there. The probe runs once per thread at exit, so the cost acts through the whole kernel: as
  built the kernel's own code is compiled differently (registers, order). Which piece carries it
  is not separated yet. ptxas does not inline helper 1 (a subroutine called once; K9's wording
  corrected).
- GPU map model, 12-09: check K11 (`gpu/opt-checks4-20261209`, rules first) found what in the
  dispatch part costs 1532 on FAISS k-selection: the number of blocks an SM can hold. As built
  the probe raises `l2SelectMinK` from 48 to 49 registers, so an SM holds 9 blocks instead of 10,
  and the kernel's long launches take about one ninth more (+12.7% measured in nsys, 11.1-14.3%
  predicted). Four PTX rungs timed in two passes: without the host-call path (still 9 blocks) the
  cost stays; without the `vprintf` sites, or without both (10 blocks), it goes; the as-built
  probe capped at 48 registers (compiled to 33, 12 blocks, all its code kept) runs below the
  hand-written helper. The host-call path and the dispatch chain are ruled out; the `vprintf`
  sites are not the main carrier (a part up to the capped rung's shortfall against its
  prediction, about 9 ms of 40, is not excluded). Nsight Compute could not be used (the load hook is bypassed under it); nsys and the
  driver's occupancy calculator replaced it. K10's "0.5 ms of a 1.7 ms launch" averaged unlike
  launches (34 of about 9.2 ms, 34 of about 0.45 ms) and is replaced.
- GPU map model, 12-09: plan step S1 built and timed (bpftime efbc0cad3 + docs 8d6aa64d7,
  results `gpu/s1-build-20261209`, rules first). A 1532 lookup with a constant fd is now inline
  code in the routing pass (no helper call, no map-type dispatch), and 1532 numbers threads
  warp-adjacent on both paths (one-dimensional launches keep the old number). `l2SelectMinK`
  is back at 48 registers, 10 blocks per SM. Against the frozen S2 build in two passes: no
  regression, and gains beyond resolution on all three cells. FAISS k-selection: 1532's cost
  from 34.1-34.5 to 0.43-0.58 ms per run (the remainder is beyond resolution, so by the rule P14
  is not removed). llama.cpp tg: the drop from 24.4-24.5% to 16.4-16.7% (7.55 / 7.82 points, at
  or just under the plan's 8-9). RoPE-K: from 9.8-9.9% to 0.66-0.84%. The register cap K11
  suggested is not built.
- GPU map model, 12-09: plan step S3 built and timed (bpftime 6fb19426b, results
  `gpu/s3-build-20261209`, rules first). 1530's by-value word is now a register of the kernel
  instead of a `.local` slot; the patched PTX is check K1's measured rung byte for byte (up to the
  register's name). Against the frozen S1 build in two passes: no regression. With a value the exit
  uses, lud gains 4.14-4.20 ms per run (91-92% of the probe's cost) and llama.cpp tg 237 us per
  token (32-35%), both above K1's bound; with a dead value 1530's cost is gone (within resolution
  of the empty probes; on tg by the two-pass rule, pass 1 alone beyond). `lud_internal` 36 to 34 registers; FAISS's `l2SelectMinK` stays at 48
  registers and 10 blocks per SM. A runner bug (tg under eager module loading, OOM in the untimed
  dump pass) was fixed before any timed run.
- GPU map model, 12-10: plan step S6 built and timed (bpftime 9fea623f1, results
  `gpu/s6-build-20261210`, rules first). Every record-stream emit call now has the emit function's
  hint inline before it: a full or closed stream is refused and counted in the probe, with one
  warp-combined add on its SM group's counter word, and only a reservation calls emit. Against the
  frozen S3 build: no regression; without a consumer 1534's cost fell from 12.4-12.6 to 6.4-6.6 ms
  per lud run (48%) and from 1,484-1,581 to 1,319-1,324 us per tg token (18-19%). On a lane-0
  probe with a consumer (most attempts kept) no change was shown; there the empty probe ran
  0.6-0.7% faster on S6 with identical PTX, which is not explained. The user asked to continue
  with the remaining steps without asking.
- GPU map model, 12-10: plan step S5 built in part (bpftime 0d1ee3987, results
  `gpu/s5-build-20261210`, rules first). A device hash map lookup with a constant key that is live
  when the module is patched now reads the key's header from a `.const` word: no hash, no directory
  load (lud 2.7-2.8 ms per run, 28% of the map's cost; tg 509-525 us per token, 38-39%). The first
  form gave every constant key a word, to be bound later at a delivery; it made every lookup of a
  missing key dearer beyond resolution (lud +0.17/+0.38 ms, tg +80/+124 us per token), so its own
  rule rejected it. The kept variant leaves other keys exactly as before (byte-identical PTX), and
  the delivery-time binding is not built. On tg the empty probe again timed differently between
  agent builds with identical PTX.
- GPU map model, 12-10: plan step S7 built and timed (bpftime 15199111a, results
  `gpu/s7-build-20261210`, rules first). A device hash map delivery now reads the reservation count
  first; when it has not changed since a full delivery that left no half-made claim, no key can have
  become live, so the delivery reads only the known rows instead of the whole directory. With the
  tools' default 262,144-entry map a delivery fell from 7.1 ms to 0.5 ms and llama.cpp tg ran
  409-534 us per token faster (52-68 ms per tg128 run); a 64-entry map is unchanged within
  resolution. A test control that reads the count after the directory misses a key, as predicted.
- GPU map model, 12-10: plan step S9 (weak loads) closed by argument, not built (results
  `gpu/s9-weak-loads-20261210`). Under the PTX memory model a plain load racing the maps' strong
  writes has no single-copy atomicity, so it may read a torn word: a device hash map header could
  read as another key's live slot, a record stream word as a count that never existed. The
  measured speed-up (K5) would need an argument from the Orin's hardware instead, which is the
  user's call.
- GPU map model, 12-10: plan step S8 (record stream pass scheduling) diagnosed, built and timed,
  not kept by its own rule (bpftime 242f4264c local, results `gpu/s8-pass-sched-20261210`). Thread
  stacks during the held launch call: on CUTLASS the agent waited for bpftime's own module-loading
  lock while the application's fatbin was patched and compiled; on hotspot for the driver's lock,
  held by the application's device-to-host copy for the whole region, so no pass can run there.
  Counting only the pass's CPU time in the schedule's guard makes CUTLASS deliver 5.6-5.9 million
  records per run instead of 32,768, but hotspot ran 0.01-0.04% slower beyond its A/A resolution
  in both passes, which the step's rule counts as a regression. All plan steps have now run.
- GPU map model, 12-10: S8 reverted by its rule (bpftime 21e5b4823); new step S10 built, timed and
  kept (bpftime 92d68ce8c, results `gpu/s10-agent-launch-20261210`). The agent's own kernel
  launches now skip bpftime's `cuLaunchKernel` hook, whose check for probed code waited for the
  module-loading lock at a kernel's first launch. A test holding that lock for 1,000 ms shows the
  agent's launch returning at 1 ms and a plain launch at 1,000 ms. CUTLASS now delivers 5.67-5.82
  million records per run instead of 32,768, at +0.25% run time (the deliveries' price); hotspot,
  lud and llama.cpp tg are within resolution.
- GPU map model, 12-11: the optimization plan's result measured in one run (results
  `gpu/cum-20261210`): the plan-start build and the current build in the same two passes, each
  map's minimal probe against the empty probe. Throughput lost, before -> now: llama.cpp tg
  thread-local state (value read back) 5.8 -> 2.8-3.0%, sum array 4.8 -> 3.9-4.0%, per-thread
  array 24.9 -> 17.0%, device hash map 8.9-9.0 -> 5.1%, record stream (no consumer) 10.3-10.5 ->
  8.0-8.1%; Rodinia lud 9.9-10.1 -> 0.4-0.9%, 12.5-12.6 -> 12.0-12.5% (within resolution in one
  of the two passes, so not counted as a gain), 34.6 -> 29.9-30.0%, 16.5 -> 11.9-12.0%, 19.3-19.5
  -> 10.7%; a thread-local value that is never read costs nothing measurable on tg and 0-0.4% on
  lud. Found on the way: frozen builds must carry their own PTX pass libraries.
- GPU map model, 12-11: the plan's acceptance on the other programs (results `gpu/acc-20261211`):
  the plan-start build against the current build on llama.cpp pp, Rodinia hotspot and srad,
  FAISS k-selection and IVF, and three CUTLASS kernels, every map in both passes (1,276 of 1,276
  runs valid, every count equal to 12-03's). By the round's rule no map got dearer. The
  per-thread array got cheaper on pp (10.4/9.6 -> 0.6/0.6%), FAISS k-selection (3.4/3.5 ->
  0.09/0.06%) and hotspot (0.95/0.83 -> 0.30/0.19%). Not predicted: on FAISS IVF the per-thread
  array costs about 7 ms per run more than at the plan's start (0.7 -> 1.4%), in every look; the
  rule calls one pass "within" only because of one outlier; cause open. The record stream now
  delivers on all three CUTLASS kernels (5.0-5.9 million records per run instead of 32,768).
- GPU map model, 12-11: the FAISS IVF slowdown explained (results `gpu/fivf-1532-20261211`).
  The per-thread array's probe itself costs about 14 ms per run on both builds. At the plan's
  start it looked half as dear because its helper call made the compiler give FAISS's kernel 57
  instead of 64 registers and a different schedule, and that compile ran 6-8 ms faster than the
  empty probe's (why was not tested). The inline lookup
  of step S1 leaves the kernel exactly as the empty probe has it, so the full cost shows. The
  empty probe is therefore not always a clean zero: a probe's code shape can change how the
  whole host kernel is compiled.
- GPU map model, 12-11: plan step L1 built (bpftime b6e9ded98, results
  `gpu/l1-version-20261211`). A patched module used to take the trampoline's PTX version (8.1),
  so CUTLASS, whose PTX needs 9.2, was refused by the compiler and ran unprobed unless we
  rewrote the line by hand. The module now keeps the highest version of its parts. CUTLASS is
  probed without hand-made overrides, with every count as on 12-03. Every other measured
  module compiles to the same machine code as before, so no timing was needed.
- GPU map model, 12-12: plan step L2 built (bpftime 4651aa0b3, results
  `gpu/l2-skip-20261211`). With eager loading the agent used to hand each of the 2,992
  fatbins FAISS and cuBLAS load to cuobjdump before it could tell whether a probed kernel was
  in it. It now lets the driver load the original and asks it for the probed kernels; only
  the one fatbin that holds one is extracted. FAISS IVF starts in 5.8 s instead of 127.7 s,
  k-selection in 74.0 s instead of 194.8 s (68 s of it is compiling the patched module, the
  next step), with much more memory left. The patched modules are byte for byte unchanged.
- GPU map model, 12-12: plan step L3 built, the last step of the optimization plan (bpftime
  284a6c96b, results `gpu/l3-cache-20261212`). Compiled patched modules are now cached on disk
  across starts, on by default like the CUDA driver's own compile cache. FAISS k-selection
  starts in 3.3 s instead of 72 s once its module is cached. The cache only reads entries the
  user wrote and that pass a checksum; anything else is compiled as before.
- GPU map model, 12-12: the two real tools rerun on llama.cpp, plan start against now (results
  `gpu/real-tools-20261212`). threadhist on the per-thread array got much cheaper: generation
  24.7% -> 12.6%, prompt 4.0-5.2% -> 1.4-2.4%. The latency histogram got about 1 point dearer
  on generation (18.2 -> 19.2%). Step S3 (the thread-local value kept in registers) is where it
  comes from: it gives the main matrix-vector kernel 64 registers instead of 56 under this tool,
  one block fewer per SM, the likely mechanism (not timed on its own). The
  official-map tools moved little; latmix on the prompt got dearer for a reason not yet found.
- GPU map model, 12-12: the latency histogram's extra point explained with register-limited
  variants of the one kernel (results `gpu/real-tools-20261212`, A3). With S3's code but the
  register count held at the unpatched kernel's 56 (9 blocks per SM), the tool costs 16.5-16.7%
  on generation, against 19.2-20.1% as built and 18.3-18.4% at the plan's start: the occupancy
  step is the cause, and S3 itself saves about 1.7 points. Not built: a rule that keeps a
  patched kernel at no more registers than the original when more would cost a block per SM.
- GPU map model, 12-12: step R1's first form built and not kept (bpftime e13d3a775, results
  `gpu/r1-regcap-20261212`): it recompiled a probed kernel with a register limit whenever it
  needed more register groups than the application's own kernel, leaving out the approved
  condition that this costs a block per SM. The latency histogram got 2-3 points cheaper on
  generation (19.3-19.8% -> 16.6-17.2%), but latmix on the prompt 1.2-2.1 points dearer, where
  the capped kernels had never lost a block per SM.
- GPU map model, 12-13: step R1b built and kept (bpftime c508f10d0, results
  `gpu/r1b-regcap-20261213`): a probed kernel is recompiled with a register limit only where its
  extra registers cost blocks per SM at the block size it declares, with the limits read from
  the device. In the whole test matrix that is one kernel, the latency histogram's matrix-vector
  kernel: generation 19.3% -> 16.6% (plan start 18.2-18.3%); every other compiled module is
  byte for byte as before.
- GPU map model, 12-13: gpu_ext's llama.cpp tools ported to our maps (results
  `gpu/gpuext-port-20261213`): threadhist and kernelretsnoop, from gpu_ext's final runs, with
  only the map type changed. threadhist on the prompt: 24.9% -> 0.8%; kernelretsnoop on the
  prompt 18.6% -> 5.7% (most records dropped and counted) or 7.4-7.7% with every record
  delivered; on generation 2.1% -> 0.9%. A stream sized for the whole prompt costs 6.8% on
  generation, more than gpu_ext's rings; why was not looked into.
- GPU map model, 12-13: why a large record stream costs more on generation (results
  `gpu/rsx-20261213`): every delivery launches a scan kernel whose grid grows with the stream's
  capacity, though it only works on the records written. At the size for a whole prompt it ran
  402 us per delivery instead of 13 us; the overhead on generation rises with the capacity
  (0.6% -> 1.2-1.8% -> 3.6-3.8% -> 6.9-7.0%). Not fixed yet: capping the scan's grid would remove it.
- GPU map model, 12-14: step R2 built and kept (bpftime 4cdabd4c6, results
  `gpu/r2-scangrid-20261213`): the record stream's scan kernel now launches at most the default
  size's 128 blocks. A stream sized to keep every record now costs 0.4% on generation (was 6.5%)
  and 5.7-6.5% on the prompt (was 8.7-8.9%; gpu_ext's rings 18.6%), every record delivered.
- GPU map model, 12-14: gpu_ext's launchlate ported with the pairing moved to the CPU (results
  `gpu/ll-port-20261214`): the GPU only records each start in our record stream, the host uprobe's
  times go to a CPU ring buffer, the loader pairs them. On llama.cpp (graphs off) every launch
  paired and the histograms fall in the same bins as gpu_ext's form; tg overhead 0.6-0.8% against 1.4-2.0% for
  gpu_ext's host-shared queue, pp within resolution. Running gpu_ext's form here took four fixes
  (attach at cudaLaunchKernel, CUDA 13 kernel handles, globaltimer = MONOTONIC_RAW, graphs off).
- GPU map model, 12-14: coupling inventory, code reading only (results gpu/coupling-20261214).
  The device half (PTX emitters, device functions, layouts; ~2,240 lines) has no bpftime
  dependency. The delivery logic reaches the hooks through a small header, but the CPU-side map
  objects that hold each map's read contract live in bpftime's segment and are the bulk of an
  extraction; the probe front end is llvmbpf-specific. Neutrino (open-neutrino 4a82cd2) can carry
  our PTX and already keeps entry-to-exit state in registers, but every probed launch syncs,
  allocates, copies back and writes a file; always-on use needs its launch wrapper rewritten.
  Untested: whether stock Neutrino runs on Orin.
- GPU map model, 12-14: Neutrino smoke test on Orin (results gpu/neutrino-smoke-20261214). Stock
  Neutrino does not run here: CUDA 13's header renames break its shim generator, and cudart
  fails at its first call because the shim does not export cuGetProcAddress. Three small
  patches (115 diff lines) plus a driver-path workaround fix it; then it probed all 748 rope_norm
  launches of a short llama.cpp run correctly (graphs off), at about 0.27 ms per launch (wall
  clock) around an 11 us kernel (tg16 62.2 -> 35.7 t/s). Its built-in gmem_bytes tool compiled
  without its counter init here (cause not traced). The second-host plan is not blocked by the
  platform.
- GPU map model, 12-14: Neutrino as a baseline (results gpu/neutrino-baseline-20261214): the
  same tool (per warp and launch one record {start, elapsed, smid}) as Neutrino's block_sched and
  on our thread-local map + record stream, llama.cpp, graphs off. rope_norm: tg 26.1% Neutrino vs
  0.55-0.62% ours, pp 4.1-4.5% vs 2.0-2.1%, equal records. mul_mat_vec_q tg: Neutrino 62.7-62.9%
  with all 491M records; ours 31.6-31.9% but 52% dropped as stream-full (12 MB per token; cause
  not separated), so not an equal-output comparison. Reading: Neutrino about 250 us fixed per
  launch, ours almost none; per record about the same. Neutrino needed a fourth patch (launches by CUkernel
  lost their binary after cuKernelGetFunction).
- GPU map model, 12-14: why the record stream drops at high volume (results gpu/rsd-20261214,
  diagnosis only). On mmvq tg (about 33M records per second produced) the delivery thread copies
  every record into the CPU queue one by one (write_entry, about 11 ns each) and the scheduler
  waits 4x a pass's CPU work before the next, so delivery runs at about a fifth of a core: a
  ceiling near 17-18M records per second, about half dropped whatever the stream size (E 262K to
  8.9M: 54 -> 49%). Queue room never held a seal (consumer not the limit). Fix candidates: bulk
  delivery, a different guard; not done.
- GPU map model, 12-14: B1, bulk delivery in the record stream's consume step (bpftime dcebfb4fc +
  83daa3cf2, results gpu/b1-bulk-20261214): staging slots copied in chunks and compacted in the
  queue instead of one write_entry per record. mmvq tg drops 52% -> 5.5-8.2% (704k records per
  token delivered instead of 366k), but the cell costs 39.5-40.7% against R2's 31.7%. One line fits
  all 15 runs of both builds: 4.27 ms per token plus 8.95 ns per record delivered, so the cost per
  record is the same; by the keep rule as written B1 still fails on that item; the user kept it.
  Full delivery estimated at about 41% (Neutrino 63%).
  Neutrino in the same passes 62.9-63.2% with every record. rope_norm unchanged on pp, 0.2 points
  above R2 on tg. Delivery is still held to a fifth of a core by the 4x guard.
- GPU map model, 12-14: B2, consume chunks cut at 64 KiB (bpftime ab730e285, results
  gpu/b2-chunk-20261214): B1's header walk re-read each up-to-214 MB chunk from DRAM. Now the record
  stream delivers every mul_mat_vec_q record (0 dropped at the largest stream, 0.3% at 262,144).
  Equal-output comparison on llama.cpp tg: ours 41.0-41.3%, Neutrino 62.9-63.5%, both delivering
  all 491M records; ours is on B1's fitted line. Against B1 the cell is 0.11-0.16 ms per token over
  the rule's written allowance in both passes (B1's reference ran below the line); user kept B2.
- 12-14/15 storage-layer extraction, plan and first steps (results gpu/extract-plan-20261214,
  gpu/x0-golden-20261214, gpu/x1-move-20261214; bpftime 88edf5788): plan accepted with D1-D4 as
  recommended (layer in bpftime's tree as gpu_maps/, record stream first on Neutrino, in-app
  reader, the 4x guard as its own step). X0: B2's patched PTX of the 71 probe objects (dumped twice,
  identical) and block_sched records as the reference. X1: the layouts, device code and emitters
  moved into gpu_maps/ (record output split from its llvmbpf recognizer); the 71 objects' PTX is
  byte-identical to B2's and the suites as B2. Next: X2, the record stream's CPU side and delivery
  behind the host interface, timed against B2.
- 12-15 extraction step X2 (results gpu/x2-recstream-20261215; bpftime b11e1ba0b + d437edfb1):
  the record stream's CPU side (gpu_maps/store, a view over the host's buffer) and its delivery
  (gpu_maps/deliver) moved behind a C-callable host interface (gpu_maps/host); bpftime keeps its
  map object and agent names as forwarders. Moved bodies unchanged but for call targets; PTX of the
  71 objects byte-identical; suites, status words and records as B2. Timed against B2: the rule's
  two passes hold; a third pass outside the rule shows mul_mat_vec_q 0.36 points slower, cause not
  found (the delivery's machine code is shorter). User kept it. Next: X3, the record stream hosted
  by Neutrino with block_sched.
- 12-15 extraction step X3 and Gate G (results gpu/x3-neutrino-20261215, gpu/p-pacing-20261215;
  bpftime 05091245a C libraries, 28652443f opt-in delivery trace): the record stream hosted by
  Neutrino (a "stream" map type; patcher splices the layer's record output; shim opens the stream,
  reads it, launches directly, counts the application's synchronizations through
  cuGetProcAddress; the layer's library loaded deep-bound). block_sched on llama.cpp, overhead
  against tokens/s, stock Neutrino / ours on bpftime / ours on Neutrino: rope tg 25.3-25.5% /
  0.96-0.98% / 0.78-0.93%, rope pp 4.5-4.9% / 1.8-2.2% / 0.7-1.6%, mul_mat_vec_q tg 62.2% /
  40.8% / 36.8%. Gate G go: the layer costs no more on the second host and far less than its own
  storage. Open: 4 of 20 Neutrino-hosted mul_mat_vec_q runs dropped 0.7-2.1% (cause unknown, no
  traced run dropped); the pacing diagnosis found no reproducible failure.
- 12-15 extraction step X4 (results gpu/x4-arrays-20261215; bpftime 29a2705ab + 0b1abe8fa): the
  sum array (1531), the per-thread array (1532) and their delivery in the layer; since 1531/1532 and
  1533 share one delivery, the whole loop moved, with 1533 behind an interface bpftime implements
  until X5. Moved bodies unchanged but for call targets; PTX of the 71 objects identical; values and
  deterministic status words equal to the control; timed against the control run twice: no cell
  slower after the third-pass tie-break. On Neutrino the layer's sum and per-thread arrays count
  rope_norm correctly (90,816; 32 slots of 2,838). Next: X5, the device hash map's object.
- Open: Gum's per-function usage counter under many threads; the agent's own load time (about
  9 ms); the CUDA late path (`bpftime attach` to a running GPU process; 5–9 µs per launch slower
  than official's); fixes not yet offered upstream.

- 2026-12-16: extraction X5 (narrow): the device hash map's mirror and the device part of a copy
  moved into gpu_maps (bpftime 852df4fa1 + fix 5442de08b); claim, seal, phase 0 stay in bpftime.
  PTX 71/71 identical, suites as before, values equal, timing holds (lud needed a third pass);
  Neutrino hosts the hash map (key-count tool: 90,816 = warps x launches). Results
  gpu/x5-hash-20261216.

- 2026-12-16: extraction X6: the thread-local map (1530) is not moved (no host-neutral code;
  Neutrino's probe registers are its equivalent). The latency histogram (thread-local start + sum
  array) runs on Neutrino with registers + the layer's sum array: totals equal on both hosts;
  mul_mat_vec_q tg 8.2-8.4% on Neutrino vs 14.9% on bpftime, rope cells within or below. Results
  gpu/x6-lat-20261216. Extraction plan done.

- 2026-12-16: X7: Neutrino's own tools (tensorop, gmem_bytes, program_progress, dmat) moved onto
  the map model's maps on Neutrino: identical output to stock (counts, per-thread digests, address
  set); overhead stock vs port: rope_norm tg gmem_bytes 26% vs 0%, program_progress 62% vs 1.2-1.4%,
  dmat 32% vs 2.0%; mul_mat_q pp tensorop/gmem_bytes 2.6-3.2% vs 0.3-0.7%. Stock bugs found on the
  way (two tools do not compile, one records nothing, dynamic mode ends the app). Results
  gpu/x7-neutools-20261216.

- 2026-12-16: warp-combined sum-array adds measured by PTX override (no build): on the latency
  histogram the whole add is worth 1.3-1.5 points of tg's 16.2%, and the grouped form
  (`match.any` + leader adds the count) is 2 points dearer: not built. With 16 keys per warp it
  saves 26% of the probe's cost on lud and 10 of 30.6 points on tg. block_sched's 41% on
  mul_mat_vec_q is already one record per warp. Results gpu/wa-20261216.

- 2026-12-16: record stream delivery pacing: the pass guard's feedback (gap = 4 x the last pass's
  work, work growing with the gap's records) has gain about 1 on llama.cpp mul_mat_vec_q; one slow
  pass doubled the passes until a buffer filled (Neutrino host: drops in every run). Changed to a
  CPU-time guard that never waits past the time half of E fills: 0 drops in 7 Neutrino runs and
  under an injected stall (old: 11%); thread share 17-18%. Timing rule not met as written in one
  pass each for two cells (+0.13 and +0.08 points). Results gpu/pace-20261216.

- 2026-12-16: CUDA graphs: most bpftime-hosted rounds already ran with llama.cpp's graphs on (the
  runners never disabled them); the Neutrino comparisons and the high-volume record stream ran
  with graphs off. block_sched on the record stream with graphs on: same added time per token
  (mul_mat_vec_q 10.9-11.2 ms), equal counts, no drops, delivery thread 18%. Results
  gpu/graph-20261216.

- 2026-12-16: the record stream's fixed 4.27 ms per token on mul_mat_vec_q split by a probe
  ladder: entering the probes 0.49-0.60 ms, the lane-id helper 0.48-0.55, the timing work
  (thread-local, timers, SM id) 1.38-1.47, the write path's part that does not grow with delivered
  records about 1.7. Results gpu/fixed-part-20261216.

- 2026-12-16: special-register helpers (global timer, SM id, warp id, lane id) read inline in probe
  functions (bpftime 03e23ea7a): latency histogram on llama.cpp generation 16.3-16.7% -> 10.2-11.0%,
  block_sched on mul_mat_vec_q 40.2-40.6% -> 36.9-37.7% (without the frame the register cap
  applies). Results gpu/inl-20261216.

- 2026-12-16/17: the map layer is its own public repository, plsy1/gpu-maps (MIT, ae5b627:
  standalone CMake, C interface, README); its libraries ran under Neutrino with every record
  delivered. bpftime 053d82a56 uses it as the submodule `gpu_maps/`: patched PTX of the 71 reference
  objects identical, suites as before. Results gpu/sub-20261217.

- 2026-12-17: NVBit as the third host of gpu-maps (gpu-maps 11c8e67: CUDA C device forms for probes
  compiled by nvcc, checked against the PTX emitters; `gpu_maps_c_record_geom`). NVBit's instr_count
  and mem_trace in three modes (empty call / own storage / gpu-maps) on rope_norm: instr_count
  generation 22.6 / 28.7 t/s, prefill 87.5 / 602-604 t/s (own / gpu-maps; empty call 29.5 and
  636-641); mem_trace generation 55.2 / 55.5-55.7, prefill 1852-1865 / 1840-1844 t/s; same counts,
  records and checksums, no drops. instr_count's own storage: about half of its generation cost
  is the per-launch synchronization, about 3.2 ms per token its managed counter. Results
  gpu/nvbit-20261217.

- 2026-12-17: the record stream's wait-when-full mode (gpu-maps 345c06a; plan gpu/wait-plan-20261217):
  a record the stream has no room for goes to an overflow channel (NVBit's channel protocol, rounds
  in pinned memory, counters in device memory) that a host thread drains without GPU work, since a
  GPU full of waiting writers cannot run the stream's own kernels (measured: a kernel on another
  stream never ran beside 2048 spinning blocks). No consumer progress for 1 s: every writer drops at
  once. Tests: 32x the stream through the overflow, every record once; stalls bounded at 1.02 s.
  NVBit mem_trace on mul_mat_vec_q (80 GB): 0 dropped at 0.177 t/s against the channel's 0.183
  (drop mode: 5.3% dropped). Under NVBit the drainer must make no CUDA call. Results gpu/wait-20261217.

- 2026-12-17: the wait-when-full mode in bpftime (bpftime 3198c12ed, gpu-maps 76782e6: the emitter's
  wait variant for PTX hosts): map flag 1 << 30 on a 1534 map; the routing emits the variant and adds
  the overflow's device text. The 71 reference objects unchanged, suites as before, a routing test
  for the variant. block_sched on mul_mat_vec_q with a 262,144-entry stream: 473,088 records (3.6%)
  dropped without the flag, none with it (13,021,184, as the full-size reference), at the same
  38.5 t/s (one untimed run each). Results gpu/wait-bpftime-20261217.

- 2026-12-18: NVBit block_sched (entry and exit only) and the three frameworks' own tools on more
  programs (hotspot, lud, CUTLASS sgemm): counting tools are much cheaper on gpu-maps (NVBit
  instruction count on hotspot 80.1 -> 7.1 s, Neutrino gmem_bytes 9.5 -> 2.0 s, bpftime
  threadhist on lud 157 -> 84 ms); per-record tools on NVBit are cheaper on NVBit's own channel.
  Results gpu/mw-20261218.

- 2026-12-18: the SOSP draft's Jetson to-do list (plsy1/sosp-2027-draft notes/jetson-todo.md),
  items 1-7: wait mode's reservation made acquire and every GPU wait bounded, unrung records
  counted (gpu-maps fc23b78, bpftime 0324fb65a); Orin attributes; lane shards against per-SM and
  one counter; the 80 GB memory trace timed (wait mode 0 dropped, 4.8-5.8% behind NVBit's
  channel); kernelretsnoop and block_sched in one round, every record delivered, 20 Neutrino runs
  0 dropped; host-side line counts. Results gpu/sosp-todo-20261218.

- 2026-12-18: constant-key sum lookups shard by SM only (gpu-maps e2bb885, bpftime 9063814ec): lud
  constant key +15.3 -> +2.3 ms, the latency histogram unchanged; 12 of 71 reference objects lose
  two lane lines. Results gpu/ck-20261218.

- 2026-12-18: coverage checks (training with llama.cpp finetune, FAISS IVF, CUTLASS fp16 GEMM,
  backprop) on bpftime, Neutrino and NVBit: every tool's own storage and gpu-maps give the same
  counts. cuBLAS kernels only under NVBit (no usable PTX). Results gpu/cov-20261218. Record stream
  plan gpu/rs-plan-20261218; its first step found why delivery passes stall: a blocking
  legacy-stream cudaMemcpy holds other threads' kernel launches (1.65 s on hotspot), results
  gpu/dq-20261218.

- 2026-12-18 (afternoon): the record stream's problems. A delivery without launches measured with
  the wait mode's overflow channel: lossless on hotspot but 84% lost on mul_mat_vec_q against the
  scan's 37%; not built (gpu/dr-20261218). The write under NVBit: inline with the record by value
  matches NVBit's channel (8.25-8.27 against 8.30-8.35 t/s; before 6.45-6.52), gpu-maps b55afca +
  eb41cef for nvcc hosts; on bpftime the inline form gave nothing (gpu/nw-, iw-, dw-20261218).
  lud under Neutrino: stream creation no longer clears its areas (gpu-maps 72c7774, 70 -> 18 ms)
  and the patcher's gpu-maps code loads only when used: 851-856 -> 570-572 ms, lossless, against
  Neutrino's own 608-611 (gpu/so-20261218). The delivery stall's fix is the user's choice.

## 2026-12-18 evening: delivery stall fixed with pre-waits (all three hosts)

- Cause (gpu/dq-20261218): a blocking copy or free holds every other thread's kernel launch until
  it returns; the record stream's delivery launches kernels, so it stalled and the stream dropped.
- Fix chosen by the user: intercept the blocking calls and wait first with a call that does not
  hold launches (gpu/pw-20261218: largest other-thread launch 1.53-1.55 s -> 0.03-0.06 ms).
- gpu-maps 37822f3 + eeb01a8 (`prewait_*` in the delivery layer); Neutrino shim wrappers (via
  cuGetProcAddress), NVBit callback, bpftime 23556f547 (Frida replacements of 18 driver
  functions). Stalled drops to zero on every host (hotspot: Neutrino 25.4 M, NVBit 20.6 M,
  bpftime 24.2 M -> 0); unstalled items unchanged; timed region +3.1-3.3% (Neutrino hotspot),
  +8-10% (bpftime hotspot, lud): the delivery now runs inside the region, wall time unchanged
  (gpu/pwn-20261218). No route without a host change on this board (LD_PRELOAD sees nothing,
  CUPTI callbacks do not arrive).

## 2026-12-18/19: the record stream's scan copies a warp's records together

- After the pre-waits, bpftime's hotspot region grew 175 ms against Neutrino's 62 ms. Both are the
  layer's scan GPU time; bpftime moves 1.67x the bytes (40-B slots against 24-B) for 2.5x the
  time; its CPU side is not dearer (gpu/hd-20261218).
- The scan alone (microbenchmark, no host): 32-B records cost 2.4x 16-B per record; records per
  pass and a busy GPU do not matter (gpu/sb-20261218). Cause: one thread copied its slot word by
  word, every word striding by the slot size.
- gpu-maps 60ee023: the warp copies its valid slots' words together, between two
  `bar.warp.sync`s. A first version stepped by 32 instead of the warp's lanes; bpftime's `r-wide`
  case (a 16-lane warp) caught it. bpftime d87de86e5 (submodule, layout test). Per record:
  16 B 2.25 -> 1.70 ns, 32 B 5.40 -> 2.85 ns, 288 B 69 -> 12.5 ns; per byte now equal (0.071 ns).
  hotspot region: bpftime 1,969 -> 1,894 ms, Neutrino 2,080 -> 2,065 ms; 71/71 objects identical,
  suites as before (gpu/sc-20261219). Kept by the rules.

### 2026-12-19: final timed round on the final builds (gpu/fin-20261219)

- Record tools on all three hosts, two passes of 3 samples (plus two passes for NVBit
  block_sched wait mode at full size, after a runner error left it at E 32,768). Counts equal the
  pre-check everywhere; drops only in the streams made small on purpose.
- 80 GB memory trace (802.7 M records): wait mode delivers all, 0.239 t/s against NVBit's own
  channel 0.184; drop mode 0.235 t/s with 2.0-2.1% dropped.
- Neutrino block_sched, gpu-maps against its own storage: hotspot 2,073 against 2,642 ms, lud 572
  against 608 ms, FAISS IVF 1,066 against 1,107 ms, generation 39.4 against 23.4 t/s; finetune
  level (24.4 against 24.2 s).
- NVBit block_sched drop mode level with NVBit's channel on generation (8.30 against 8.36 t/s)
  and FAISS IVF, 2.6-3.6% slower on hotspot and lud. Its wait mode costs up to 21% with nothing
  overflowing: the tool's wait write still uses the pointer form (gpu-maps has no by-value
  wait-mode write). Not fixed.
- bpftime: kernelretsnoop on CUTLASS 1,055 against 1,081 ms (1527); block_sched wait mode with a
  262,144-entry stream delivers all 13,021,184 records at 38.5 against 39.4 t/s.

### 2026-12-19: wait mode with the record by value (gpu/ww-20261219)

- gpu-maps 2d83f9b: `record_output_wait_words`, the wait-mode write with the record's words by
  value (the stream path stores from registers; only an overflowing record goes to local
  memory); NVBit block_sched's wait mode uses it. Its cost over drop mode with nothing
  overflowing: hotspot +21% -> +5.8%, lud +18% -> +2.1%, generation -21% -> -3.7% t/s, FAISS
  IVF +1.1%. Hotspot misses the 5% keep rule by 0.8 points; kept by the user. Drop mode's code
  unchanged (SASS identical); recwait suite PASS with a new by-value case.

### 2026-12-20: gpu-maps refactor, layers one and two (gpu/rf-20261220)

- gpu-maps c22fc05 -> 8c92dfc (seven commits, no behaviour change): the two delivery files
  split by phase and by concern (the snapshot delivery's 273-line function into per-map
  steps with one schedule type; the record stream's wait-when-full channel, per-pass trace and
  pre-waits in files of their own), the helpers both copied once, store accessors in place of
  hand-computed word offsets, emitter helpers, comments without plan tags or private paths; a
  new emitter sample test (63 cases). bpftime 446d8b4ee moves its submodule.
- Checks: emitter text identical, 71 of 71 probe objects identical, suites as before, every
  record delivered on NVBit, Neutrino and bpftime; timing level on all 13 cells (worst cell's
  better pass +0.1%).

### 2026-12-20/21: the name leak fixed, the device sources refactored (gpu/dv-20261220)

- gpu-maps 8c92dfc -> 1f19dcd: `device/gpu_maps.cuh` no longer puts the layer's names (`u64`,
  `smid`, `MAGIC`, `RET_*`, ...) into an nvcc host's global namespace (new `test/no_leak`); the
  four device sources share `layout/ptx_forms.cuh`, one wrapper per PTX instruction form; the
  nvcc write paths' hint, refusal count and W2-W4 written once. bpftime 3afe884b8.
- Checks: the checked-in PTX headers reproduce byte for byte before and after; 71 of 71 probe
  objects identical; NVBit tools' machine code identical except the pointer form of the
  drop-mode write (timing level, worst cell's better pass +0.1%). The reader's switch kernel
  split was reverted: it changed the PTX (a struct in local memory).

### 2026-12-21: the device hash map for nvcc hosts (gpu/dh-20261221)

- gpu-maps 5c8bbea: `device/gpu_maps.cuh` gets the device hash map (`make_hash_geom`,
  `hash_slot`, `hash_insert`, `hash_add`), so NVBit-style hosts can use all five maps. New
  `test/device_hash`: every thread's `hash_slot` equals the emitter's PTX in the same thread over
  a real map (3.2 million lookups, sharded and single rows, empty and taken home slots), counts
  reach the host's mirror exactly, a full map takes max_entries keys; also under a 24-register
  cap. Device sources, PTX headers and the NVBit tools' existing functions unchanged.
  bpftime: submodule moved only.

### 2026-12-21: packaging gpu-maps 0.1.0 (gpu/pk-20261221)

- gpu-maps 4349f52: version 0.1.0 (`capi/gpu_maps_version.h`; shared libraries with SONAME
  `.so.0`), `install()`, a CMake package (`find_package(gpu_maps)`, `gpu_maps::` targets),
  `gpu-maps.pc`, ctest (GPU tests labelled), a GitHub workflow for what needs no GPU, and
  CHANGELOG.md. Checked: an install used from outside by find_package (the hash map test, nvcc)
  and by pkg-config (the wait-mode test); ctest 6 of 6; the no-CUDA path as the workflow runs
  it; bpftime (add_subdirectory) installs nothing of it and its outputs are byte-identical.
- Correction to the entry above: gpu-maps holds four maps (sum array, per-thread array, device
  hash map, record stream), all now usable by both probe routes; the thread-local map (1530)
  stays in bpftime.

- 0.1.1 (packaging only, gpu-maps a778cc9): a movable install, the license in it, C libraries
  that export only the C interface, and CI/CD on GitHub: every push also builds all five
  libraries for x86_64 Linux in a CUDA 12.4 container (tests without a GPU, the install used by
  a C and a CUDA project); a v* tag attaches that package to the release. Built and linked by
  the CI, not run on an x86_64 GPU.
