# Where the fixed 4.27 ms per token goes (2026-12-16)

User 12-16 ("查那 4.27 ms 花在哪"). Rules `RULES-fix.md` (written before any run). block_sched on
the record stream, llama.cpp tg128, `mul_mat_vec_q`, graphs off, bpftime host, build
`pace-fix-wip` (= 3d79fc533), llama-bench `-r 5`, two passes. Measurement only. The 4.27 ms is the
intercept of `gpu/b1-bulk-20261214`'s fit (4.27 ms + 8.95 ns x records delivered per token).

## Ladder (added microseconds per token against no tool; the step's own price)

| Step | f1 | f2 | own price |
|---|---:|---:|---:|
| 1 empty probes (entry and exit return at once) | 494 | 595 | 0.49-0.60 ms |
| 2 + lane check (`bpf_get_lane_id`, helper 511) | 977 | 1,150 | 0.48-0.55 ms |
| 3 + start in the thread-local map, two global-timer reads, SM id (no write) | 2,449 | 2,530 | 1.38-1.47 ms |
| 4 + the record write and its delivery (all 766k records per token delivered) | 10,965 | 11,071 | 8.52-8.54 ms |

Resolution 0.17-0.33% (27-54 us per token). No register cap applied in any step. Counts: step 4
delivered every attempt (490,975,232 per run).

## Reading

- The probe without its write costs 2.45-2.53 ms per token: about a fifth entering the two probes
  on every thread, a fifth the lane-id helper call on every thread, the rest the timing work of the
  32nd lane (thread-local map, timers, SM id).
- The write and delivery cost 8.52-8.54 ms: at 8.95 ns per delivered record (6.86 ms), 1.66-1.68 ms
  of it does not grow with delivered records (every warp's reservation, the delivery passes).
- So the fit's 4.27 ms is the probe skeleton (2.5 ms, independent of the map) plus about 1.7 ms of
  the record stream's own fixed part; 2.45-2.53 + 1.66-1.68 = 4.1-4.2 ms.
- Two map-independent items are the probe framework's: entering the probe on every thread (Neutrino
  runs its probe only in the warp's first lane) and the lane id as a helper call instead of the
  `%laneid` register.
