# Record stream wait-when-full mode in bpftime (2026-12-17)

bpftime 3198c12ed (gpu_maps submodule at gpu-maps 76782e6). The mode itself: gpu/wait-20261217.

## Result

| Check | Result |
|---|---|
| The 71 reference objects' patched PTX (no map uses the flag) | identical to gm2-wip, 71 of 71 |
| Suites | record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 130 of 131 (the known `[ptx-failure]`), as before |
| New routing test (`[recstream-routing]`, the wait variant: emit, the overflow on -ENOSPC and on a full hint, `recwait_ptx.h` once before the first function, ptxas accepts the module; without the flag no overflow text) | passes, 7 of 7 routing tests |

block_sched on llama.cpp generation (mul_mat_vec_q, every warp one record; 16 tokens, `-r 1`,
graphs off; one untimed run each, `runs/`):

| Stream | Records delivered | Dropped | Through the overflow | t/s |
|---|---:|---:|---:|---:|
| E 67,108,864, no flag (reference) | 13,021,184 | 0 | - | 37.8 |
| E 262,144, no flag | 12,548,096 | 473,088 (3.6%) | - | 38.5 |
| E 262,144, wait flag | 13,021,184 | 0 | 473,088 | 38.5 |

In wait mode the overflow took exactly the records the small stream dropped without it (473,048
at the full hint, 40 that the stream refused after its hint; 3 rounds, writers waited 550 times),
and the counts add up: the stream's 12,548,136 attempts plus the 473,048 sent at the hint are
the 13,021,184 attempts of the reference. rope_norm with the flag (no overflow needed): 11,968
records (704 per token), 60.7 t/s.

## How

- Map flag `nv_gpu_record_stream_map_impl::F_WAIT` (1 << 30), e.g.
  `__uint(map_flags, 1u << 30)` (`pt_bs_wait.bpf.c`); the creating process sizes and formats the
  overflow area (`BPFTIME_GPU_REC_WAIT_ROUND_MB` 4, `BPFTIME_GPU_REC_WAIT_MS` 1000).
- At patch time `bpf_attach_ctx::rec_wait_ctl(fd)` gives the routing the channel; the emitter's
  wait variant and `recwait_ptx.h` go into the module. `MapBasicInfo` is unchanged (the
  trampoline reads it from constant memory with a fixed layout).
- Overflow status words: lookups of `STATUS_KEY_BASE + 0x100 + w`; the loader writes them to
  `rec.json` ("wait").

`check.sh` (build, freeze, dumps, suites), `out-check.log`, `run_e2e.sh`, `e2e_all.sh`.
