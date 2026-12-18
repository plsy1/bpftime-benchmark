# Pre-waiting in a host: Neutrino (rules, 2026-12-18)

Follows `gpu/pw-20261218`. Written before any run of the change.

## The change

- gpu-maps C API: `gpu_maps_c_prewait_stream(stream)` (wait the stream; the host passes
  CU_STREAM_LEGACY or CU_STREAM_PER_THREAD for the synchronous copy API),
  `gpu_maps_c_prewait_context()`, `gpu_maps_c_prewait_async_copy(host_dst, stream)` (waits the
  stream only when host_dst is pageable, the case that holds launches). Each does nothing while
  no record stream is open in the process; counts of each kind are reported with the stream's
  records and drops.
- Neutrino (a copy of the ported tree, `neut-pw`): cudart reaches the driver through
  cuGetProcAddress, so the shim hands back wrappers for the calls that hold launches (from the
  microbenchmark and gdb: cuMemcpy, cuMemcpyDtoH_v2, cuMemcpyHtoD_v2, cuMemcpy2D_v2,
  cuMemcpy2DUnaligned_v2, cuMemcpy3D_v2, cuMemcpyDtoHAsync_v2, cuMemcpyAsync with a pageable
  host destination, cuMemFree_v2 (non-null), cuMemFreeHost), legacy and per-thread forms. Each
  wrapper calls the gpu-maps function, then the real call.

## Checks before timing

- gpu-maps tests as before (recwait cases); bpftime does not use the new functions (no rebuild).
- pw microbenchmark under Neutrino with a stream open is not needed: the timing items show it.

## Items (Neutrino block_sched on gpu-maps, drop mode, the settings of the 12-18 rounds)

hot (hotspot 1024, 1000 iterations), bp (backprop), fivf (FAISS IVF), ludi (lud 2048), and
llama.cpp tg on mul_mat_vec_q (no blocking copies expected: checks that nothing changes).
Before = the current tree `neut`; after = `neut-pw`. Two passes, the two variants interleaved.

## Rules

- Kept if, in both passes:
  1. hot: drops fall by at least 10x against before, and records + drops is the same total
     (within 0.1%) as before;
  2. bp, fivf: drops do not rise; records + drops the same total (within 0.1%);
  3. ludi and tg: records, drops and time unchanged (time within 3%);
  4. no item's wall time worse than before by more than 3% (hot, bp, fivf may get faster);
  5. the pre-wait counts show which calls fired; zero on tg is expected.
- Expectations (not rules): hot's 25-29 M drops of 29.6 M records fall to near zero (the stall
  was the cause); bp and fivf lose fewer; others unchanged.

## Addendum: NVBit and bpftime (written after the user kept the Neutrino change; after one
## untimed NVBit smoke run of each variant on hotspot, before any other run)

- gpu-maps: the pre-waits move to the delivery layer (`prewait_*` in `deliver`, active once a
  record stream block is made in the process); the C API forwards to them.
- NVBit (`gm_host.hpp`, shared by bsx, mtx, icx): on entry of the same calls the callback
  pre-waits as the tool's own call. Before = the tool builds of this afternoon (kept in
  `nvbit-before/`), after = rebuilt.
- bpftime: Frida replacements of the same 18 driver functions (`nv_attach_prewait_hooks`).
  Before = `builds/so-wip` (the same code as HEAD for the device side), after = `pw-wip`.
- Checks before timing (bpftime): the 71 reference probe objects' patched PTX identical to
  so-wip (the change touches no PTX); suites as before (the known nv-attach failure only).
- Items: NVBit bsx (gm, stream 16 M entries as the 12-18 round) and bpftime kernelretsnoop port
  (record stream) on hotspot, bp, fivf, ludi; same rules as above (drops of the stalled cells
  fall by 10x, totals equal, others unchanged, no item slower by more than 3%).
