
# CUDA eBPF Attachment Implementation (bpftime-nv-attach)

This module provides CUDA attachment support for bpftime, allowing eBPF programs to be injected into and executed within CUDA kernels. It enables dynamic instrumentation, tracing, and modification of GPU code execution without requiring application recompilation or restarts.

## How It Works

The CUDA attachment implementation works through several mechanisms:

1. **CUDA API Interception**:
   - Uses Frida-gum to hook key CUDA runtime functions including `__cudaRegisterFatBinary`, `__cudaRegisterFunction`, `__cudaRegisterFatBinaryEnd`, and `cudaLaunchKernel`
   - Intercepts the binary data before it's passed to the CUDA driver

2. **PTX Code Transformation**:
   - Extracts PTX code from CUDA fat binaries
   - Patches the PTX by inserting instrumentation code at specific locations
   - Converts eBPF programs to PTX using LLVM-based transformations
   - Recompiles the modified PTX back to a binary format using NVCC

3. **Register Protection**:
   - Implements sophisticated register saving/restoration mechanisms
   - Ensures that the original kernel behavior is preserved
   - Handles various PTX register types and patterns

4. **Memory and Data Sharing**:
   - Sets up shared memory between host and device
   - Creates communication channels for passing data between eBPF and CUDA
   - Handles map information for eBPF maps

5. **Attachment Types**:
   - **Memory Capture**: Intercepts memory operations (load/store)
   - **Function Probes**: Executes at the beginning of CUDA kernel functions
   - **Return Probes**: Executes before kernel functions return

## Building

### Prerequisites

- CUDA Toolkit (tested with 12.6, other versions may also work)
- Frida-gum library
- LLVM for eBPF compilation
- C++20 compatible compiler
- CMake 3.10+
- spdlog

### Build Steps

```bash
# Clone the repository if you haven't already
git clone https://github.com/eunomia-bpf/bpftime.git
cd bpftime

# Create and enter build directory
mkdir -p build && cd build

# Configure with CMake
cmake -B build \
  -DBPFTIME_ENABLE_CUDA_ATTACH=1 \
  -DBPFTIME_CUDA_ROOT=/usr/local/cuda-12.6  # Specify your CUDA installation path

# Build
make -j$(nproc) -C build
```

### CMake Options

- `BPFTIME_ENABLE_CUDA_ATTACH`: Enable CUDA attachment support (default: OFF)
- `BPFTIME_CUDA_ROOT`: Path to CUDA installation (required if CUDA_PATH environment variable isn't set)
- `BPFTIME_ENABLE_GDRCOPY`: Enable optional GDRCopy support for faster host-side GPU map reads (default: OFF). Requires GDRCopy user library (`libgdrapi.so`) and the `gdrdrv` kernel module.

## Implementation Details

### PTX Transformation

The module transforms eBPF instructions into PTX code by:

1. Generating an initial PTX representation using LLVM
2. Adding register guards to preserve register state
3. Filtering unnecessary headers and sections
4. Wrapping with trampoline code for proper execution

### Communication Channel

Communication between CPU and GPU happens through:

1. A shared memory pointer (`constData`)
2. Map information structures in constant memory
3. Synchronization mechanisms for safe access

### Memory Capture

Memory operation interception works by:

1. Finding load/store operations in PTX using regex patterns
2. Injecting calls to custom functions before these operations
3. Passing memory addresses and data to the eBPF program

## Debugging

For debugging purposes, the code can:

- Dump PTX code to `/tmp` directories
- Print detailed logs about the patching process
- Show information about register usage and state

## Limitations

- Currently only supports specific CUDA version formats
- Requires a compatible NVCC version for recompilation
- May have performance overhead for complex kernels
- Limited to features supported by both eBPF and PTX

## Further Development

Future improvements planned for this module:

- Support for more CUDA versions and features
- Performance optimizations for reduced overhead
- Additional attachment points and capabilities
- Better integration with the bpftime ecosystem

## Configuration Reference

This section collects **all** GPU-related macro definitions, CMake options, compile-time macros, and runtime environment variables in one place.

### CMake Build Options

These options are passed to CMake at configure time (e.g., `-DBPFTIME_ENABLE_CUDA_ATTACH=ON`).

| Option | Default | Description |
|--------|---------|-------------|
| `BPFTIME_ENABLE_CUDA_ATTACH` | `OFF` | Enable the CUDA attachment pipeline. Required to build and use any GPU eBPF features. |
| `BPFTIME_CUDA_ROOT` | _(required if `CUDA_PATH` unset)_ | Absolute path to the CUDA installation root (e.g., `/usr/local/cuda-12.6`). **Required** when `BPFTIME_ENABLE_CUDA_ATTACH=ON` if the `CUDA_PATH` environment variable is not set. |
| `BPFTIME_ENABLE_GDRCOPY` | `OFF` | Enable optional [GDRCopy](https://github.com/NVIDIA/gdrcopy) support for faster host-side reads from GPU maps. Requires the GDRCopy user library (`libgdrapi.so`) and the `gdrdrv` kernel module. Falls back to `cuMemcpyDtoH` automatically if unavailable at runtime. |

**Example – minimal CUDA build:**

```bash
cmake -S . -B build \
  -DBPFTIME_ENABLE_CUDA_ATTACH=ON \
  -DBPFTIME_CUDA_ROOT=/usr/local/cuda-12.6
cmake --build build -j$(nproc)
```

**Example – with GDRCopy:**

```bash
cmake -S . -B build \
  -DBPFTIME_ENABLE_CUDA_ATTACH=ON \
  -DBPFTIME_CUDA_ROOT=/usr/local/cuda-12.6 \
  -DBPFTIME_ENABLE_GDRCOPY=ON
cmake --build build -j$(nproc)
```

---

### Compile-time Preprocessor Macros

These macros are automatically set by CMake when the corresponding option is enabled.  They guard GPU-specific code paths throughout the runtime.

| Macro | Set by | Description |
|-------|--------|-------------|
| `BPFTIME_ENABLE_CUDA_ATTACH` | `-DBPFTIME_ENABLE_CUDA_ATTACH=ON` | Guards all CUDA-specific code in the runtime, agent, syscall-server, daemon, and tools. |
| `BPFTIME_ENABLE_GDRCOPY` | `-DBPFTIME_ENABLE_GDRCOPY=ON` | Guards GDRCopy acceleration code paths in `runtime/src/bpf_map/gpu/nv_gpu_gdrcopy.cpp`. |
| `BPFTIME_HAVE_GDRAPI_H` | Auto-detected (presence of `<gdrapi.h>`) | Set automatically when the GDRCopy header is found during compilation. Enables native `gdr_t`/`gdr_mh_t` type usage instead of the bundled stub declarations. |

---

### Runtime Environment Variables

These variables are read at process startup (no rebuild required).

#### GPU Map & Thread Count

| Variable | Default | Description |
|----------|---------|-------------|
| `BPFTIME_MAP_GPU_THREAD_COUNT` | _(auto from map attributes)_ | Override the maximum GPU thread count for all GPU maps (e.g., `BPF_MAP_TYPE_PERGPUTD_ARRAY_MAP`, ringbuf maps). Useful when the auto-computed value is too large and causes shared-memory allocation failures. Example: `BPFTIME_MAP_GPU_THREAD_COUNT=8192`. |

#### CUDA Compilation & Architecture

| Variable | Default | Description |
|----------|---------|-------------|
| `BPFTIME_SM_ARCH` | _(auto-detected via `cuCtxGetDevice`)_ | Override the CUDA SM (streaming-multiprocessor) architecture string used when recompiling patched PTX with `nvcc` (e.g., `sm_80`, `sm_90`). Useful when auto-detection fails or when cross-compiling for a different GPU. |
| `BPFTIME_CUDA_ROOT` | _(from CMake `-DBPFTIME_CUDA_ROOT`)_ | When set as a shell environment variable, points `nvcc`/`cuobjdump` invocations at a specific CUDA installation directory at runtime. This is used by build scripts and the PTX recompilation path; it does **not** override the value baked in by CMake – set it if invoking bpftime tools outside of the normal CMake-built binary (e.g., in wrapper scripts). |

#### PTX Pass Pipeline

| Variable | Default | Description |
|----------|---------|-------------|
| `BPFTIME_PTXPASS_LIBRARIES` | _(bundled default paths)_ | Colon-separated list of PTX-pass shared library (`.so`) paths. When set, overrides the default bundled pass executables. Example: `BPFTIME_PTXPASS_LIBRARIES=/path/to/libptxpass_kprobe.so:/path/to/libptxpass_kretprobe.so`. |
| `BPFTIME_PTX_COMPILER_LIB` | _(bundled default path)_ | Path to the PTX compiler shared library (`libnv_attach_impl_ptx_compiler.so`). When set to a non-empty value, it fully overrides the default bundled path; unset or empty keeps the default. Use it together with `BPFTIME_PTXPASS_LIBRARIES` when the build-time absolute paths are not valid at runtime (for example, relocated or containerized deployments). |
| `BPFTIME_CUDA_MODULE_CACHE` | _(on)_ | `0` turns off the disk cache of compiled patched modules (see "CUDA module cache" below). |
| `BPFTIME_CUDA_MODULE_CACHE_DIR` | `$XDG_CACHE_HOME/bpftime/cuda-modules`, else `~/.cache/bpftime/cuda-modules` | Directory of the module cache. It must belong to the user and be closed to group and others, or the cache is not used. |
| `BPFTIME_CUDA_MODULE_CACHE_MAX_MB` | `1024` | Cap on the cache's entries; a new entry that would pass it is not stored (no eviction). |
| `BPFTIME_CUDA_REG_CAP` | _(on)_ | `0` turns off the register budget of probed kernels (see "Register budget of probed kernels" below). |

#### Internal Variables (for reference only)

The following variables are set **internally** by the bpftime runtime and are documented here for completeness. They are not intended to be set by end users.

| Variable | Description |
|----------|-------------|
| `PTX_ATTACH_POINT` | Set by the runtime when invoking an external PTX pass process to indicate the current attachment point being processed (`kprobe`, `kretprobe`, `memcapture`). |

#### GDRCopy Tuning (host-side GPU map reads)

| Variable | Default | Description |
|----------|---------|-------------|
| `BPFTIME_GPU_ARRAY_GDRCOPY` | `0` | Set to `1` to enable GDRCopy for host-side lookup of GPU array maps. Has no effect if `BPFTIME_ENABLE_GDRCOPY` was not set at build time, or if GDRCopy is unavailable at runtime (falls back to `cuMemcpyDtoH` silently). |
| `BPFTIME_GPU_ARRAY_GDRCOPY_MAX_PER_KEY_BYTES` | `4096` | Skip GDRCopy and fall back to `cuMemcpyDtoH` when the per-key copy size exceeds this threshold (bytes). Set to `0` to disable the threshold (always use GDRCopy when enabled). |

---

### Quick Reference

```bash
# Build with all GPU features
cmake -S . -B build \
  -DBPFTIME_ENABLE_CUDA_ATTACH=ON \
  -DBPFTIME_CUDA_ROOT=/usr/local/cuda-12.6 \
  -DBPFTIME_ENABLE_GDRCOPY=ON

# Run with overrides at runtime
BPFTIME_MAP_GPU_THREAD_COUNT=8192 \
BPFTIME_SM_ARCH=sm_80 \
BPFTIME_GPU_ARRAY_GDRCOPY=1 \
BPFTIME_GPU_ARRAY_GDRCOPY_MAX_PER_KEY_BYTES=8192 \
LD_PRELOAD=build/runtime/syscall-server/libbpftime-syscall-server.so \
  ./my_cuda_probe
```

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### CUDA Attach: Load-Time Substitution

cudart (shared or static) loads each fatbin it registered with the driver's
`cuLibraryLoadData` (the image is the fatbin wrapper, with
`CU_LIBRARY_BINARY_IS_PRESERVED`), lazily at first use, or at its
initialization for a fatbin with `__managed__` variables, and then asks for
kernels, variables and managed variables by name. The agent hooks that call
(`replace_hook_once`; static cudart reaches it too, since it finds driver
functions with `cuGetProcAddress`) and loads, for a fatbin with probed kernels,
the patched image in its place (`nv_attach_impl::load_library_with_probes`):
PTX extracted with cuobjdump, every probe's pass applied (`hack_fatbin`), the
patched PTX for the highest virtual architecture the device runs compiled with
nvPTXCompiler, then `constData` and `map_info` written with
`cuLibraryGetGlobal` in the current context (cudart loads before it has one:
then in the device's primary context, retained for the process, which cudart
uses too). The process has one module per fatbin: launches by stub address, by
CUDA 13 kernel handle, through graphs and from static cudart all run the patched
kernels, and `cudaMemcpy{To,From}Symbol`, `cudaGetSymbolAddress` and managed
variables see the kernels' own storage. The images are never freed (the driver
keeps pointing into them). Any failure (no PTX, a pass or compile error, the
driver refusing the image, the globals) loads the original image and logs it.

Substitution needs every probe attached before cudart loads the fatbin. The
agent decides at start: `cuda_driver_initialized_before_agent`, recorded
before the agent's own `cuInit` (`cuDeviceGetCount` returns
`CUDA_ERROR_NOT_INITIALIZED` until somebody called `cuInit`). With the driver
initialized earlier (CUDA in a static constructor, an injected agent) the late
path runs: patched copies loaded beside the originals, launches redirected by
kernel name, `__constant__` copies mirrored, with its known problems (CUDA 13
handles and static cudart not instrumented, separate globals, kprobe plus
kretprobe on one kernel, upstream #708). It names host addresses (stubs,
`__constant__` shadows) with `elf_introspect::host_symbol_resolver`: the
symbol tables of the one module containing the address, read when first
asked, without AArch64 mapping symbols (`$d` at a variable's address made
`-fdata-sections` victims lose their `__constant__` copies), a sized symbol
preferred on a tie, nothing for an address outside every module. It used to
read every loaded module's tables at bootstrap, one read per symbol (1.4 s,
97% in bpftime's own libraries). The bootstrap reads each fatbin once
(`fatbins_to_read`: the `.nv_fatbin` section and the wrappers point at the
same run of fatbins) and skips fatbins without a PTX entry
(`fatbin_has_ptx`) before cuobjdump. Tests `[late-path]`. A probe attached after a fatbin went
through the hook (auto-refresh) also falls back to the late path
(`late_path_allowed`, a warning). `BPFTIME_CUDA_LOAD_SUBSTITUTION=0` forces the
late path. In substitution mode the registration listeners, the variable
mirrors and the late bootstrap do nothing: the mirrors used to start the
bootstrap. Lock order:
`late_bootstrap_mutex` before `load_substitution_mutex` (hook entries, maps,
caches), never the reverse.

The agent's own CUDA setup must not initialize cudart. The agent links
`libcudart.so`, the same instance a shared-cudart application uses, and
cudart's initialization loads every fatbin with managed variables before the
probes are known. `register_cuda_host_memory` and `CUDAContext` use the driver
API (`cuDevicePrimaryCtxRetain` and `cuCtxSetCurrent`, as cudart left it,
`cuMemHostRegister`, `cuMemHostGetDevicePointer`); keep any new agent-side CUDA
call before the hook on the driver API (mutation: a `cudaFree(0)` there leaves
the managed-variable victim untraced).

Not covered: fatbins without PTX (SASS only), `-rdc` (cudart links those at
run time), cubin or PTX images and driver-API applications' `cuModuleLoad*`,
several GPUs (the globals are written in one device's primary context),
applications launching in other contexts. Tests: `[load-substitution]`
(bpftime_nv_attach_tests); end to end, the example matrix (results
`gpu/fixes-20261109`, `fix-matrix.sh`).

A patched image cannot be unloaded (cudart holds the library), so the probes
in it are switched off instead: every probe function starts by reading
`__bpftime_probes_enabled` (declared beside the trampoline in constant memory,
initialized to 1; `gate_probe_function` in ptxpass_core, for every pass) and
returns at once when it is 0, and the last detach writes 0 into every
substituted library (`turn_off_substituted_probes`, `cuLibraryGetGlobal` and
`cuMemcpyHtoD`, as for the trampoline's `.const` globals). Kernels launched
afterwards run unprobed; kernels already running finish with their probes. A
later session's probes are not patched into those modules (they fall back to
the late path). End to end (`detach-switch.sh`, a victim launching once a
second, SIGUSR1 after 5 s): events stop at the detach (5 then 6, the launch
SIGUSR1 starts by cutting `sleep(1)` short); without the switch-off 5 then 11.
With the `.const` word (12-08, results `gpu/opt-checks2-20261208`): 5 then 6;
the same module with its gates removed 6 then 12.

Cost: the word was a global (`ld.global`, a cached load before every probe
call) until 12-08; in `.const` ptxas reads it as a constant-bank operand (no
load instruction; SASS checked on lud_internal and mul_mat_vec_q). Measured
as a PTX override of 1531's minimal probe (results
`gpu/opt-checks-20261207`, check K2): on llama.cpp tg (`mul_mat_vec_q`) the
gate cost 232-237 µs per token and the `.const` word removes 136-165 of it
(0.006-0.007 ns per thread); the 72-96 µs left are the constant read, the
compare and the early return. On Rodinia lud (`lud_internal`) the gain is
0.2-0.4 ms of 60.6 (0.001-0.002 ns, near the cell's resolution). The built
form's patched PTX for that probe is byte for byte the measured override, on
both kernels.

PTX version of a patched module (12-11, PLAN step L1): a patched module is the
trampoline (`.version 8.1`), the probe switch and the module's own PTX, and
`filter_out_version_headers_ptx` keeps one header of each kind. It used to keep
the first `.version`, the trampoline's 8.1, so a module that needs a newer ISA
(CUTLASS built by CUDA 13.2: 9.2) was refused by ptxas and ran unprobed. The
kept line now carries the highest version among the parts, compared as
(major, minor) integers (8.10 above 8.9), at the first header's place.
`rewrite_ptx_target` (sm_100 and newer) only raises the version to the
architecture's minimum and never lowers it. Every module built by a 13.2
toolkit now says 9.2 instead of 8.1; measurements and checks: results
`gpu/l1-version-20261211`. Two consequences: a PTX override
(`BPFTIME_CUDA_PTX_OVERRIDE_DIR`, keyed by the generated PTX's sha256) made
before this change no longer matches; and a module that declares a version
newer than the agent's compiler supports (9.3 against CUDA 13.2's 9.2) is now
refused and loads unpatched, where under the old 8.1 header it compiled if it
used nothing newer.

Which fatbins are extracted (12-11, PLAN step L2): `load_library_with_probes`
first loads the original image and asks the driver (`cuLibraryGetKernel`) for
each probed kernel. A fatbin without one stays loaded as it is: no cuobjdump,
no PTX passes. Only a fatbin with a probed kernel is unloaded and goes on to
extraction, patching and compilation (it is loaded once more than before).
The driver reads every format, so nothing is guessed from the bytes: the
2,992 fatbins FAISS and cuBLAS load are zstd-compressed, 2,332 hold no PTX.
Before, each went through cuobjdump (about 126 s of a 130 s eager FAISS
start) and each PTX through the passes. Results: `gpu/l2-skip-20261211`.
Only the load-time path does this; the late-attach path
(`bootstrap_existing_fatbins`) still sends every fatbin with PTX through
cuobjdump and the passes. No suite drives `load_library_with_probes` (its
test only recognizes fatbins); the evidence is end to end: the 71 probe
objects patch byte for byte as before, the FAISS starts, and one start with a
patch the compiler refuses (the original loaded again, the kernels unprobed,
the application finishing normally).

CUDA module cache (12-12, PLAN step L3; `nv_module_cache.hpp`): compiling a
patched module costs up to a minute at every start (FAISS k-selection: 68 s
for 5.4 MB of PTX). `fatbin_record::compile_ptxs` now looks in the in-process
`ptx_pool`, then in a disk cache, and only then compiles; what it compiles
goes into both. On by default, like the CUDA driver's `~/.nv/ComputeCache`
(user decision 12-12); `BPFTIME_CUDA_MODULE_CACHE=0` turns it off.
- Key: sha256 over a format tag, the PTX as compiled (after the target
  rewrite), the SM architecture, every compile option, the compiler's
  version and the compiler library's path, size and modification time.
  Anything that changes the generated code belongs in it.
- Entry `<key>.cubin`: magic, payload size, the payload's sha256, payload.
  Written as a new file (`O_EXCL`, 0600) and renamed onto the entry.
- Read only what this user wrote: the directory a directory (not a link)
  owned by the effective user and not group- or other-writable, else the
  cache is off for the process with one warning; an entry a regular file
  (`O_NOFOLLOW`) of the user, not group- or other-writable, with the right
  size, magic and sha256, else ignored and the module compiled.
- Nothing in the cache throws; any failure compiles as before. The PTX
  override (`BPFTIME_CUDA_PTX_OVERRIDE_DIR`) bypasses it; the PTX dump is
  written before the lookup. Results: `gpu/l3-cache-20261212`.

Register budget of probed kernels (12-12, step R1; `nv_reg_cap.hpp`): a
probe can make ptxas give a kernel more registers than the application's own
compile did. Registers are allocated in groups of 8 per thread here, so one
group more can cost a block per SM: under the latency histogram, llama.cpp's
Q4_K `mul_mat_vec_q` went from the original's 56 to 64 registers (9 -> 8
blocks of 128), about 3 points of overhead on tg128 (results
`gpu/real-tools-20261212`, A3). At the load-time check
(`load_library_with_probes`) the agent records each probed kernel's original
register count (`cuKernelGetAttribute(CU_FUNC_ATTRIBUTE_NUM_REGS)`).
`compile_ptxs` reads each entry's registers, spill stores and shared memory
from the compiler's verbose log. A probed kernel is capped only if, at the
block size it declares (`.maxntid`/`.reqntid`), its patched registers give
fewer blocks per SM than the original's (the least of registers in groups of
8 per thread, warps, blocks and shared memory, with the per-SM limits read
from the device at the same check); a kernel that declares no block size is
not capped. The first form capped on more register groups alone and made
`latmix` on pp512 1-2 points dearer where no block was lost
(`gpu/r1-regcap-20261212`, not kept). The module is compiled again with
`.maxnreg`: first original + 4, then, for kernels that still lose blocks, the
original count (ptxas may then go lower). A capped program is kept only if no
capped kernel spills more than before; otherwise the previous program stays. At most two
extra compiles, only for modules with such a kernel. The cache key holds the
policy and the module's original counts. Paths without the load-time check
(late attach, registration) record nothing and are not capped; the PTX
override is compiled as given. `BPFTIME_CUDA_REG_CAP=0` turns it off. Every
cap is logged ("register cap: ...", with blocks per SM). Results: `gpu/r1b-regcap-20261213`.

### CUDA Attach: Host Calls And GPU Ringbuf

The trampoline (`attach/nv_attach_impl/trampoline/default_trampoline.cu`,
shipped as `trampoline_ptx.h`, regenerated with `make -C
attach/nv_attach_impl/trampoline CLANG=clang++-16 ../trampoline_ptx.h`) and the
host share the layouts in `trampoline/gpu_helper_protocol.h`
(`CommSharedMem`, the request and response unions, `gpu_ringbuf_header`); the
PTX has their offsets compiled in, so a change to that header needs the PTX
regenerated.

A host call (CPU maps, printk, pid) goes through the one request slot,
`CommSharedMem` in the shared segment. A GPU thread queues on
`__bpftime_module_comm_lock` (per module, GPU memory), then takes
`occupy_flag` (per process: every fatbin is its own module), writes the
request while holding both, `membar.sys`, sets `flag1`, spins on `flag2`,
clears it, `membar.sys`, reads the response, `membar.sys`, releases. Lanes of a
warp take turns (no intra-warp spin before sm_70). The watcher takes a request
by changing `flag1` from 1 to 0 (acquire), serves it and stores `flag2`
(release); how it waits between requests is below. The request used to be
written by every lane before the lock (all
threads' calls carried one thread's key or printk arguments), each call waited
for the watcher's 1 ms sleep, and the lock was per module. Spinning directly
on `occupy_flag` (host memory, the flags' cache line) made a call cost 300 us
with 32 warps waiting; with the module lock in front it is about 10 us at any
contention (the test below: 2048 calls in about 20 ms).

The watcher waits between requests by the rules of `cuda_watcher_policy.hpp`
(results `gpu/watcher-policy-20261112`, set AC3 of v3). A GPU thread makes
host calls only from a probed kernel, so the launch hooks note every launch of
probed code (`note_launch_if_probed`: a kernel of a library the agent
substituted, `cuFuncGetModule` against `cuLibraryGetModule`, cached per
function; host stubs through `cudaGetFuncBySymbol`, leaving cudart's last
error as it was; the late path's patched launches) in
`attach::launch_activity()` (`probed_launch_activity.cpp`, one object per
process, in the attach library because the watcher starts before
nv_attach_impl is registered): an event recorded after the launch on its
stream, a generation bump, and a condvar wake of a parked watcher. After a
request the watcher:
- polls for a window sized from the gaps between requests (from the end of
  one service to the detection of the next): doubled from 10 us by every gap
  shorter than 50 us that it missed, at most 50 us, closed only by two gaps of
  50 us or more in a row (a caught or shorter gap resets the count);
- then sleeps 20 us up to 8 times (the deferral sleeps), skipped while its
  sleeps return more than 30 us late on average (a loaded CPU);
- then, while a noted launch may run (one noted since it last looked, or an
  event not complete at the last query, made at most every 1 ms), sleeps
  100 us at a time, and otherwise parks in `wait_for_note` until a launch is
  noted (1 ms backstop).
The thread's timer slack is 1 us (`PR_SET_TIMERSLACK`; the default 50 us made
20 us sleeps end late). Measured in the v3 rounds (448 runs, 4 rounds, the
rule as set AC3) against the earlier policies: a call 2 ms after the previous
one about 70 us (median 69, p90 108); 32-call bursts under full CPU load
15.7 us per call (a 200 us poll after every request with sleeps up to 100 us:
16.9; windows up to 300 us: 16.6), 2 calls per launch 45 us (43.2 and 54.4);
at request gaps of 55-115 us 0.1 of a core, where the 200 us poll and the
300 us windows polled a whole one; under full load and 55-115 us gaps 0.26% of
host calls over 1 ms (2.7-2.8% polling). From the first round (same park and
sleeps): idle 0.002 of a core parked (0.011 sleeping 100 us at a time). Given
up: dense requests without load (1 us kernels: 57 us per launch, where v2's
window, twice the last gap and closed by one long gap, kept polling, 47.5-52.8
us, for 30-37 us more CPU per launch), and about 4 us per call at 155-295 us
gaps (300 us windows still caught some of those). Closing the window on one
long gap (22.1 us per call) or halving it (20.7) made 32-call bursts under
full load dearer: the window closed thousands of times per run, the late guard
skipped the deferral sleeps and calls waited for 100 us sleeps (counters);
what makes gaps of 50 us or more inside a burst (presumably the watcher's
preemption) was not measured. A window up to 300 us polled a whole core at
55-115 us gaps. Not tested: gaps alternating short and long (the window never
closes; polling stays bounded by 50 us per request), several processes. Until
46f5a7cb the watcher polled 200 us after every request and slept 50 us
doubling to 1 ms (a sparse caller waited 0-1 ms, `gpu/hostwake-20261111`);
46f5a7cb to the change to these rules it waited with WFE while a noted launch
could run (now opt-in, below).

Launches no hook notes (graph launches, CUDA 13 kernel handles the hooks
cannot resolve, nvcc 13's default launches when they are not resolved,
launches into a stream being captured) run probed kernels the watcher does not
know about: parked, it answers their calls at the 1 ms backstop. A request
found waiting when a park ends at its backstop with no launch noted is a hit;
two hits within 1 s latch the watcher out of parking (it sleeps as while a
noted launch runs: graph launches 69-70 us per call in the first round, where
46f5a7cb's WFE watcher, not latching, took 533 us), and the latch comes off
after 1 s in which no request was served while no noted launch was in flight
(v2 rounds: every graph run latched, the unlatch came in every run of graphs
then plain launches). Isolated hits: 29 of 31 in the v3 rounds came before the
watcher had seen any note, a process's first probed launch whose note came
after its kernel posted (probably the first-time lookup in
`note_launch_if_probed`; one run caught `note()` holding its lock at the
hit); 2 came under full load 4-5 ms after a note, cause unknown. No run of a
non-graph application latched.

`BPFTIME_CUDA_WATCHER_WFE=1` (aarch64 with `HWCAP_EVTSTRM`; elsewhere it does
nothing) waits on `flag1` with WFE instead while a noted launch may run, its
end queried every 100 us (Linux's `__cmpwait`: an exclusive load, then WFE
until the GPU writes the line; the event stream ends every WFE within about
100 us, so the stop flag and the events are still seen): a host call 14-16 us
at any gap (`gpu/hostwake-fix-20261111`), but the watcher counts as running and
holds its core while any noted probed kernel runs, host calls or not (every
kernel of a patched library counts); under full CPU load the load lost 13% of
its throughput and 11% of host calls took over 1 ms (46f5a7cb's build).
Requests from unnoted launches (latched) take the 100 us sleeps, not WFE: WFE
there would hold a core for as long as such an application lives, idle or
not. Costs of the notes: about
1-4 us per probed launch (capture check, event record; inferred from the
24-case rounds, not timed alone). Rules: no note for a stream being captured
(the event would join the capture, and querying it invalidated the
application's capture); `any_running` only try-locks (a `note()` blocked in
`cuEventRecord` on a full queue holds the lock until a queued kernel ends, and
that kernel may be waiting for the watcher); the watcher thread runs in
relaxed capture mode (its event queries must not invalidate another thread's
global-mode capture); a `_ptsz` launch on stream 0 is noted on the per-thread
stream. Tests: `[cuda-watcher-policy]` (the rules without a GPU: the window's
sizes and closing, the deferral sleeps and their guard, latching and
unlatching), "The host-call watcher answers spaced calls within a short sleep
while a probed kernel runs" (it sleeps, neither polling nor parking: the
watcher's counters), "The host-call watcher parks while idle and a noted
launch ends the park", "The host-call watcher's poll window catches calls
back to back", "Requests from unnoted launches keep the watcher from parking
until they stop", "With WFE the host-call watcher answers at once while a
probed kernel runs" (also: off the flag soon after a kernel's end, not on it
while latched), "A noted launch into a stream being captured leaves the
capture valid". The default-policy tests unset `BPFTIME_CUDA_WATCHER_WFE`.
Thirteen mutations of the rules and the loop each fail one of them (list in
the commit message).

GPU ringbuf (1527): every GPU thread has its own records (`gpu_ringbuf_header`,
then `max_entries` records of a size word and `value_size` bytes). A writer
takes `busy` (another kernel can run a thread with the same index), reads
head and tail, writes the record at `tail % max_entries`, `membar.sys`, stores
`tail + 1`. Full, busy or larger than `value_size`: the record is dropped and
counted in `dropped`. `drain_data` reads tail (acquire), passes every record
up to it and stores each new head (release) after reading the record; it
returns the number of records (`bpftime_poll_gpu_ringbuf_map` too) and warns
with the drop count. One poller per map. It used to take one record per thread
per poll, return 0, and stop at the first thread being written; the GPU
published tail before the record and wrote oversize records over the next.

Per-thread array maps (1502, 1512) and single-copy GPU arrays (1503, 1504,
1513): a thread at or beyond `max_thread_count`, or a key at or beyond
`max_entries`, gets NULL from lookup and -E2BIG from update; the first such
thread of a module prints one warning in the application (it used to print
per thread and write past the map: threadhist corrupted the segment).

Device per-thread arrays (1532, plan `gpu/opt-plan-20261207` step S1, 12-09):
a lookup with a constant map fd on a map with a device copy is made inline by
the routing pass (`device_array_lookup` in `nv_thread_local_routing.cpp`): the
thread's slot from immediates (copy, thread count, entries, value size), no
helper call and no map-type dispatch; the trampoline's helper 1 keeps the other
lookups (`device_array_offset`). Both number threads warp-adjacent
(`warp_adjacent_thread_id`: the block's linear number times the block size plus
the thread's linear number in its block, x fastest), so a warp's lanes take
adjacent slots whatever the block's shape; for one-dimensional launches the
number is the old one. 1502/1512 and the 1527 ring keep `getGlobalThreadId`.
The inline path prints nothing: the agent warns once per map, on the CPU, after
a launch of probed code with more threads than the map
(`check_device_array_threads`; both launch hooks, the load-substitution and the
late paths; graph launches are not checked); a key past the map's entries gets
NULL from the inline path with no warning (helper 1 still warns on the
device). Why: as built, helper 1's dispatch raised FAISS's `l2SelectMinK` from
48 to 49 registers, 10 to 9 blocks per SM
(results `gpu/opt-checks4-20261209`, check K11); the warp-adjacent number took
llama.cpp's RoPE-K from 9.7-9.9% to 0.7% (results `gpu/rec-cost-20261201`,
section 5b). Tests: `[device-array-routing]` (bpftime_nv_attach_tests),
`[gpu-device-array]` (bpftime_runtime_tests: both paths give every thread the
same slot on 1-D, 2-D and 3-D launches, NULL past the map; the control swaps
`tid.x` and `tid.y` in the inline text and is caught). Measured as built
(results `gpu/s1-build-20261209`, against S2): 1532's cost on FAISS's
`l2SelectMinK` fell from 34.1-34.5 to 0.43-0.58 ms per run (48 registers, 10
blocks per SM), on llama.cpp's `mul_mat_vec_q` from a 24.4-24.5% to a 16.4-16.7%
drop, on RoPE-K from 9.8-9.9% to 0.66-0.84%.

A map lookup answers with `cuda::gpu_address_of_map_value`: device and
managed memory as they are, host memory through the device mapping of the
registered range it lies in (`cuMemHostGetDevicePointer`), NULL for memory
the GPU cannot reach (it used to add the value's distance from
`CommSharedMem` to `CommSharedMem`'s device address: an illegal address
outside the segment). That driver call needs a current context, so the
watcher thread makes the device's primary context current when it starts
(without it every lookup returned NULL: the host-call test fails).

The agent launches its own kernels (the GPU maps' delivery snapshots, 1533's
count and rows kernels, 1534's pass kernels) only through
`probed_launch_activity::agent_launch`, which holds an `agent_launch_scope`
(a per-thread depth) around `cuLaunchKernel`; the `cuLaunchKernel` hook hands
a launch made under it to the original before any other step. Those kernels
come from modules the agent loads with `cuModuleLoadData`, never from a
substituted library, so the hook's checks never change what they run; but its
check of a kernel it has not seen (`runs_probed_code`) takes
`load_substitution_mutex`, which the application's thread holds across the
patch and compile of a fatbin. On CUTLASS the first 1534 pass's launch waited
there 3.5 s, and the pass guard (wall time) put the next pass past the run's
end: one buffer of 32,768 records delivered per run (plan step S10, results
`gpu/s10-agent-launch-20261210`; diagnosis `gpu/s8-pass-sched-20261210`).
`runtime/src/bpf_map/gpu` holds no plain `cuLaunchKernel` call. Test: "An
agent launch does not wait in the launch hook for a fatbin load"
(`[gpu-recstream-device]`; with the mutex held 1,000 ms, `agent_launch`
returns during the hold, a plain launch, the control, does not). Measured as
built (against S7): CUTLASS delivers 5.67-5.82 million records per run in
196-201 deliveries instead of 32,768 in 6, at +2.59-2.66 ms per run (0.25%, the
deliveries' price); hotspot, lud and llama.cpp tg within resolution. hotspot
still delivers one buffer per run: its passes wait in the driver for libcuda's
lock, which the application's `cudaMemcpy` holds through the region.

Not covered: several CUDA processes on one segment (each agent zeroes
`CommSharedMem` at start, and any process's watcher may serve a request).
Tests: `[cuda-host-call]`, `[cuda-ringbuf]` (bpftime_runtime_tests; the GPU
cases load the trampoline with small PTX kernels and skip without a GPU).

### CUDA Attach: Effects On The Application

The agent runs inside the application and shares its libc under
`LD_PRELOAD`, so its CUDA attach code must not change process state:
- `get_gpu_sm_arch` reads `BPFTIME_SM_ARCH`, else detects the device's
  architecture once and keeps it in a static (it used to `setenv` it into the
  application). When the driver cannot be queried it returns an empty string
  and `compile_ptxs` throws, so the original image is loaded (the old answer,
  sm_61, is refused by CUDA 13).
- The PTX compiler library runs nvPTXCompiler under a "C" locale for the
  compiling thread (`uselocale`); `setlocale(LC_ALL, "")` there switched the
  whole application to its environment's locale.
- The extracted and patched PTX stay in `/tmp/bpftime-fatbin-work.*` only
  with `BPFTIME_CUDA_KEEP_PTX=1` (debug logging used to keep them, one
  directory per fatbin and run).
- Late path launches: one CUevent per stream, recorded again after each
  patched launch (detach waits for it); the `cuLaunchKernel` hook records
  after the launch and, if the patched launch fails, launches the original.
  The redirect from `cudaLaunchKernel` calls `cuLaunchKernel` with the
  patched function, which the hook passes through without recording again
  (each launch used to create and destroy two events, one recorded before
  the kernel was queued).
- Without a usable GPU (cuInit fails, as with `CUDA_VISIBLE_DEVICES=`
  empty, or the segment was not registered with CUDA) `create_cuda_context`
  returns nothing and the attach context comes up without CUDA attach; it
  leaves `CommSharedMem` alone (another process's GPU may have a request in
  it). `CUDAContext` threw out of `bpf_attach_ctx`'s constructor there, and
  the agent's catch-all disabled the whole agent: funclatency under a CUDA
  build with no visible device counted 0 calls (results
  `gpu/fixes-20261109/verification`). Any new CUDA set-up in the agent must
  fail the same way, CUDA attach only.
Tests: `[sm-arch]` (the failure case in a child without visible devices),
`[ptx-compiler]`, `[ptx-work-dir]` (bpftime_nv_attach_tests);
`[cuda-no-device]` (bpftime_runtime_tests, a child without visible devices
runs a CPU program).

### Special-register helpers inline (12-16)

Helpers 0502 (global timer), 0509 (SM id), 0510 (warp id) and 0511 (lane id) are one register
read each in the trampoline but stayed real calls in the machine code (CALL + RET), and an opaque
call keeps the probe's 592-byte frame. The routing pass (`route_function_body`) now replaces each
plain call block of them in a probe function by the read into the call's result register
(`Special-register helpers in ...: N calls made register reads`); a guarded or otherwise unusual
block keeps the call. Test `[special-register-routing]`. On llama.cpp tg: the latency histogram
2.92-3.02 -> 1.71-1.85 ms per token (16.3-16.7% -> 10.2-11.0%); block_sched on `mul_mat_vec_q`
10.97-11.08 -> 9.55-9.79 ms, because without the frame the register cap now applies to it (64 ->
56 registers, 8 -> 9 blocks per SM); the lane check alone 1.16-1.21 -> 0.56-0.58 ms. The 71
reference objects use none of these helpers (their patched PTX is unchanged). Results
`gpu/inl-20261216`.

### Constant-key sum lookups shard by SM only (12-18)

An inline sum-map (1531) lookup whose forwarded key is a patch-time constant (a stored literal, or
a register written once by an unguarded `mov` of a decimal: `constant_key` plus `guarded_def`)
gets gpu-maps' `sum_lookup(..., key_constant = true)`: the shard is the SM group's lane-0 slot,
so a warp's adds of that key share one address; every other key keeps (SM group x 32 + lane).
Totals are unchanged (the host sums a row's shards); which shard an add lands in never changes a
result, only its cost. Counted as `{} with a constant key, one shard per SM` in the routing log.
Test `A constant key shards by SM only, other keys by SM and lane`. Measured (results
`gpu/ck-20261218`): the constant-key minimal probe on lud +15.3 -> +2.3-2.4 ms, on llama.cpp tg
and for keys that vary within a warp (the latency histogram) within a point of the build before.
Of the 71 reference objects, the 12 with a constant-key sum lookup lose the two lane lines; the
others are byte-identical. The combining of a warp's adds to one address is ptxas's, measured,
not a documented guarantee.

### Pre-waits before blocking copies and frees (12-18)

An application call that blocks the host until the GPU has run the work queued before it holds
every other thread's `cuLaunchKernel` in the context until it returns (results
`gpu/dq-20261218`: hotspot's `cudaMemcpy` held a delivery launch 1.65 s). The record stream's
delivery launches kernels, so it stalled and the stream dropped records (hotspot: 82%).

The attach replaces 18 driver functions with Frida (`nv_attach_prewait_hooks`, slots
`nv_attach_hook_state::orig_prewait`): `cuMemcpy`, `cuMemcpyDtoH_v2`, `cuMemcpyHtoD_v2`,
`cuMemcpy2D_v2`, `cuMemcpy2DUnaligned_v2`, `cuMemcpy3D_v2` and their `_ptds` forms,
`cuMemcpyDtoHAsync_v2` and `cuMemcpyAsync` with their `_ptsz` forms, `cuMemFree_v2`,
`cuMemFreeHost`. Static cudart reaches them through `cuGetProcAddress`, so they are replaced in
the driver, not interposed. Each replacement calls the layer's pre-wait
(`gpu_maps/deliver`, `prewait_*`), then the original: synchronous copies wait for their stream
(`CU_STREAM_LEGACY`, or `CU_STREAM_PER_THREAD` for the per-thread forms), frees for the context
(a null `cuMemFree` does not), asynchronous copies only when the host destination is pageable
(the only case that blocks). The wait is the one the original call makes anyway, through a call
that does not hold launches (`gpu/pw-20261218`: largest other-thread launch 0.03-0.06 ms against
1.53-1.55 s); the original then finds the work done. The pre-waits do nothing until a record
stream block exists in the process. Results: `gpu/pwn-20261218`.
