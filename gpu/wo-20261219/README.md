# Wait mode: the overflow call out of the writer's frame (2026-12-19)

Rules before any change: `RULES-wo.md` (with an addendum after the checks, before timing).
Code: `gpu-maps.diff` (device/gpu_maps.cuh only). Runner: `run_wo.sh` (as gpu/ww-20261219's,
four cells). Data: `out/wo.tsv`, `out/wo-pass{1,2}.log`.

## Change

`record_output_wait_words` copied the record into `uint64_t rec[N]` and passed its address to
`__gpu_maps_recwait_put` (already `__noinline__`). The array sat in the writer's own frame, so
every record paid for a 16-byte-aligned frame and more saved registers, overflow or not. The copy
and the call now live in `wait_overflow_words<N>` (`__noinline__`, the words passed by value in a
struct); the writer keeps no array. `record_output_words`, `emit_words`, the protocol and every
host's PTX are unchanged.

## Checks

| check | result |
|---|---|
| K1 recwait suite, 4-word records (`k1/k1-summary.log`) | overflow, slow, stall, gone, partial, drop, words, wwords, ptx, unpub PASS; control CAUGHT |
| K1, 36-word records (`k1/k1-36w.log`) | overflow, slow, unpub, wwords PASS |
| K2 `bsx_exit_gm` SASS | identical (184 instructions) |
| K3 `bsx_exit_gmw` SASS (`sass-bsx_exit_gmw-{before,after}.txt`) | 208 -> 200 instructions; stack-alignment LOP3 gone; frame 0x40 -> 0x30 (gm 0x28); STL 13 -> 11, LDL 12 -> 11 (gm 8 and 8). **Not met as written** (rule: STL at most gm + 2; it is gm + 3). Registers stored: gmw 11, gm 9 (R11 and R0, the convergence-barrier copy) |
| K4 bpftime | not built: it does not compile device/gpu_maps.cuh |

## Timing

NVBit block_sched, E 8,947,848 (BSX_MIN_ENTRIES=16777216, BSX_MAX_MB=1024), two passes of 3, the
second reversed; clocks fixed (cpu5 1,728,000, GPU 1,020,000,000) before every unit. Every run:
all records delivered, 0 dropped, 0 through the overflow (hotspot 29,584,000; lud 5,527,040;
FAISS IVF 1,703,936; generation 98,807,808). `gone` is 1 in every wait-mode run, as in
gpu/ww-20261219 and gpu/fin-20261219 (the stream retired at exit).

| cell (median of 6) | drop (gm) | wait (gmw) | wait over drop | before this change (gpu/ww-20261219) |
|---|---:|---:|---:|---:|
| hotspot, region ms | 6,154.5 | 6,355.4 | +3.3% (passes +4.1, +2.7) | +5.8% (6,156 / 6,511) |
| lud, region ms | 1,249.2 | 1,273.3 | +1.9% (+2.0, +1.9) | +2.1% |
| FAISS IVF, region ms | 1,361.7 | 1,373.4 | +0.9% (+1.0, +0.8) | +1.1% |
| generation, t/s | 8.28 | 8.07 | -2.6% (-2.5, -2.5) | -3.7% |

Prediction (gmw within 2% of gm everywhere) missed on hotspot (+3.3%) and generation (-2.6%).

## Verdict

**Not kept by the rule as written**: K3 missed by one store instruction and hotspot is +3.3%
against the 3% limit. The change still removes most of hotspot's extra cost (wait mode 156 ms
faster, 6,511 -> 6,355 ms, with drop mode unchanged at 6,156) and helps every cell.
Decision: kept (user 12-19: "保留").

## Next (written, not built): `ARGUMENT-reserve.md`

The reserve (W2) as `atom.acquire` instead of `atom.acq_rel`: one MEMBAR.ALL.GPU + ERRBAR fewer
per record in every host. The reuse chain needs only its acquire half; no reader relies on its
release half; a release sequence continues through any atomic RMW (PTX ISA 9.2 8.9.2, 8.9.4).
