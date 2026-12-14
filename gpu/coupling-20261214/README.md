# Coupling inventory: can the GPU map model be hosted outside bpftime? (2026-12-14)

Code reading only: nothing was built, run or measured. bpftime at
`proto/map-model-70f7bc1f` 4cdabd4c6 (R2). Neutrino at open-neutrino/neutrino
4a82cd2 (cloned read-only into `refs-untrusted/neutrino`). Two readers did the
first pass; the claims the verdict rests on were re-checked by grep (marked
"checked").

Question (from the 12-14 paper framing): is the map model a storage layer that
another GPU instrumentation tool could host, with bpftime only its first host?
Neutrino is the candidate second host.

## Verdict

The device half is separable as is: the PTX emitters and device functions are
plain PTX with no bpftime dependency. The CPU half, where each map's read
contract lives (1533's table, claim/seal and mirror; 1534's area and drain; the
status words), is written as bpftime segment objects and is the bulk of the
extraction: no other host brings these, the layer has to ship them in a
plain-memory form. The probe front end that finds map calls is llvmbpf-specific;
a host with its own probe language writes its own (for Neutrino, simpler, since
map operations would be explicit in its DSL). Hosting on Neutrino is feasible
but not small: besides our extraction, Neutrino's launch wrapper must be
rewritten for always-on use, because today it synchronizes, allocates, copies
back and writes a file on every probed launch. Untested: whether stock Neutrino
runs on this board at all (see the last section but one).

| Part | Lines (approx.) | Class | Why |
|---|---:|---|---|
| PTX emitters (1531 shard add, 1532 inline slot, 1533 inline probe + calls, 1534 inline refusal + emit, 1530 area / by-value) | ~400 | generic | Plain PTX from a key register, a result register and a descriptor; map bases are immediates (`imm64(d.base)`, `nv_thread_local_routing.cpp:992`, checked) |
| Device functions and layouts (`devhash.cu`, `recstream.cu`, `recstream_reader.cu`, `gpu_devhash_layout.h`, `gpu_recstream_layout.h`) | ~1,840 | generic | Include only `cstdint` and the layout headers |
| Delivery and agent logic (1531/1532/1533 deliveries incl. S7, 1534 blocks, scan, drain incl. R2) | ~2,200 | seam, with bpftime residue | Hook side goes through `probed_launch_activity.hpp` (152 lines, includes only std and `cuda.h`, checked) plus a descriptor list. But both files include `bpftime_shm_internal.hpp` (checked): `nv_gpu_model_maps.cpp` uses `shm_holder` (1608), owner-pid status words with `kill(pid,0)` (1630-1633) and segment-manager buffers (85-86); `nv_gpu_record_stream_agent.cpp` notifies consumers through `shm_holder` (392). 1533's claim/seal uses OFD locks on the segment file. These go with the CPU-side objects below |
| Recognizers that find map calls in llvmbpf's PTX (`{ // callseq`, `_bpf_helper_ext_NNNN`, `%SPL` frame, bpftime probe names) | ~1,750 | deep | Keyed to llvmbpf's output (`nv_thread_local_routing.cpp:1310-1329, 1530-1542`, checked); a host with its own probe language needs its own front end |
| Trampoline fallback (non-constant fd: `map_info[1024]` by fd, eBPF helper ABI) | ~260 | deep | bpftime trampoline |
| CPU-side map objects in the boost segment, bpf() create and lookup, `poll_gpu_stream` | ~2,600 | deep | `memory.construct<...>` in `map_handler.cpp:1712-1722` and `bytes_vec` on the segment manager (`nv_gpu_model_maps.cpp:85-86`), both checked; the value buffers themselves are plain memory |
| Descriptor builder (`create_map_basic_info`, `get_gpu_map_*`) | ~210 | deep glue | Reads handler_manager; a host supplies its own registry |

The four interfaces a host must provide to the seam:

1. `descriptors`: fd → type, device base, geometry, before patching (device
   copies of 1533/1534 must exist before routing).
2. `on_app_sync`: called from the host's hooks on the application's sync calls
   (bpftime: five Frida hooks).
3. `agent_launch` bypass: the host's launch hook passes the layer's own kernels
   straight through (S10).
4. `live_header(fd, key)`: for 1533's patch-time constant keys (S5).

## The recent optimizations

| Moves with the layer | Host re-provides |
|---|---|
| S1 (1532 inline), S3 (1530 by value: emitter moves, its recognizer is llvmbpf-specific), S5 (needs `live_header`), S6, S7, R2 | S2 const gate word (probe on/off), S10 launch bypass (hook side), L1 PTX version merge, L2 load-time kernel check, L3 module cache, R1b register cap |

The host-side ones are module-assembly and hook behaviour, not map logic; a
host that recompiles PTX (Neutrino does, with ptxas) would want L3 and R1b too.

## Neutrino as the second host

What it is (checked where marked):

- Hooks: an `LD_PRELOAD` `dlopen` redirect plus a generated libcuda shim;
  hand-written hooks for module load (stash the image only), function lookup,
  and `cuLaunchKernel`. No hooks on stream/context/event sync or on exit; these
  pass through (`parse.py:39-44`, checked). `cuLaunchKernelEx` and
  `cuGetProcAddress` are on the modified list but have no live body.
- Probes: a Python DSL or TOML with verbatim PTX; positions are kernel entry,
  kernel exit (before every `ret`) or any PTX line by substring. Per-thread
  registers are shared by all probes of a kernel, so entry→exit state in
  registers (our 1530 by-value idea) already exists there.
- Patching: at the first launch of each kernel, fork+exec Python, cuobjdump,
  prune to one entry, string rewrite, ptxas, load as a new one-entry module
  (`probe/cuda.py:765-769`, checked).
- Storage: per-launch buffers sized from the grid, passed as extra `.param`s;
  every launch does `cuMemAlloc` + memset, an event sync before and after the
  kernel, a blocking DtoH copy, a file write and free
  (`cuda.c:557, 584, 591, 620`, checked). No bounds check on a map's cap.

Where our layer plugs in:

| Need | Neutrino today | Work |
|---|---|---|
| Emit our probe PTX | Inline PTX in TOML is passed through | Small: prepend our device functions and declarations to each one-entry module (`cuda.py:769`); bases as immediates fit its per-kernel patching |
| Front end | Its DSL has no map operations | New: map ops in the DSL calling our emitters (simpler than our llvmbpf recognizers: the ops are explicit) |
| Map memory once per process | Per-launch alloc per map | Small to medium: a host-owned map kind |
| `on_app_sync` | No sync hooks | Small: add the sync functions to the modified list and write wrappers |
| Exit delivery | No exit hook | Small |
| Always-on | Sync + alloc + copy + file per launch | Rewrite of the launch wrapper (`cuda.c:314-719`, ~400 lines C) |
| `agent_launch` bypass | Every `cuLaunchKernel` goes through the wrapper | Small |

Our side needs the extraction: the ~4,400 generic and seam lines behind the four
interfaces, CPU-side objects as plain memory instead of segment objects, and a
read API that is not `bpf()`.

Rough size (from the line counts, not a plan): Neutrino side ~400 lines
rewritten (launch wrapper) and a few hundred new (DSL ops, sync/exit hooks,
host-owned maps). Our side is the larger unknown: the four interfaces are small,
but the CPU-side objects (~2,600 lines today, in the segment) need a
plain-memory form and a read API; how much of that code carries over is not
estimated here.

## Things that may bite on this board (inferred, not tested)

- Neutrino's build looks for headers only under `targets/x86_64-linux` and
  `targets/aarch64-linux`; CUDA 13.2 here has `targets/sbsa-linux`.
- Its `dlopen` redirect matches any path containing `libcuda.so.1`; on this
  board the real driver's name also contains it, so the shim's own load of the
  real driver may be redirected to itself. Workaround: pass the driver through
  a symlink without that substring.
- Graph launches are passed through unprobed (llama.cpp uses graphs by
  default; compare `gpu/ll-port-20261214`).
- Whether CUDA 13 cudart reaches the driver through `cuGetProcAddress` (not
  exported by the shim) and so bypasses the hooks is not checked.

## Not read

Bodies of `devhash.cu`, `recstream.cu`, `recstream_reader.cu`; the 1534 consume
path (`nv_gpu_record_stream_agent.cpp:255-417`); the 1533 delivery outside S7;
`choose_companion`; the body of `prepare_record_streams`; `nv_module_cache` and
`nv_reg_cap` internals; the late-attach path. Neutrino: HIP side, tool
callbacks, most of its README. Line counts for the recognizer/emitter split are
from function boundaries and approximate.
