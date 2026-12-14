# launchlate on our maps, pairing moved to the CPU (2026-12-14)

Written before any build or run of this round. User 12-14: "那就按反过来的做法移植 launchlate
试试" (after: launchlate needs a CPU-written, GPU-read queue; the reverse is for the GPU to record
each start and the CPU to pair them).

## The two forms

gpu_ext's launchlate (`refs-untrusted/gpu_ext` 50a51ad, `revision-rq4/results-table1-warp-plt-575-03`;
copies in `src/*.gpu_ext.*`) measures, for one kernel, host launch to device start:
- host: a uprobe on the launch takes `bpf_ktime_get_ns() + clock_offset[0]` and appends it to a
  4,096-entry FIFO in a host-shared GPU map (1513, `launch_times`; `queue_state` 1513: write seq,
  read seq, underflows, overflows);
- device: thread (0,0,0) of block (0,0,0) at the kernel's entry takes the oldest queued timestamp,
  reads `globaltimer` and adds one to a 10-bin decade histogram (1503).

**ll-orig**: gpu_ext's program with two changes, both forced by the board, kept as a diff:
- the attach point. gpu_ext attaches at the binary's `cudaLaunchKernel@plt` (an x86-64 PLT finder)
  and filters arg 0 against the kernel's host stub (`host_target`, `bpf_get_func_ip`). Here the
  uprobe attaches at the stub itself, the LOCAL function `_Z9rope_norm...` (K_ROPEK) of
  `libggml-cuda.so.1.0.0` at file offset 0x3a7fd0 (its .text has vaddr = offset), so the filter
  and `host_target` go. Both forms use this attach point.
- the kernel name (ours, as gpu_ext-port).
The clock: gpu_ext's loader writes REALTIME - MONOTONIC into `clock_offset`, assuming globaltimer
is REALTIME. On this board it is not (`clk/gt`, 12-14: globaltimer = CLOCK_MONOTONIC - 40.83 s,
stable within the 35 us bracket; REALTIME is 1.79e18 ns away). Our loader writes the measured
globaltimer - CLOCK_MONOTONIC offset instead; the BPF text is unchanged by this.

**ll-port**: the same uprobe writes `bpf_ktime_get_ns() + offset` into a CPU ring buffer
(BPF_MAP_TYPE_RINGBUF); the device probe (same thread filter) writes one 8-B record (globaltimer)
into our record stream (1534, `max_entries` 1). The loader polls both every 10 ms and at exit
pairs the n-th device record with the n-th host timestamp (both in launch order: one stream, one
thread per launch), computes the same clamped difference and the same 10 bins.

**up-only**: the port's uprobe alone (no device program), the reference for the host half if
ll-orig cannot run here (decided now: then the comparison is ll-port against up-only and base).

## Clock offset

Measured 12-14 before any run (`clk/gtdrift`): globaltimer tracks CLOCK_MONOTONIC_RAW (gt - RAW
moved 0.6 us in 30 s) but not CLOCK_MONOTONIC, which systemd-timesyncd slews (gt - MONOTONIC moved
2.0 ms in 30 s, about 67 us/s). `bpf_ktime_get_ns` is steady_clock (MONOTONIC), so a fixed offset,
gpu_ext's design, would be wrong by milliseconds within one run on this board.
- Before each agent item, `clk/gtcal r` (a kernel spins writing globaltimer into mapped host
  memory; the CPU brackets 200 reads with CLOCK_MONOTONIC_RAW, the tightest kept) gives
  C = globaltimer - RAW; again after the item; both in the item's log (their difference is the
  reported uncertainty).
- The loader (both forms and up-only) writes `clock_offset[0] = (RAW - MONOTONIC)(now) + C` at
  start and at every 10 ms poll, so the uprobe's `bpf_ktime_get_ns() + clock_offset[0]` is
  globaltimer time within the slew of 10 ms (under 1 us). Same mechanism for both forms; the BPF
  text of ll-orig is unchanged by it.
- No claim of bin-exact agreement between forms (different processes, different launches).

## Runs

- Build R2 (`builds/r2-4cdabd4c6`, own passes, a module cache under `proto/ll`), as gpu_ext-port.
- llama-bench TinyLlama Q4_K_M `-r 5`, pp512 and tg128; `BPFTIME_MAP_GPU_THREAD_COUNT=524288`.
- Items per workload: `base`, `base-aa` (no agent), `up-only`, `ll-orig`, `ll-port`. One process
  each; pre-check (read alone), then passes l1 and l2, order shuffled per pass.

## Validity and gates

- rc 0, five samples, the build's own pass path.
- **Pairing gate (pre-check, per workload):** expected RoPE-K launches per process: pp 132
  (22 layers x 6 runs, warmup included), tg 14,102 (22 x 128 x 5 + 22 for the one-token warmup),
  from the 12-13 kernelretsnoop record counts. Host uprobe hits (orig: `queue_state[0]`; port and
  up-only: ring records) and device entries (orig: `queue_state[1]` plus the samples; port: stream
  records) must equal it.
- **If tg fails the gate** (graph replays: the host stub runs at capture, not per execution):
  decided now, every tg item (base and base-aa included) runs with `GGML_CUDA_DISABLE_GRAPHS=1`,
  written as an addendum before the timed passes; if tg still fails, tg is dropped and only pp is
  reported.
- If ll-orig fails to run or fails the gate on a workload where the port passes, it is reported
  as such, and up-only is the reference there.

## Reading and predictions

- Overhead = 1 - item t/s / base t/s, per pass; resolution |base - base-aa| per pass; "dearer /
  cheaper" only beyond resolution in both passes.
- Predictions: one device thread per launch and 22 launches per token, so up-only, ll-orig and
  ll-port are all within resolution of each other on both workloads, each within about 1% of base;
  the round's result is whether the restructured tool runs on our maps and gives the same pairing
  (counts) and a histogram in the same bins as ll-orig, not a speed-up.
- Latencies: on pp most samples in 10-100 us or above (a 512-token forward queues many kernels);
  on tg (if graphs are off) 1-100 us.

## Addendum A1 (12-14, after the first pre-check `llpre`, before any timed run)

The first pre-check (all ten items rc 0, five samples) found:
- **The uprobe never fired.** At the stub `_Z9rope_norm...` (0x3a7fd0) Gum attached, but no hit in
  any item: the stub is inlined at its call sites; the out-of-line copy only gives the launch its
  address (its `__cudaLaunchKernel` call passes that address as arg 0). Gum refuses the PLT entry
  `__cudaLaunchKernel@plt` of `libggml-cuda.so` (`GUM_ATTACH_WRONG_SIGNATURE`, debug run
  `dbg/funcip`; the agent kept the application running).
- **The device side is right:** ll-port delivered exactly the expected starts (pp 132, tg 14,102),
  so graph replays do not change the device count; ll-orig's device probe found the queue empty.
- `gtcal` ignored its `r` argument (it measured against MONOTONIC); fixed (`gtcal` is now
  `gtdrift`'s code: `r` selects MONOTONIC_RAW).
Changes, before any timed run:
- **Attach point:** `cudaLaunchKernel` in `libcudart.so.13.2.86` (vaddr = file offset 0x77ff8).
  `libggml-cuda.so` calls `__cudaLaunchKernel@plt`, a 20-B forwarder that tail-calls
  `cudaLaunchKernel` with arg 0 unchanged, so this is the function gpu_ext's PLT entry reaches.
- **ll-orig is gpu_ext's BPF text with only the kernel name changed** (`host_target` and the
  `bpf_get_func_ip` filter are back). Its loader computed `host_target` from the binary's PLT;
  ours, once a process named `llama-bench` maps both libraries, writes
  launch_vaddr = libcudart's base + 0x77ff8 and kernel_vaddr = libggml-cuda's base + 0x3a7fd0
  (both libraries load at vaddr 0 = file offset 0), so the filter's arithmetic is unchanged.
- ll-port and up-only carry the same `host_target` map and filter, verbatim.
- Launches before the loader finds the process are not counted (the filter's `valid` is 0): the
  pairing gate shows any. The gate stands as written.

## Addendum A2 (12-14, after pre-check `llpre2` and debug run `dbg/funcip2`, before any timed run)

`llpre2`: the loader found the process (about 1.1 s after its start) and wrote `host_target`, but
no host hit passed the filter in any item. `dbg/funcip2` (no filter, pp64): the uprobe fires on
every `cudaLaunchKernel` (1952 records), `bpf_get_func_ip` is cudaLaunchKernel's address, and
arg 0 takes 17 heap values (0xaaab...), not stub addresses. In CUDA 13 the stub passes the kernel
handle: `ldr x0, [x19, #832]` loads the stub's static `__handle` (libggml-cuda vaddr 0x3b80330).
gpu_ext's filter compares arg 0 with the stub's address (CUDA 12's `cudaLaunchKernel(stub, ...)`),
which never matches here. Change, in all three programs alike (ll-orig's diff now has it):
- `host_target` gains a fourth word `handle`; the loader writes kernel_vaddr = libggml-cuda's base
  + 0x3b80330 (the address of `__handle`), handle 0.
- The filter keeps gpu_ext's arithmetic for `expected` (now the address of `__handle`); while
  `handle` is 0 it reads 8 bytes at `expected` (`bpf_probe_read_user`) and, if non-zero, stores
  them in `handle`; it passes only `func == handle`. One read per launch until the handle is set
  (the first rope launch), none after.

## Addendum A3 (12-14, after pre-check `llpre3`, before any timed run)

`llpre3` (all ten rc 0): the filter now passes, and ll-orig and ll-port give the same histogram on
tg (bins 4-6: 3, 29, 12) and nearly the same on pp. But the pairing gate fails on **both**
workloads: host hits 44 per process (pp and tg; ll-orig `queue_state` 44 / 44, up-only and ll-port
44), device starts 132 (pp) and 14,102 (tg). This llama.cpp captures a CUDA graph on its first two
evaluations of each shape and then replays it without capturing again, pp included (the rules
assumed graphs only on tg). The 44 pairs are capture-time stamps against device starts, not
launch latencies.
Applying the rule (graphs off when the gate fails) to both workloads: every item, base and
base-aa included, runs with `GGML_CUDA_DISABLE_GRAPHS=1`, and the gate is checked again in a
pre-check `llpre4`. If a workload still fails it is dropped.
