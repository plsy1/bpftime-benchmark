# Record stream: a wait-when-full mode (plan, 2026-12-17)

## Goal

A record stream that never loses a record while its consumer keeps up eventually: when the
buffer is full the writing thread waits instead of dropping. For tools whose output is wrong if
any record is missing (a full memory trace), where NVBit's channel waits and the stream today
drops (gpu/nvbit-20261217: 6.1% dropped on an 80 GB trace). Dropping stays the default: an
always-on monitor must not slow the application down without bound.

## Why the writers cannot simply wait for today's delivery (measured)

Today a buffer is freed only by the delivery's own kernels (the switch kernel seals the open
buffer, the scan kernel copies its records to staging). `spin.cu` / `out-spin.txt`: a kernel of
2048 blocks whose resident blocks all spin on a device flag (bounded by the global timer at 2 s)
and a one-block kernel on another stream that sets the flag 50 ms later: the setter never ran
while the spinners were resident, at the same and at the highest stream priority; every one of
the 2048 blocks waited out its 2 s and the kernel took 44 s. So writers that wait for the
delivery's kernels deadlock the GPU, and a bound per writer is no bound for the application
(each wave of resident blocks waits it out again). The path that frees room for a waiting
writer must not need any GPU kernel, and waiting must stop for every writer at once when the
consumer is gone.

## Design: an overflow channel the CPU drains without GPU work

The fast path stays as it is. A writer that finds the stream full (the hint's F1, or W2's
reservation past CAP) does not count a drop but writes its record into an **overflow channel**.
The protocol is NVBit's channel's (`core/utils/channel.hpp`, BSD-3-Clause, NVIDIA: the writer
whose reservation crosses the end of the round flushes it and waits for the host); gpu-maps
writes its own implementation and credits NVBit in its README.

- **Where things live** (`wbench2.cu` / `out-wbench2.txt`): head and tail with system-scope
  atomics in pinned host memory cost 54.9 ms for 65,536 records against 0.24 ms with
  device-scope atomics in device memory (about 230x). So head, tail and the round's state are a
  small control block in **device memory** (device-scope atomics, as NVBit's channel keeps
  them); the **data** (OB bytes per round, default 4 MB), the **doorbell** and a **gone** word are
  in mapped pinned host memory (pinned data with device counters: 0.265 against 0.240 ms, +10%).
- **Writer** (a separate device function, shipped as separate text, only for maps in wait
  mode): read gone (pinned, one load): set, count DROP_GONE and return. Reserve with one
  device-scope add on head; inside the round: copy the record, publish with an add on tail. The
  writer whose reservation crosses the round's end (and started inside it) waits for tail to
  reach its start, rings the doorbell with the round's length (system-scope store) and waits for
  the host to clear it; every other writer past the end waits for the round to reopen, then
  reserves again. While waiting every writer re-reads gone and leaves (counted) when it is set;
  the wait bound (`wait_ns`, default 1 s) is the drainer's, not the writer's: a crossing writer
  that sees no answer within it sets gone itself.
- **Drainer** (host, a thread of the layer): polls the doorbell (adaptive: spins while a round
  was rung in the last millisecond, otherwise sleeps 200 us), copies the round's records into
  the **overflow queue** (below), clears the doorbell and reopens the round. If the overflow
  queue has no room it waits for the consumer: the backpressure reaches the GPU, which is what
  this mode asks for. If the consumer makes no progress for `wait_ns`, it sets gone (every
  writer drops at once, counted) and clears it when room returns.
- **The overflow queue:** a second single-producer single-consumer queue in the stream's area,
  produced only by the drainer and read by the same poll (`gpu_maps_c_stream_poll` and bpftime's
  consumer walk both queues; a batch flag marks overflow). The main queue, its single producer
  (the delivery thread) and its room rule are unchanged: overflow never touches `prod_pos`,
  `reserve` or the grant.
- **Partial rounds:** after an application synchronize, the drainer launches a one-block flush
  kernel on its own stream (as NVBit's `flush_channel`): it seals a non-empty round (head past
  the end by compare-and-swap), waits for tail to reach the seal, rings the doorbell and exits
  without waiting for the host. A flush kernel can wait for an SM while the application's
  blocks run but cannot deadlock: writers spin only on a sealed or full round, whose doorbell is
  already rung, and the host answers that without GPU work. At exit the same after the final
  pass; a writer still waiting when the word is closed at exit drops and is counted CLOSED.
- **Accounting:** new status words: OVERFLOW_RECORDS, OVERFLOW_ROUNDS, WAITS (writers that waited),
  WAIT_NS_MAX, DROP_GONE. In wait mode DROP_FULL should stay 0; ATTEMPTS = delivered + every drop
  word, as today.
- **Order:** records keep no global order across the fast path and the overflow (as today across
  buffers); the epoch in each entry's header tells the consumer which pass delivered it.
- **Unchanged without the mode:** the stream's block layout, its fingerprint and its device text
  are untouched; the overflow's control block, data and device function are separate, emitted
  only for wait-mode maps. So the 71 reference objects stay byte-identical (checked in step 5).

Rejected: letting the writers wait for the main buffer's switch and moving the switch and scan
to the CPU (the switch protocol's laps, rescans and late commits need atomics on the word
against concurrent writers and a scan of every slot; rebuilding them without kernels changes the
whole delivery, not one mode).

## Selection

Per map, at declaration: a map flag (`BPFTIME_RECSTREAM_F_WAIT`) for bpftime and a
`gpu_maps_c_stream_open` option for other hosts; the emitter and `gpu_maps_dev::record_output`
take the wait variant only for such a map. Maps without the flag: no change in the patched PTX
(the 71 reference objects stay byte-identical).

## Steps (each checked before the next)

1. W0: rules and predictions for every check below, before code.
2. W1 (gpu-maps): layout words, the overflow device function, the emitter's variant, the CUDA
   C form; PTX headers regenerated, the 71 reference objects unchanged.
3. W2 (gpu-maps): the drainer, the partial-round seal, exit, status words; the C option.
4. W3 (gpu-maps tests): a producer kernel writing 10x E records on a small stream: 0 dropped,
   every record once (contents checked); a consumer paused for 2 s: writers wait, then 0 dropped;
   a consumer that never reads: gone is set within wait_ns, every later writer drops at once, the
   whole kernel ends within wait_ns plus its normal time (asserted), DROP_GONE counted, the
   application's result right; a partial round after a synchronize and at exit delivered; the
   control (wait variant built with the doorbell handshake removed) is caught.
5. W4 (bpftime): the map flag, the emitter choice; suites; the 71 objects identical.
6. W5 (timed): block_sched on mul_mat_vec_q, every record, with a stream too small for a pass
   (forcing overflow), wait mode against drop mode; the rope_norm cells (no overflow) must cost
   the same as today. NVBit's mem_trace on mul_mat_vec_q (80 GB): 0 dropped, throughput against
   NVBit's channel.

## Decisions for the user

- D1 selection: a per-map flag (recommended) or one setting per process.
- D2 the wait bound: 1 s by default (recommended), configurable; 0 = never time out (not
  recommended: a stopped consumer would hang the application).
- D3 the drainer's polling: adaptive spin (recommended: low latency while overflowing, about one
  core then; idle otherwise) or always sleep 200 us (lower CPU, the GPU waits longer per round).

## Risks

- One device-memory head for every overflowing warp: contention measured in W5; if it dominates,
  a head per SM group is the next step.
- The doorbell handshake is new concurrent code on both sides; W3's control must catch a broken
  handshake before anything is timed.
- Discrete GPUs: the overflow writes cross PCIe; the mode then costs more per overflowing record
  (not measurable here).
