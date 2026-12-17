# Record stream: wait-when-full mode, built and checked (2026-12-17)

gpu-maps 345c06a (plsy1/gpu-maps, local). Plan and its measurements: gpu/wait-plan-20261217.
Rules written before the code: `RULES-wait.md` (with amendment 1, below).

## Result

| Check | Result |
|---|---|
| 32x the stream's size (1,048,576 records, E 32,768), consumer polling | every record delivered once, contents checked, 0 dropped; 650-700 thousand through the overflow |
| The same with 36-word records (mem_trace's size) | every word of every record right, 0 dropped |
| Consumer paused 0.5 s | 0 dropped, writers waited (the longest launch 0.53 s) |
| Consumer paused 2 s / never polling | dropped after the 1 s bound, counted (attempts = delivered + drops), the longest launch 1.02 s |
| A partial round | delivered 300 ms after the synchronize, before the exit |
| The mode off | drops as before (97% of the same producer's records) |
| Control: the doorbell ring removed | caught |
| Shipped PTX of maps without the mode | unchanged (git diff empty) |

`tests/`: each case's output (`summary.txt`, `summary-w36.txt`).

NVBit's mem_trace on mul_mat_vec_q, 16 tokens (278 million records of 288 bytes, about 80 GB;
one run each, untimed indications):

| Storage | t/s | Records delivered | Dropped |
|---|---:|---:|---:|
| NVBit's channel (waits when full) | 0.183 | 278,475,776 | 0 |
| gpu-maps, drop mode | 0.182 | 263,585,789 | 14,889,987 (5.3%) |
| gpu-maps, wait mode | 0.177 | 278,475,776 | 0 |

In wait mode 14.9 million records (5.3%) went through the overflow in 1,051 rounds; writers
waited 232,047 times. All three are bound by the receiving thread's per-record work.

**The full checksum differs from the channel's, the address-free one does not** (4 tokens,
`runs/c4-*`): the wait mode gives the same checksum in two runs (2c75ad9b46db8b4f), and the
checksum over (launch, CTA, opcode) and the sum of the first address's high 32 bits equal the
channel's (7d0f7fafb88f6698, 72,442,880). Only the addresses' low bits differ: the mode's extra
device allocation shifts llama.cpp's later buffers. (On rope_norm, where the stream needs no
overflow, every mode gives the channel's full checksum, e8950a55cf0cea21.)

## What the build ran into

- **Rule T2 as written was wrong:** it paused the consumer 2 s, longer than the decided 1 s
  bound, and expected no drops; the run did what the bound says (`tests/first-slow-2s-run.txt`).
  Amendment 1 split it into 0.5 s (no drops) and 2 s (dropped after the bound); both pass.
- **Under NVBit the drainer must make no CUDA call:** while the application's synchronize
  waited for a kernel whose writers waited for the drainer, the drainer's other CUDA calls
  waited too: an asynchronous copy's issue 9.6 s, a kernel launch 9.5 s (the cause inside
  NVBit not looked into; marking the thread as NVBit's tool thread did not help; NVBit's own
  mem_trace receiving thread makes no CUDA call either). So the drainer only
  touches pinned memory; partial rounds are flushed by a kernel launched from the application's
  thread after its synchronizes (and at exit), and the device counters are read at exit.
- **Progress means either queue:** the first runs on NVBit dropped 14.9 million records. The
  first guess was the consumer test (only the overflow queue's progress counted, while the
  consumer was busy with the main queue); that was changed (progress on either queue counts,
  the poll walks the overflow queue first) but the drops stayed until the drainer stopped
  making CUDA calls (above), which was the cause. The change is kept: it is right on its own.
- The test's own counter in managed memory crashed once the layer launched its own kernels at
  any time (this board has no concurrent managed access); it is in device memory now.

## Not done

- bpftime: the map flag, the emitter's wait variant for PTX hosts, the routing; then the 71
  reference objects and the suites.
- No timed comparison yet (these are single runs).
