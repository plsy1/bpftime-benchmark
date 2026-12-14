# Neutrino smoke test on Orin (2026-12-14)

Question left open by `gpu/coupling-20261214`: does stock Neutrino
(open-neutrino/neutrino 4a82cd2) run on this board at all? It decides whether
Neutrino can be the second host of the map model.

Answer: not as shipped. It builds and probes correctly after three small
patches (115 diff lines, `patches/`) and one workaround. Commands: `commands.sh`. With them, it probed
every rope_norm launch of a short llama.cpp run correctly, at a large cost:
every probed launch synchronizes, allocates and writes a file.

Working copy, venv and traces: `bpftime-gpu-work/proto/neut` (not in git; the
read-only clone stays untouched in `refs-untrusted/neutrino`). Not a
measurement round: single runs, no rules file; the numbers below are for
orientation only. Clocks at cpu5 1728000 and GPU 1020000000.

## What it took

| Step | Stock behaviour on Orin, CUDA 13.2 | Fix (smoke test only) |
|---|---|---|
| Header lookup | `build.py` searches `targets/x86_64-linux` and `targets/aarch64-linux`; CUDA 13 here has only `targets/sbsa-linux` (from `ls`; the build was not run without the patch) | add the path (`patch-build.diff`) |
| Shim compile | 13 redefinition errors: CUDA 13's `cuda.h` maps names such as `cuMemPrefetchAsync` to `_v2` by macro, and the generator emits both the plain name and the `_v2` symbol | generator skips a name whose macro target it also emits (`patch-parse.diff`) |
| Shim link | `cuLaunchKernel`'s wrapper calls `real_cuEventElapsedTime`, gone under the same renaming (every probed launch would fail at run time) | call `real_cuEventElapsedTime_v2` (`patch-cuda.diff`) |
| Real driver | build picks `/lib/aarch64-linux-gnu/libcuda.so.1`; the shim's own `dlopen` of that path matches the preload's `libcuda.so.1` redirect and gets the shim back: `drv` segfaults (run once without `--driver`, `logs/run-nodrv.log`) | workaround, no patch: `--driver` through a symlink named `libnvdrv-real.so` |
| cudart programs | `cudaMallocManaged: initialization error`: cudart (static or shared) resolves the driver through `cuGetProcAddress`, which the shim does not export | forwarding `cuGetProcAddress`/`_v2` that hands back the shim's hooks for the eleven intercepted functions (`patch-cuda.diff`, ~40 lines). Caveat: cudart also asks for the per-thread-default-stream `cuLaunchKernel` (flags 2) and gets the legacy hook |

Also found: on this setup (Python 3.12) the built-in `gmem_bytes` tool
compiles without its init (the compiled probe has no `before` for the
`before=True` probe that zeroes the counters, `logs/*.probe.toml`; cause not
traced), so its counters start from whatever the registers held (every thread
reported 16,776,652 / 16,776,640 instead of 12 / 0). Restoring the init by hand
(`gmem_fixed.toml`) gives the right counts.

## Results

| Program | Probe | Launches probed | Result |
|---|---|---:|---|
| `drv` (driver API only, `app/drv.c`) | gmem_bytes, stock | 5 / 5 | runs; counts wrong (missing init) |
| `drv` | `gmem_fixed.toml` | 5 / 5 | every one of 1,048,576 threads: 12 bytes global, 0 async (2 loads + 1 store of 4 B: correct) |
| `vadd` (cudart, `app/vadd.cu`) | either, before the `cuGetProcAddress` patch | 0 | app fails at its first cudart call |
| `vadd` | `gmem_fixed.toml`, after the patch | 5 / 5 | runs, probed (cudart loads through `cuLibraryLoadData` / `cuLibraryGetKernel`) |
| llama-bench tg16, tinyllama Q4_K_M, graphs off, `-k rope_norm` | `gmem_fixed.toml` | 748 / 748 (two rope_norm variants, 374 each = 22 layers × 17 tokens incl. warm-up) | runs; per launch 1,024 (Q) and 128 (K) active threads with 20 bytes each, the rest 0 |

Cost on llama.cpp, wall clock: tg16 took 256.7-257.3 ms without Neutrino
(three invocations, 62.2-62.3 t/s) and 448.3 ms with it (one invocation,
35.7 t/s). The timed 16 tokens hold 704 probed launches (two rope_norm variants,
44 launches per token), so about 0.27 ms per probed launch around a 0.011 ms
kernel. Neutrino's own event log accounts less per launch (median prologue
0.001 / 0.029 ms and epilogue 0.157 / 0.097 ms for the two variants; the file
write is outside it); each variant's first launch, in the untimed warm-up, took
about 250 ms (Python, cuobjdump, ptxas). Graph launches are not hooked
(llama.cpp uses graphs by default), so graphs were off in both.

## What this means for the second host

- Neutrino runs here, so the second-host plan is not blocked by the platform;
  the three patches are CUDA 13 fixes rather than Orin ones (the
  cuGetProcAddress one is needed by every cudart program here; whether older
  cudart versions need it too was not checked).
- Its storage model is what the coupling inventory read: per-launch buffers,
  sync, copy and a file per launch. On llama.cpp that is about 0.27 ms per
  probed launch against an 11 µs kernel, which is the cost our record stream
  and maps are built to avoid.
- Not covered: graphs on, `cuLaunchKernelEx`, cuBLAS kernels (Neutrino sends
  cuBLAS to the real driver by design), many probed kernels at once (each
  first launch runs Python, cuobjdump and ptxas).

License note: the Neutrino checkout has no LICENSE file; its `setup.py`
classifies it as MIT. `patches/` holds diffs against its source (115 lines).
