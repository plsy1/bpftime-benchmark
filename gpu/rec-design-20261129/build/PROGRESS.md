# Stage one build: progress (PLAN.md steps)

bpftime branch proto/map-model-70f7bc1f (worktree bpftime-proto-70f7), local commits:

| step | commit | what |
|---|---|---|
| B1 | 4bd00c593 | one layout header for the record stream, with its tests |
| B2 | 5ec53f315 | the writer's device functions; GPU writer tests; 7 mutations caught |
| B3 | 8c97d3a50 | the reader's switch and scan kernels; GPU reader tests; 11 mutations caught |
| B3 review | 51bb82858 | review findings applied (REVIEW-B3.md): scan strides, reader fingerprint, tests pin orders and reader state, r-exit-pending; 13 mutations caught |
| B4 | 0233ebfea | the map object in the shared segment, status lookups, claims, queue, batch poll, old-symbol shim, exported symbols; 8 CPU tests incl. a consuming child; 20 of 21 mutations caught (`b4/`) |
| B5 | f16e91bba | the agent: per-process blocks (full / counters-only / refused), its own delivery thread and high-priority streams, consume step and status words, timers, exit passes; 7 GPU cases (consumer present / absent, stall released / never, two processes, refused staging, two owners); 17 of 17 mutations caught (`b5/`) |
| B6 | dbd4ed154 | routing pass for helper 25 on 1534 (emit / SIZE / ALIGN / NORING counts, refused-map throw), trampoline UNROUTED count (no host print), driver; routing text tests + a routed module on the GPU; 18 of 18 mutations caught (`b6/`) |
| B6 review | 08ff7993f | review of B4-B6 applied (REVIEW-B6.md): owner-only words, no pass after a failure, cadence (the 20 ms rule never took effect before), refusals before the claim, one consumer thread at a time; 11 of 11 mutations caught (`b6-review/`) |
| B7 | (results `gpu/rec-e2e-20261203`) | end to end on llama.cpp: 15.7 billion attempts counted exactly, 105 million records delivered whole; the five maps in one table (tg every thread: 1534 11.7-12.0% with a consumer, 10.5% without) |

Review of B1-B3: `REVIEW-B3.md` (no correctness bug; nine findings, all applied), evidence
in `b3-review/` (ten configurations pass and three controls fail in 8 of 8 runs; 13
mutations, the full-mask ballot caught only after a text check was added).

B3 evidence (`b3/`): `reader-configs-8runs.log` (9 configurations pass and 3 controls
fail in 8 of 8 runs each), `mutations.log` (11 mutations, each failing a test; the
commit message lists which test caught each), the scripts that ran them.

Deviations from PLAN in B3 (details in the B3 commit message):
- The reader kernels are a module of their own (`recstream_reader.cu`,
  `RECSTREAM_READER_PTX`), not part of `recstream.cu`.
- Controls: no quiet test, plain seal (exchange as load + store), plain CLAMP. PLAN's
  "plain take" and "relaxed commit with a relaxed scan load" cannot fail a run on this
  GPU (nothing races a take with one pass in flight; no observable reordering); the
  PTX text test checks those orders instead.
- The stalled writer leaves W4 out and a later kernel commits it, instead of a writer
  spinning until released.

Finding for B5 (the agent's delivery): on this Orin, CUDA streams can share a hardware
queue, and a kernel queued behind a long-running kernel in the same queue waits for its
end. With one long writer kernel, the reader's first pass waited for the whole kernel in
most test processes (random per process; always with CUDA_DEVICE_MAX_CONNECTIONS=1);
with the reader on a stream of the greatest priority it still waited in 1 of 6. The
tests therefore run writers in short rounds (0.5-1 ms) and count passes that ran beside
a writer round (63-194 per run). The delivery's passes may likewise queue behind an
application's long kernels; B5 should use a high-priority stream and measure it.

B4 deviations: status words are 8-byte words copied into a per-thread buffer of value_size
bytes on lookup (SPEC 7.2), not S-byte slots as PLAN decision 7 said (they do not fit the
8 KiB of headers STAGE1 counts). Not caught by a test: the batch poll's re-check after
registering as a waiter (a lost wake-up only within a few instructions).

B5 deviations: the record delivery runs on a thread of its own with its own synchronize
listener (PLAN decision 3 put it on the 1531/1533 drain thread, whose 20 ms loop and shared
stream would hold the 5 ms passes). Not covered by a test: DROP_CLOSED from writers that
attempt between row X and the counting pass, row X's room kept for the older buffer, the
listener's wake-up latency, FAULTS mapping.

B6 notes: [ptx-failure] in bpftime_nv_attach_tests fails at B5 and B6 alike (a broken PTX
module loads without the expected exception); not part of this work, not looked into.

Stage one is built (B1-B7). Next, by the agreed order: the five maps on more benchmarks, then one
optimization plan (1532's index and inlining, 1534's inline drop path and delivery capacity).
