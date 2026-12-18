# The record stream's write: an inline register form, and lud under Neutrino (2026-12-18)

Plan `gpu/rs-plan-20261218` steps 3-5 (problems P1 and P3). Nothing changed in gpu-maps,
bpftime or Neutrino; the variants live in the NVBit tool (`inject_funcs.cu`, `bsx_exit_gmr`,
`bsx_exit_gmr0`).

## P1: the write under NVBit (rules `RULES-nw.md`)

The same protocol as `recstream.cu`'s emit (W1 hint, W2 acq_rel reservation, W3 weak stores,
W4 release commit; every attempt counted once), written inline with the record's two words in
registers (`gmr`), and the same without W1 (`gmr0`; the word itself counts closed and full).

SASS of the exit functions (NVBit's 24-register cap):

| Exit function | Instructions | LDL / STL | Calls |
|---|---:|---:|---:|
| `ch` (NVBit's channel; its push has none) | 296 | 7 / 7 | 1 (get_laneid) |
| `gm` (today: `record_output` + non-inlined emit) | 160 + 72 + 224 = 456 | 10 / 12 + 3 / 3 + 10 / 9 = 23 / 24 | 2 |
| `gmr` | 184 | 8 / 8 | 1 |
| `gmr0` | 160 | 8 / 8 | 1 |

mul_mat_vec_q generation, 16 tokens, -r 3, two passes (pass 2 in reverse order), t/s; every
storage 37,531,648 records, 0 dropped:

| Item | Pass 1 | Pass 2 |
|---|---:|---:|
| no tool | 61.41 | 61.73 |
| start/elapsed only, no storage | 9.17 | 9.15 |
| NVBit's channel | 8.33 | 8.39 |
| gpu-maps today | 6.45 | 6.52 |
| **gpu-maps, inline register write** | **8.27** | **8.29** |
| **the same without the hint** | **8.32** | **8.32** |

The gap to NVBit's channel is closed by writing the record inline from registers. The PTX hosts
(bpftime, Neutrino) emit the same structure (`record_output` in `emit/gpu_maps_emit.cpp`: the hint
inline, then a call of the non-inlined `__bpftime_recstream_emit`, which reads the word again and
loads the record from the caller's stack), so the same change applies to them; not built here.

## P3: block_sched on lud under Neutrino (rules `RULES-nl.md`)

One nsys run per storage (`lud-stock-nsys.txt`, `lud-port-nsys.txt`):

| Part | Neutrino's own storage | gpu-maps |
|---|---:|---:|
| first launches of the three probed kernels (Neutrino patches and compiles each module there) | 133.5 + 119.5 + 230.5 = 483 ms | 256.7 + 140.3 + 246.3 = 643 ms |
| lud_internal GPU time (127 launches) | 48.4 ms | 77.2 ms |
| the layer's scan kernels | - | 10.0 ms |
| lud's own timer (under nsys) | 691 ms | 732 ms |

- The largest part is spent around the first launches (+160 ms over the three here). Split later
  (`gpu/so-20261218`): about 66 ms is the stream's creation at the first launch (two large memsets,
  removed there), 10-13 ms per patcher process (our patcher code compiled and ctypes imported for
  every kernel, removed there), and 34 ms in the process that patches (ptxas 38 against 30 ms for
  the larger module, plus the emitter calls).
- The probe's write costs +29 ms of lud_internal's GPU time: the same write path as P1.
- lud waits with a blocking cudaMemcpy (83 ms in the gpu-maps run), the call that holds
  launches (`gpu/dq-20261218`); here every record was delivered either way.
