# The record stream's set-up time under Neutrino (2026-12-18)

User 12-18: "那160毫秒，你想办法处理一下" (lud under Neutrino: the gpu-maps form +160 ms over the
first launches, `gpu/nw-20261218`). Rules `RULES-so.md` (written after the diagnosis, before the
change). gpu-maps 72c7774 (local); Neutrino host patch (our copy, `neutrino-cuda.py.diff`,
`neutrino-gpumaps.py`).

## Where the time went (strace of lud under Neutrino, `st-*.txt`)

| Part | Neutrino's own | gpu-maps | Difference |
|---|---:|---:|---:|
| lud start to the first patcher (the stream created at the first launch) | 121 ms | 187 ms | +66 ms |
| patcher 1 and 2 (kernels not probed) | 135, 134 ms | 145, 147 ms | +10, +13 ms |
| patcher 3 (patches and compiles lud_internal) | 257 ms | 291 ms | +34 ms (ptxas 38 against 30 ms) |

- The stream's creation alone (`so.c`, E 4,194,304, S 16): 70 ms, of which CUDA calls 19 ms;
  perf: two memsets (the host area in the C interface, the pinned staging in the delivery) and
  their page faults about half of the process's samples.
- Each patcher process: our ~200 lines make the script (run as `__main__`, never cached) compile
  in 18.5 against 11.5 ms, and it imported ctypes (about 4 ms) for every kernel.

## Change

1. gpu-maps: the C interface's host area from an anonymous private mapping (zero-filled by the
   kernel, mmap(2); pages on first touch) instead of aligned_alloc plus memset; the delivery's
   pinned staging not cleared (every staging word the host reads in a pass is written first by
   that pass's kernels: the header by the switch kernel's thread 0, the counter rows by its
   threads 1-64, the tags of slots 0..n-1 by the scan; nothing is read from a pass whose kernels
   did not complete). Creation 70.0-70.8 -> 18.0-18.2 ms (3 runs each).
2. Neutrino host patch: the gpu-maps helpers moved to `neutrino/probe/gpumaps.py`, imported only
   when a probe uses one of its maps (cached bytecode; no ctypes for other kernels).

## Checks

- gpu-maps wait-mode tests: overflow, slow, stall, gone, partial, drop, ptx, unpub PASS; the
  control caught.
- The patcher change, every map path once (llama.cpp tg128 on rope_norm, `paths/`; references
  from the X4-X7 rounds): stream (block_sched, lud above, 5,527,040 records); sum array
  (`count_sum`, `NEUTRINO_GPUMAPS_SUM`): 90,816 as before; per-thread array (`count_perthread`,
  `NEUTRINO_GPUMAPS_PERTHREAD=1048576`): sum 90,816, 32 threads of 2,838, as before; hash
  (`count_hash`, `NEUTRINO_GPUMAPS_HASH=64`): 5 keys, sum 90,816, as before; keyed sum
  (gmem_bytes on lud): 2,829,844,480 bytes, as the multi-program round.
- bpftime with the submodule at 72c7774 (`build_check.log`): 71 reference objects byte-identical
  to the build before (host code only); record stream 27/27, other GPU 81/81, no device 1/1,
  nv_attach 132/133 (the known failure).

## lud -s 2048, block_sched under Neutrino (3 runs per item and pass, median, lud's timer)

Stream large enough for every record (E 16,777,216; `nl-q*.log`), 5,527,040 records, 0 dropped:

| Item | Pass 1 | Pass 2 |
|---|---:|---:|
| Neutrino's own storage | 608 ms | 611 ms |
| gpu-maps before | 851 | 856 |
| new libraries, old patcher | 587 | 587 |
| **both changes** | **572** | **570** |

At E 4,194,304 (`nl-p*.log`; 1,332,736 of 5,527,040 records dropped in every gpu-maps item, the
blocking-copy stall of `gpu/dq-20261218`): before 640 / 679, libraries 570 / 572, both 559 / 559,
Neutrino's own 608 / 614 (lossless).

The multi-program round (`gpu/mw-20261218`) asked for E 16,777,216 too (granted 8,947,848 under the
1 GB cap; its check `n0-ludi-bs-portL`: 5,527,040 records, 0 dropped), so its "lossless" holds.
It measured the same "before" form at 698-738 ms against today's 851-856 ms; the difference is not
explained (same libraries, same patcher, same E).

gpu-maps now runs lud faster than Neutrino's own storage, lossless. The +34 ms of the patching
patcher (the larger module) is left to the inline record write (plan problems P1/P3).
