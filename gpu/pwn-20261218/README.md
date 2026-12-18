# Pre-waits in a host (Neutrino), and without a host change (2026-12-18)

Follows `gpu/pw-20261218` (waiting first with a call that does not hold launches, then making
the blocking call, removes the hold). Rules `RULES-pwn.md` and `RULES-pws.md`, written before
the runs.

## The change

- gpu-maps C API (`capi/gpu_maps_stream_c.cpp`, `gpu_maps_c.h`): `gpu_maps_c_prewait_stream`,
  `gpu_maps_c_prewait_context`, `gpu_maps_c_prewait_async_copy` (waits only when the host
  destination is pageable), `gpu_maps_c_prewait_counts`. Each does nothing while no record stream
  is open in the process.
- Neutrino (`neutrino-prewait.diff`, 70 lines added, in a copy of the ported tree): cudart gets
  the driver's entry points through cuGetProcAddress; the shim hands back a wrapper when the
  query returns the real driver's function of one of 17 names (synchronous copies in legacy and
  per-thread forms, cuMemcpyDtoHAsync and cuMemcpyAsync in both forms, cuMemFreeHost), and its
  existing cuMemFree hook pre-waits on the context. Which driver functions cudart uses was
  checked with gdb on the pw microbenchmark (cudaMemcpy -> cuMemcpyDtoH_v2/HtoD_v2,
  cudaMemcpyDefault -> cuMemcpy, cudaMemcpy2D -> cuMemcpy2DUnaligned_v2, cudaMemcpyAsync D2H ->
  cuMemcpyDtoHAsync_v2, cudaFree -> cuMemFree_v2, cudaFreeHost -> cuMemFreeHost).

## Neutrino block_sched on gpu-maps (drop mode), before (`neut`) and after (`neut-pw`)

Two passes, 3 runs of each variant per pass, interleaved; the order flips on pass 2.

| Item | Records delivered / dropped, before | After | Time, before (pass 1 / 2) | After (pass 1 / 2) | Pre-waits after (stream, context, async) |
|---|---|---|---:|---:|---|
| hotspot | 4,194,304 / **25,389,696** | **29,584,000 / 0** | 2,016.8 / 1,999.6 ms | 2,080.1 / 2,066.5 ms (+3.1% / +3.3%) | 1, 3, 0 |
| backprop | 524,280 / 0 | 524,280 / 0 | 1.5 s wall | 1.5 s wall | 6, 6, 0 |
| FAISS IVF | 1,703,936 / 0 | 1,703,936 / 0 | 1,064.3 / 1,063.1 ms | 1,077.2 / 1,067.1 ms (+1.2% / +0.4%; one run 1,094.8) | 0, 2,075, 73 |
| lud 2048 | 4,194,304 / 1,332,736 | 4,194,304 / 1,332,736 | 559.2 / 543.4 ms | 554.2 / 543.9 ms | 1, 1, 0 |
| llama.cpp tg, mul_mat_vec_q | 98,807,808 / 0 | 98,807,808 / 0 | 38.68 / 38.76 t/s | 38.66 / 38.71 t/s | 0, 8, 0 |

Same records + drops before and after in every run. lud's drops are the stream's capacity
(E = 4,194,304), the same with and without the change: not the stall.

### By the rules

1. hotspot: drops 25.4 M -> 0 in every run: **met**.
2. backprop, FAISS: no drops either way, same totals: **met**.
3. lud and tg: records, drops and time unchanged: **met**.
4. No item slower than 3%: **not met** for hotspot (+3.1% and +3.3%). The time is the delivery of
   the 25.4 M records that were dropped before: under nsys (one run each, `hot-*-kernels.csv`)
   the layer's kernels took 9.8 ms of GPU time before (4 scans, 5 switches) and 72.1 ms after
   (182 scans, 183 switches), +62 ms, the size of the region's difference (+63 ms); the pre-waits
   themselves are four calls.
5. Counts: as listed; zero stream pre-waits on tg (llama.cpp uses asynchronous copies into pinned
   memory), 8 context pre-waits (its frees at set-up and exit).

## Without a host change (`RULES-pws.md`, pw microbenchmark, `S.txt`)

- **Plain LD_PRELOAD** (`ld_try.c`, interposing cuMemcpyDtoH_v2 and cuGetProcAddress_v2): 0 hits
  in every mode, both runs. cudart opens the driver itself and resolves its entry points from
  that handle, so symbol interposition never sees its calls.
- **A CUPTI driver-API callback** (`cupti_pw.c`): loaded with LD_PRELOAD, subscribing before the
  driver is initialized succeeds but no callback ever arrives (all modes still hold launches,
  1,530-1,541 ms); after cuInit, cuptiSubscribe returns CUPTI_ERROR_INSUFFICIENT_PRIVILEGES (35).
  As a driver injection library (`CUDA_INJECTION64_PATH`, `cupti_inj.c`) it subscribes without
  error, but again no callback arrives, not even with whole domains enabled
  (`cupti_dbg_inj.c`). nsys (its own CUPTI) does get API callbacks on this board; why the
  toolkit's CUPTI (13.2.86) does not was not found.
- The routes left for no host change are the ones Neutrino itself uses (replacing libcuda, or
  overriding dlopen with a preload library) or patching the driver's functions in memory; each
  collides with a host that does the same (Neutrino does the first two).

So, on this board, the pre-waits need a few lines in each host (Neutrino: the diff above).

## Decision

Kept (user 12-18: "保留，再接另两个"), rule 4 not met as written (hotspot +3.1/+3.3%, the
delivery of the records that were dropped before). Next: the same pre-waits in NVBit and bpftime.

## NVBit and bpftime (addendum of `RULES-pwn.md`)

- gpu-maps eeb01a8: the pre-waits move to the delivery layer (`deliver`, `prewait_*`), active
  once a record stream block is made; the C API forwards to them.
- NVBit (`nvbit-prewait.diff`, the shared host glue of bsx, mtx and icx; each tool passes the
  call's parameters): on entry of the same calls the callback pre-waits as the tool's own call.
- bpftime 23556f547: Frida replacements of the same 18 driver functions
  (`nv_attach_prewait_hooks`); 71 of 71 reference probe objects' patched PTX identical to
  so-wip (`dump-compare.txt`); suites as before, the known nv-attach failure only
  (`suites.txt`).

NVBit bsx (gm, stream 16 M entries) and bpftime kernelretsnoop port (record stream), two
passes, 3 runs of each variant per pass, interleaved (`q1.log`, `q2.log`):

| Host, item | Delivered / dropped, before | After | Time, before (pass 1 / 2) | After | Process wall time, before / after |
|---|---|---|---:|---:|---|
| NVBit hotspot | 8,947,848 / **20,636,152** | **29,584,000 / 0** | 6,102 / 6,063 ms | 6,140 / 6,165 ms (+0.6% / +1.7%) | 7.5-7.6 / 7.5-7.6 s |
| NVBit backprop | 524,280 / 0 | the same | | | 1.6-1.7 / 1.6-1.7 s |
| NVBit FAISS IVF | 1,703,936 / 0 | the same | 1,363.6 / 1,363.1 ms | 1,364.2 / 1,368.2 ms (+0.0% / +0.4%) | 3.2-3.3 / 3.2 s |
| NVBit lud | 5,527,040 / 0 | the same | 1,241.9 / 1,246.4 ms | 1,258.7 / 1,261.0 ms (+1.4% / +1.2%) | 1.6 / 1.4-1.5 s |
| bpftime hotspot | 5,368,709 / **24,215,291** | **29,584,000 / 0** | 1,778.7 / 1,782.8 ms | 1,954.1 / 1,958.8 ms (+9.9% / +9.9%) | 12.5-12.9 / 12.7-12.8 s |
| bpftime backprop | 524,280 / 0 | the same | | | 10.4-10.6 / 10.4-10.5 s |
| bpftime FAISS IVF | 1,703,936 / 0 | the same | 1,167.5 / 1,163.5 ms | 1,171.6 / 1,171.6 ms (+0.4% / +0.7%) | 13.7-14.4 / 13.7-14.0 s |
| bpftime lud | 5,368,709 / **158,331** | **5,527,040 / 0** | 380.2 / 380.3 ms | 412.3 / 412.7 ms (+8.4% / +8.5%) | 10.1-10.2 / 10.0-10.1 s |

Records + drops are the same before and after in every run.

By the rules: drops of the stalled items fall to zero (met); totals equal (met); unchanged items
unchanged (met). The time rule (at most 3%) is met on NVBit (at most +1.7%) and on bpftime's
FAISS (+0.7%), **not met on bpftime hotspot (+9.9%) and lud (+8.4%)**. Before the change the
delivery hardly ran inside the timed region: lud's whole run made 3 delivery passes and hotspot's
7 (the stream filled while the application waited in its copy, the rest was dropped or delivered
after the region), against 60 and 294 passes after, which run beside the application's kernels.
The process's wall time did not grow (lud 10.1-10.2 s -> 10.0-10.1 s, hotspot 12.5-12.9 s ->
12.7-12.8 s). The region's growth is the delivery now running while the application runs, plus
the scanning of the records that were dropped before; the pre-waits themselves cost no more than
FAISS shows (+0.4% to +0.7%, with 2,075 context pre-waits on Neutrino's count).

Kept (user 12-18: "保留并推送") for NVBit and bpftime too, the 3% time rule not met as written for
bpftime hotspot (+9.9%) and lud (+8.4%); see above for why.
