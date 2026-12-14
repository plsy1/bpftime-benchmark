# Where the record stream drops at high volume (2026-12-14)

Written before any run of this round. User 12-14: "查记录流丢弃", after the Neutrino baseline
(`gpu/neutrino-baseline-20261214`): our block_sched port on mul_mat_vec_q, tg128, dropped 52% of
its records as stream-full (`DROP_FULL`, at reservation; enqueued = consumed) at E 8,947,848,
about 766k records per token (12 MB), and cost 31.6-31.9%. Diagnosis only: no code change.

## What the code says (R2, `nv_gpu_record_stream_agent.cpp`)

- Two device buffers of E slots; producers reserve in the open one; a record that finds it full
  counts DROP_FULL. A pass (own delivery thread, own stream) runs the switch kernel and, when the
  room rule grants (`queue - used - reserve >= E`, queue = 2E entries, in the shared segment),
  seals the open buffer and scans it into pinned staging; the consume step then copies every
  record, one by one, into the queue in the shared segment and publishes it.
- Pass timing: every 5 ms while records move, but never sooner than 4 x the last pass's CPU work
  (`due_ns` guard: launch plus consume time of that pass).
- The loader (`srec/pt_loader_srec`) drains the queue (10 ms poll, per-record checks).

## Hypotheses

- H1 delivery CPU: the consume step's per-record copy makes a pass's CPU work grow with the
  records it moves; with the 4x guard, the time between passes grows with E, so the open buffer
  fills before the next seal whatever E is. Predicts: llama-bench's delivery thread near one
  core; passes per second falling as E grows; the drop fraction not falling with E above about
  1M.
- H2 consumer: the loader drains slower than the producers fill, the queue stays full, passes
  cannot seal (no grant). Predicts: the loader process near one core; few passes that move
  records; drops grow when the loader is slowed.
- H3 GPU: the pass's kernels wait behind the application's kernels (shared hardware queues).
  Predicts: neither CPU near one core; long gaps between a pass's launch and its completion.
- The three can combine; the runs below separate them by CPU profile and by E.

## Runs

- Build R2 (`builds/r2-4cdabd4c6`), object `nb/bpf/bs-mmvq.bpf.o`, the same environment as
  `nb/run_nb.sh` port items, llama-bench tg128 `-r 2`, graphs off. Untimed (one run each, t/s
  noted for orientation).
- E ladder: 32,768 (default), 262,144, 1,048,576, 4,194,304, and the cap (MIN 67,108,864, MAX_MB
  1024: 8,947,848). Read per run: attempts, enqueued, DROP_FULL, DELIVERIES (passes),
  HELD_PASSES, t/s, the loader's polls.
- Profile: at 262,144 and at the cap, `perf record -a -F 199 -g` over 20 s of the timed part
  (perf from `/usr/lib/linux-tools/6.8.0-1020-nvidia-tegra/perf`); read CPU share per process and
  thread, and the top symbols of the delivery thread and of the loader.
- If H3 stays open: one nsys run (`-t cuda`) at the cap for pass kernel launch-to-end times.

## Reading

Which hypothesis the profile and the ladder support, stated with the numbers; a fix is a later
round's (decided with the user).

## Addendum A1 (before the profile is read; the ladder already ran)

- `perf record -a` is refused here (`perf_event_paranoid` 2) and the profiled runs ended before
  the 25 s delay anyway. The profile instead: per-thread CPU time of llama-bench and the loader from
  `/proc/<pid>/task/*/stat` sampled every 0.5 s, and `perf record -e cpu-clock:u -p <pid> -g`
  (user space only, allowed at 2) on llama-bench and on the loader from 3 s after llama-bench
  starts, for 8 s. Same two sizes (262,144 and the cap).
- A1 run 1 caught the start-up (the PTX passes' regex in llama-bench), not the generation: the
  8 s window began 3 s after llama-bench started. A1 run 2: per-thread CPU sampled every 0.5 s
  for the whole run (time series), and user-space perf on llama-bench for its whole life; the
  generation phase is read from the series (after the patching thread goes quiet) and from perf
  `--time` on the same span.
