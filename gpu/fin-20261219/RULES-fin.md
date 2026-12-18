# Final timed round: record tools on three hosts, final builds (2026-12-19)

User 12-19 "开始跑". Purpose: timed numbers on the final builds for the paper's pending boxes
(the 80 GB trace, the waiting section, Table 4) and the record tools across workloads. Written
before the pre-check and the timed passes.

Builds (all gpu_maps 60ee023 code, 1793a26 docs): bpftime frozen `builds/sc-wip` (pre-waits,
warp-copy scan); gpu-maps `builds/gm-dev` (Neutrino shim `proto/neut-pw`, NVBit tools in
`proto/nvbit/build-tools`, which load gm-dev's libraries); Neutrino's own storage
`proto/neut-stock`; NVBit's own channel = each tool's `orig` mode. Runners: `../mw/nv_one.sh`,
`../mw/neu_one.sh`, `../mw/bpf_one.sh` (GPU_BUILD=sc-wip), `../waitb`-style llama.cpp runner
for bpftime's block_sched, `../nvbit/run_tool.sh` for the 80 GB trace.

Items (variants: base = no tool; empty = the host's tool with no storage call (NVBit);
own = the host's own storage; gm = gpu-maps drop mode; gmw = gpu-maps wait-when-full):

| host, tool | cells | variants |
|---|---|---|
| NVBit block_sched (bsx) | hot, ludi, fivf, bp, tgm | base, empty, orig, gm (E 16,777,216), gmw |
| NVBit mem_trace (mtx) | hots, luds | empty, orig, gm (E 262,144), gmw |
| NVBit mem_trace, 80 GB | tg 16 tokens on mul_mat_vec_q, -r 3 | empty, orig, gm, gmw (run_t5.sh) |
| Neutrino block_sched | hot, ludi, fivf, bp, tgm, ftb | base, stock, port (E 16,777,216) |
| bpftime kernelretsnoop | csg, ftb (1527 can be made there) | base, orig (1527), port (1534) |
| bpftime kernelretsnoop | hot, ludi, fivf, bp (1527 cannot be made) | base, port |
| bpftime block_sched | tg 16 tokens on mul_mat_vec_q | full (E 67 M), small drop (E 262,144), small wait (E 262,144) |

Not timed: NVBit on training (10 steps take 312-319 s under NVBit with either storage, its
launch interception: gpu/cov-20261218); program_progress (billions of records).

Procedure: pre-check = one run per item, counts read (records, drops, attempts) and compared
with the earlier rounds' counts. Timed: 3 samples per item per pass, two passes, the second in
reverse order; clocks checked before every sample (cpu5 1728000, GPU 1020000000); GPU lock;
module caches warm (a first, discarded run per cell). Metric: the program's own timer
(Region-ms / Time consumed / MB-METRIC), llama-bench avg t/s for tgm and tg, process wall time
for ftb. Per item the median of 6 samples; overhead against base; storage against storage on
the same host.

Predictions (from earlier rounds on older builds):
- NVBit bsx: gm within 5% of orig on tgm (8.25 against 8.30 t/s at 12-18); gm faster than orig on
  hot and lud; gmw within 5% of gm when nothing would drop.
- NVBit mtx 80 GB: gm drops a few % (5.3% at 12-18); gmw delivers all, within 5% of orig
  (0.177 against 0.183 t/s at 12-17); the warp-copy scan should help gm and gmw (288-B records).
- Neutrino block_sched: port faster than stock everywhere; on lud port below stock (570 against
  610 ms at 12-18).
- bpftime: port no slower than orig on csg and ftb; hot about 1,894 ms (gpu/sc-20261219);
  bpftime tg: small wait delivers every record, within 5% of full.
Every item that ran before must give the same counts; any drop in gm or port items outside
the 80 GB trace and the small-E bpftime item is reported as a finding.
bpftime krs: E default (16,777,216, lowered to the 1 GB byte cap), segment 1 GB (2 GB on ftb).

## Addendum after the pre-check (before the timed passes)

- Pre-check (pass 0, `out/fin-0.log`): every item ran; counts as in the earlier rounds (hot
  29,584,000; lud 5,527,040; FAISS IVF 1,703,936; backprop 524,280; tgm 98,807,808; bpftime tg
  13,021,184; 80 GB trace 802,665,472). Drops only where the stream is small by design: NVBit mtx
  gm on luds (E 262,144) 277,168; the 80 GB trace gm 16,253,869 (2.0%); bpftime tg drop (E 262,144).
- bpftime on ftb was killed by the OOM killer with a 2 GB segment (the segment is committed:
  shmem-rss 2 GB + the finetune's 3.1 GB). ftb now runs with a 1 GB segment and E 1,048,576 for
  both bpftime items (30,976 records, as Neutrino); base, orig and port alike.
- backprop prints no timer: process wall time (NVBit, Neutrino) and the victim's client_ms
  (bpftime), as ftb.

## Addendum 2 after the timed passes (before the supplementary run)

- Found in the logs after passes 1 and 2: `run_fin.sh` gave the stream size (BSX_MIN_ENTRIES
  16,777,216, BSX_MAX_MB 1024) only to NVBit block_sched `gm`, not to `gmw`; `gmw` ran with the
  tool's default E 32,768 (every record delivered, 1.2 M (lud) to 21 M (tgm) of them through the
  overflow path). So the prediction "gmw within 5% of gm when nothing would drop" was not tested
  by passes 1-2; their gmw rows stay as a separate result, "small stream, wait mode".
- Supplementary run (`run_supp.sh`, passes 3 and 4, the second reversed, 3 samples each):
  NVBit block_sched on hot, ludi, fivf, bp, tgm, variants `gm` (as in passes 1-2, the same-pass
  control) and `gmwL` (mode gmw with the same size settings as gm). Rule unchanged: gmwL within
  5% of gm (bp is read with 0.1 s wall resolution and only checked for counts).
