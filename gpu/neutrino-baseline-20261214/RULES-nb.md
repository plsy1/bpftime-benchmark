# Neutrino as a baseline: block_sched on llama.cpp (2026-12-14)

Written before any build or run of this round. User 12-14: "Neutrino 基线对比", on the offer
to compare the same kind of tool written for stock Neutrino and for our maps.

## What is compared

- **Neutrino's block_sched** (`neutrino/tools/block_sched.py`, its own built-in tool, run by name,
  so without its per-launch Python callback): at kernel entry lane 0 of each warp keeps
  `%clock64` in a register; at kernel exit it writes one 16-B record {start, elapsed, smid} per
  warp into a per-launch warp map; after every probed launch Neutrino syncs, copies the map back
  and writes one file. Neutrino as patched in `gpu/neutrino-smoke-20261214` (three CUDA 13
  patches, `--driver` through the symlink). Compiled form checked to keep its entry probe.
- **Our port** (`pt_bs.bpf.c`): kprobe at kernel entry, lane 0 (`bpf_get_lane_id`, helper 511)
  stores `bpf_get_globaltimer` in a thread-local map (1530); kretprobe at exit, lane 0 builds the
  same 16-B record {start, elapsed, smid (helper 509)} and emits it into a record stream (1534).
  Differences kept as they are, part of each system: Neutrino reads `%clock64` (SM cycles) inline,
  we read the globaltimer (ns) and the lane and SM ids through bpftime's helper calls; Neutrino
  keeps every launch's records in files, we deliver them to the loader (`srec/pt_loader_srec`,
  10 ms poll) and count them. Record-stream size: large enough that nothing is dropped
  (see Cells; R2 makes the size free).
- Build: R2 (`builds/r2-4cdabd4c6`), its own pass libraries, a module cache under `proto/nb`.

## Cells

- Kernels (one probed kernel per item, both systems): `K_ROPEK` (rope_norm, the half variant)
  and `K_MMVQ` (the Q4_K `mul_mat_vec_q` of `tools/pt_common.h`). Neutrino: `-k` with the full
  mangled name; ours: the same name in the SEC strings.
- Workloads: llama-bench TinyLlama Q4_K_M `-r 5`, pp512 and tg128; `K_MMVQ` only on tg128 (pp
  uses mul_mat_q). `GGML_CUDA_DISABLE_GRAPHS=1` for every item, base included (Neutrino does not
  hook graph launches).
- Items per pass: pp: base, base-aa, neut-ropek, port-ropek; tg: base, base-aa, neut-ropek,
  port-ropek, neut-mmvq, port-mmvq. One process each; order shuffled per pass (seed = label).
  Pre-check (read alone; `-r 1`, every item once), then passes n1 and n2 (`-r 5`).
- Record-stream size for every port item: `BPFTIME_GPU_REC_MIN_ENTRIES=4194304`
  (`BPFTIME_GPU_REC_MAX_MB=1024`), checked against the pre-check's drops.

## Validity

- llama-bench rc 0 with five samples; clocks fixed before every item (as `run_gx.sh`); traces
  and caches of each Neutrino item under its own directory, removed after its counts are read.
- Neutrino: result files = probed launches; every file's records = grid size times warps per
  block; start > 0, elapsed > 0, smid below the device's SM count in every record of a sample of
  files (first, middle, last of each item).
- Ours: delivered records + drops = launches times warps per launch, drops 0; launches counted
  from Neutrino's files of the same workload and kernel (the pre-check checks the two systems see
  the same launch count per run).
- An item that fails these is reported, not used.

## Reading

- Overhead = 1 - (item t/s) / (base t/s) per pass, base of the same pass; resolution = |base -
  base-aa| relative, per workload. Neutrino vs ours: the difference of their overheads, "beyond
  resolution" when larger than the resolution in both passes.
- Per probed launch: (item time - base time) / probed launches per timed sample.

## Predictions

- neut-ropek tg: about 0.27 ms per probed launch (the smoke test), 22 launches per token, so
  about 6 ms per token on about 16 ms: tg about 25-35% slower. pp: few launches per test (22 per
  ubatch), under 1%.
- port-ropek: around the kernelretsnoop port's cost plus an entry probe: tg 0.5-2%, pp under 1%.
- neut-mmvq tg: per-launch cost as rope or larger (more warps to copy and write); more launches
  per token than rope (number from the pre-check), so a large slowdown, over 50%.
- port-mmvq tg: the hot kernel; 5-20%.
- Records equal in count between the two systems for the same workload and kernel.

## Addendum A1 (12-14, after the pre-check `pre`, before any timed pass)

- `pre` showed two problems, neither a result: every Neutrino item stopped at once ("Can not
  create NEUTRINO_TRACEDIR": the runner did not create the trace parent; fixed, `mkdir -p`), and
  port-mmvq dropped 47.3M of 98.8M records at 4,194,304 entries (records per run: about 49M,
  16 B each, about 0.8 GB per llama-bench run).
- port-mmvq runs at the largest stream the size limit allows (`BPFTIME_GPU_REC_MIN_ENTRIES=67108864`,
  `BPFTIME_GPU_REC_MAX_MB=1024`); port-ropek stays at 4,194,304. A second pre-check `pre2` (all
  items, `-r 1`) is read alone before the timed passes.
- If port-mmvq still drops in `pre2`, it is reported with its drop rate and not compared as equal
  output; that is a finding about the record stream at this volume, not fixed in this round.
- Neutrino's mmvq trace is about the same volume in files (about 0.8 GB per run, removed after
  counting); disk has 227 GB free.

## Addendum A2 (12-14, after `pre2`, before any timed pass)

- `pre2`: ropek valid on both systems with equal records (pp 720,896, tg 90,816; Neutrino 44 and
  2,838 launch files). neut-mmvq probed nothing: llama.cpp asks for the mmvq kernel's CUfunction
  (cuKernelGetFunction), stock Neutrino then moves its binary's key from the CUkernel to the
  CUfunction, and cudart's launches by the CUkernel handle find no binary and run unprobed. Fourth
  Neutrino patch: keep both keys (`binmap_copy_key` in cuda.c, `patch-cuda.diff`).
- port-mmvq still drops in `pre2` (42.9M of 98.8M): the stream was sized to E 8,947,848 (a
  429 MB block), and the loader spent 74 s polling in a 67 s run. Per A1 it is reported with its
  drop rate and not compared as equal output.
- A third pre-check `pre3` runs tg:neut-mmvq and tg:neut-ropek (`-r 1`) on the patched Neutrino,
  read alone before the timed passes.
