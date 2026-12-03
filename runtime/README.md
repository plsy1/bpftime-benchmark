# bpftime Runtime

The bpftime runtime is the core component that provides a high-performance userspace eBPF execution environment. It enables running eBPF programs in userspace with up to 10x better performance than kernel eBPF for certain operations, while maintaining compatibility with existing eBPF toolchains.

## Architecture Overview

The runtime implements a sophisticated shared memory architecture using Boost.Interprocess to enable zero-copy IPC between processes. At its core is a handler pattern that manages all eBPF objects (programs, maps, links) through a consistent interface.

### Key Architectural Components

1. **Shared Memory Management** (`bpftime_shm.cpp`, `bpftime_shm_internal.cpp`)
   - Central registry in shared memory for cross-process object sharing
   - File descriptor abstraction maintaining kernel compatibility
   - JSON import/export for persistence and debugging

2. **Handler System** (`src/handler/`)
   - `handler_manager`: Central registry managing all eBPF objects
   - Type-specific handlers: `prog_handler`, `map_handler`, `link_handler`, `perf_event_handler`
   - Uses `std::variant` for type-safe polymorphic storage

3. **VM Integration** (`bpftime_prog.cpp`)
   - Abstracts multiple VM backends (LLVM JIT, ubpf interpreter)
   - Helper function registration and management
   - Cross-platform execution support

## Implementation Details

### Core APIs (`include/bpftime.hpp`)

The main runtime API provides C interfaces for:
- Program lifecycle: `bpftime_progs_create()`, program execution
- Map operations: `bpftime_maps_create()`, lookup/update/delete
- Event attachment: `bpftime_uprobe_create()`, `bpftime_link_create()`
- Shared memory: `bpftime_initialize_global_shm()`, JSON import/export

### BPF Maps Implementation (`src/bpf_map/`)

The runtime provides a comprehensive set of BPF map types organized into three categories:

#### Userspace Maps (`userspace/`)
Pure userspace implementations optimized for performance:
- **Basic maps**: array, hash (fixed & variable size)
- **Per-CPU maps**: per-cpu array/hash with CPU affinity
- **Specialized structures**: ringbuf, queue, stack, bloom filter
- **Advanced types**: LPM trie, LRU hash, prog array, stack trace
- **Map-in-maps**: array of maps

Key features:
- Zero-copy operations via shared memory
- Custom optimizations (fixed-size hash tables, per-CPU structures)
- Extended operations (push/pop/peek for queues/stacks)

#### Shared Maps (`shared/`)
Bridge between kernel and userspace eBPF programs:
- Array, hash, per-CPU array, perf event array
- Delegate operations to kernel via BPF syscalls
- Enable data sharing between kernel and userspace contexts

#### GPU Maps (`gpu/`)
CUDA-accelerated maps for GPU workloads:
- GPU array and ringbuf implementations
- Cross-process GPU memory sharing via `CUipcMemHandle`
- Per-thread GPU buffer support

### Handler Implementation Pattern

All handlers follow a consistent pattern:

```cpp
class handler {
    // Core operations
    int create(args...);
    void destroy();
    
    // Type-specific operations
    // e.g., for maps: lookup, update, delete
    // e.g., for progs: load, execute
};
```

Handlers are stored in a global `handler_variant_vector` in shared memory, indexed by file descriptor for kernel compatibility.

### Attach Mechanisms (`src/attach/`)

The runtime supports various eBPF program attachment types:
- **Uprobe/uretprobe**: Function entry/exit hooking via Frida
- **Syscall tracing**: System call interception
- **Custom events**: Extensible for new event sources (e.g., CUDA)

### Agent and Syscall Server

#### Agent (`agent/agent.cpp`)
- Library injected into target processes
- Intercepts eBPF-related system calls
- Redirects to userspace runtime or kernel as configured

#### Syscall Server (`syscall-server/`)
- Standalone process managing eBPF operations
- Handles syscall redirection from agents
- Provides compatibility layer for existing eBPF tools

## Memory Model

### Shared Memory Layout
```
Global Shared Memory (bpftime_maps_shm)
├── handler_manager (central registry)
│   ├── prog_handlers
│   ├── map_handlers
│   ├── link_handlers
│   └── perf_event_handlers
├── Map data (varies by type)
├── Program bytecode
└── Runtime configuration
```

### Synchronization
- Boost interprocess mutexes for cross-process synchronization
- pthread spinlocks for high-performance map operations
- Lock-free designs where possible (e.g., simple array maps)

## Extension Points

### Adding New Map Types
1. Implement the map interface in `src/bpf_map/userspace/`
2. Register in `bpf_map_handler::create_map_impl()`
3. Add type enum in `bpf_map_type`

### Adding New Attach Types
1. Implement attach mechanism in `attach/` directory
2. Register in attach context
3. Add helper functions if needed

### External Map Operations
Use `bpftime_register_map_ops()` to register custom map implementations without modifying core runtime.

## Build System

The runtime uses CMake with several build options:
- `BPFTIME_LLVM_JIT`: Enable LLVM JIT backend
- `BPFTIME_ENABLE_IOURING_EXT`: IO uring support
- `BPFTIME_ENABLE_MPK`: Memory Protection Keys
- `BPFTIME_BUILD_WITH_LIBBPF`: Kernel map sharing

## Testing

### Unit Tests (`unit-test/`)
- Comprehensive tests for maps, programs, attachments
- Shared memory operation tests
- Cross-platform compatibility tests

### Integration Tests (`test/`)
- End-to-end eBPF program execution
- Multi-process shared memory tests
- Performance benchmarks

## Maintenance Guide

### Common Issues and Solutions

1. **Shared Memory Corruption**
   - Check `BPFTIME_GLOBAL_SHM_NAME` environment variable
   - Use `bpftime_remove_global_shm()` to clean up
   - Export/import JSON for debugging

2. **Map Operation Failures**
   - Verify map type compatibility
   - Check `should_lock` flag for thread safety
   - Ensure proper initialization order

3. **Program Loading Issues**
   - Validate bytecode with verifier
   - Check helper function registration
   - Verify VM backend availability

### PID namespace identity

`bpf_get_current_pid_tgid` normally reports the calling process and thread IDs.
Set `BPFTIME_HOST_PROCFS` to a procfs mount from the host PID namespace to
translate them to the first `NSpid` value in `self/status` and
`thread-self/status`. Missing or invalid entries retain the local ID. Each
thread caches the translation on its first call; later calls do no procfs I/O
or identity syscalls. A forked child refills the cache. If registering the
fork handler fails, each call resolves the identity directly instead.

### Performance Optimization

1. **Map Selection**
   - Use fixed-size maps when possible
   - Consider per-CPU maps for high-contention scenarios
   - Leverage GPU maps for CUDA workloads

2. **VM Backend**
   - LLVM JIT for production performance
   - Interpreter for debugging/development

3. **Shared Memory**
   - Tune allocation sizes in `bpftime_shm_internal.hpp`
   - Use memory protection (MPK) for security

### Debugging Tools

1. **JSON Export/Import**
   
   See the bpftimetool usage in the tool dir.

2. **Logging**
   - Set `SPDLOG_LEVEL=debug` for detailed logs
   - Check handler allocation/deallocation
   - Monitor shared memory usage

3. **Tracing**
   - Use system tracing tools on agent library
   - Monitor syscall interception
   - Profile map operations

## Synthetic task helpers

`bpf_get_current_task` and `bpf_get_current_task_btf` return a zero-filled,
per-thread userspace allocation, not a kernel task snapshot. The first call
reads the host BTF at `/sys/kernel/btf/vmlinux` to size it for `task_struct`;
without usable BTF, it reserves 64 KiB per calling thread, several times the
size of current kernel task structures. This one-time BTF read and allocation
can add latency to the first helper call. Storage is released at thread exit.
`BPFTIME_SYSTEM_ANALYSIS_TPBASE_OFFSET` optionally writes the userspace thread
pointer at a byte offset, provided the whole pointer fits in that storage.
`bpf_seq_write` is registered but returns `-EOPNOTSUPP` in userspace.

## Host memory access safety (probe read/write backends)

All BPF helpers that dereference a host-supplied pointer converge on a single
choke point, `bpftime_probe_read` / `bpftime_probe_write` in
`runtime/src/bpf_helper.cpp`. Unlike kernel eBPF, the userspace runtime has no
hardware `copy_from_user_nofault` boundary: the target address is directly
addressable, so an invalid pointer raises a regular `SIGSEGV` in the host
process. The backend selected at this choke point is therefore a host-safety
boundary, not an implementation detail.

### Backends

| Backend | Build selection | Fault behavior | Cost class |
| --- | --- | --- | --- |
| Unprotected `memcpy` | `ENABLE_PROBE_READ_CHECK=OFF` / `ENABLE_PROBE_WRITE_CHECK=OFF` | Host `SIGSEGV` on any invalid pointer | Plain memory copy, no syscalls |
| No-fault syscall copy | `ENABLE_PROBE_READ_CHECK=ON` (default), write check likewise ON | `-EFAULT`, host survives | One `process_vm_readv`/`process_vm_writev` per call |

A scoped signal-recovery backend (SIGSEGV caught only inside a protected-copy
window, returning `-EFAULT` via `siglongjmp`) remains under review in #702;
it must satisfy the semantics below before becoming selectable. An earlier
bounded stack snapshot experiment (#746) was closed after design review and
is not part of the backend selection.

### Required semantics for every safe backend

1. Invalid, unmapped, stale-mapped, and non-canonical addresses return
   `-EFAULT`; the host process and its other threads continue.
2. Host signal dispositions are preserved. A signal-recovery backend may
   install a handler only while a thread is inside a protected-copy window
   marked in thread-local state; any fault outside the window is delivered to
   the previous handler instead of being swallowed. A helper must never leave
   a process-wide handler installed after returning.
3. Small-stack environments (coroutines/fibers using small alternate stacks)
   require an explicit `sigaltstack` so the signal frame can be delivered;
   otherwise the kernel kills the thread before the handler runs.
4. Write-side checks follow the same rules via `process_vm_writev`; an
   unchecked write path is the same explicit opt-in category as unchecked
   reads.
5. When capture or initialization fails, the helper degrades to the
   compile-time safe backend or returns `-EFAULT`; it never falls back to
   unchecked `memcpy`.

### Selection and default policy

- Shipping builds keep a safe backend by default. The unchecked `memcpy`
  backend is reserved for benchmark configurations and must be a deliberate
  configure-time choice.
- The no-fault syscall backend is the conservative default: it takes no
  dependency on Frida and does not alter process signal handling.
- Frame-pointer-only pre-checks (PC LPM trie and frame-pointer walks) are an
  optimization, not a safety mechanism: they do not validate stack or
  frame-pointer addresses, including stale frames left by coroutine stack
  switches. Safety must come from the copy backend.

### Event-scoped read-ahead window

With the no-fault syscall backend, an optional thread-local, event-scoped
read-ahead window (`probe_read_ahead_window` in `bpf_helper.cpp`) collapses
repeated adjacent/overlapping small reads inside one attach callback into a
single page-clamped `process_vm_readv`; subsequent reads are served from the
window by `memcpy`. It is active only while an attach callback is running
(`current_thread_attach_callback_depth > 0`) and is bound to an event
generation, so it can never satisfy a read from a previous event. It installs
no signal handler, no BPF instruction, and no caller-facing API, and the
out-of-event exact-read path is byte-for-byte unchanged.

Two deliberate, documented contracts apply while the window is active:

1. **Coherence (source freshness).** Reads within one event observe one coherent
   snapshot. A store that does not go through `bpf_probe_write_user` (another
   thread, or a direct BPF map-pointer write) becomes visible only at the next
   event. This matches the probe model where the callback runs synchronously on
   the hooked thread and the profiled target code is not running concurrently.
2. **Destination trust.** Source-address fault isolation is unchanged: a bad
   source still returns `-EFAULT` via the kernel, and the out-of-event exact
   path keeps a fully fault-safe destination. The in-event hit/fill `memcpy`
   writes the BPF program's own destination buffer, which the verifier requires
   to be a valid, sufficiently large stack/map buffer. In builds with the
   verifier disabled, an intentionally invalid in-event destination is therefore
   a trusted-buffer contract violation that raises a host `SIGSEGV`, rather
   than the `-EFAULT` the exact syscall path would return; this boundary is
   pinned by a regression test. Restoring full destination fault isolation on
   the cached path requires a protected-copy backend, tracked in #838.

### Build-time sanitizer precondition

A safe probe backend cannot save a host that crashes inside an injected
sanitizer before any helper runs. Two build-time requirements are therefore
independent of the backend selected above (enforced in #820):

- Preload `libasan` only when the build carries a matching GCC-libasan
  `NEEDED` entry. An unconditional `LD_PRELOAD` of an unmatched sanitizer
  crashes even an empty program with an AddressSanitizer `SIGSEGV`.
- Keep the LLVM package's advertised compile definitions. Without them the
  `llvm::Function` layout assumed by the build does not match the installed
  library, which corrupts the heap during JIT setup.

These are build/CI preconditions, not probe-backend choices: selecting a
no-fault copy backend does not substitute for a matching sanitizer and
toolchain configuration.

### Test surface

- `runtime/unit-test/test_probe.cpp`: valid, unmapped, and stale pointers;
  cross-thread `SIGSEGV` delivery; handler replacement and default handler.
- `runtime/unit-test/test_shm_allocation_failure.cpp`: host exit status and
  default stdio silence under allocation failure.
- Signal-recovery backends additionally cover repeated recovery,
  non-canonical addresses, signal-mask restoration, initialization fallback,
  and unrelated `SIGSEGV` retaining fatal default behavior.

## Rootless dependency boundary (mandatory)

`runtime/syscall-server` owns the rootless seccomp USER_NOTIF capture and the
fake-kernel syscall emulation in one self-contained shared object. It MUST NOT
include, link, or reach through a function slot into anything under `attach/`
(frida, capstone, text-segment transformer, attach implementations). The only
outward seams are kernel-ABI-style C signatures and the seccomp USER_NOTIF
kernel interface. Shared contracts live as neutral headers in
`runtime/include/` (e.g. `platform_utils.hpp`).

The full rule, the two mutually-exclusive interception paths, and the
boundary gates are recorded in the rootless dependency boundary sections of
this file and `attach/README.md`.

## Platform compatibility notes

This section collects the non-obvious constraints that keep the runtime
building and behaving correctly across Linux (glibc/musl, x86-64/arm64) and
macOS. Each item references the code location that enforces it.

### Constructor priorities and AddressSanitizer

VM backend self-registration lives in `vm/compat/llvm-vm/compat_llvm.cpp` and
uses a plain `__attribute__((constructor))`, **not** `constructor(0)`.
Priorities 0-100 are reserved by the toolchain (GCC emits
`-Wprio-ctor-dtor`). A reserved-priority constructor can run before the
AddressSanitizer interceptors finish installing their `real_memcpy`/real
function pointers, which trips `AddressSanitizer: CHECK failed
"((__interception::real_memcpy)) != (0)"` during process startup under
ASAN. The VM factory registry is a function-local static constructed on first
access and each backend registers under a distinct key, so default constructor
ordering is sufficient and nothing observes the registry before all
constructors have run. Do not reintroduce an explicit priority here.

### macOS `linux/bpf.h` shim

macOS has no `<linux/bpf.h>`. Apple builds add
`compat/darwin/include` to the include path only inside the `if(APPLE)` block
of `runtime/CMakeLists.txt`; Linux builds never see this directory and keep
using the genuine kernel header. The shim (`compat/darwin/include/linux/bpf.h`)
declares `BPF_MAP_TYPE_*` as unscoped **enum** constants rather than macros so
they cannot preprocessor-collide with the members of the project's own
`enum class bpf_map_type` in `bpftime_shm.hpp`. When adding a new kernel uapi
constant, mirror it in the shim with the same numeric value and keep the two in
sync; a missing constant is a compile error on macOS, not a silent divergence.

### Spinlocks

Darwin libpthread does not provide `pthread_spinlock_t`. Code that needs a
spinlock includes `runtime/include/spinlock_wrapper.hpp`, which supplies a
`Spinlock`-backed `pthread_spinlock_t` on platforms without
`_POSIX_SPIN_LOCKS` and forwards to the real pthread spinlock elsewhere.
Headers that reference `pthread_spinlock_t` must include this wrapper
directly rather than relying on transitive inclusion.

### Type strictness differences (libc++ vs libstdc++)

arm64 macOS uses libc++, which rejects `std::min`/`std::max` calls whose
operands are related but distinct integer types (e.g. `uint64_t` =
`unsigned long long` vs `size_t` = `unsigned long`), while libstdc++ accepts
them. Cast both operands to the same type explicitly at the call site instead
of relying on implicit conversion.

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### Credential Cache

`bpf_get_current_uid_gid` may cache the real uid/gid only while every change of
them invalidates the cache. The agent exports interposers for `setuid`,
`setgid`, `seteuid`, `setegid`, `setreuid`, `setregid`, `setresuid` and
`setresgid` (`runtime/agent/credential_hooks.cpp`, listed in `agent.version`);
each calls the real libc function, keeps its return value and errno, then
invalidates. The cache is enabled only if `dlsym(RTLD_DEFAULT, name)` resolves
all eight to the agent's own hooks (the agent was LD_PRELOADed); a late dlopen
or another interposer leaves the helper querying `getuid`/`getgid` on every
call. Fork children invalidate in the existing atfork child handler. The fast
path is one atomic load; a filler re-checks the invalidation generation after
storing so a racing change cannot leave a stale value. Credentials changed by
raw system calls that bypass libc are not observed; do not claim otherwise,
and do not add the helper to the async-signal-safe list for this reason alone.
Forking servers such as nginx change uid in the worker after fork, so keep
both invalidation paths.

### Process Exit

Probes stay attached until the process ends, while the exit-time destructor
`__destruct_shm` unmaps the global shm. `bpftime_destroy_global_shm` sets
`global_shm_released` before unmapping and `bpftime_prog_exec` then returns
`-ENODEV` without running (re-initialization clears it). Hooked calls made by
later destructors (gum/GLib teardown calling `free` under memleak) used to run
programs against the unmapped segment and crash the host at exit. The Frida
callback does not log `-ENODEV`, because the logger may already be destroyed.
Threads still inside a program when the main thread unmaps are not covered.

The syscall server has the same exposure: `__destruct_shm` runs in its DSO's
`.fini_array`, before the destructors of the libraries it depends on (libcuda,
libnvrm_mem) and of the executable's other dependencies. Every interposer
enters through `initialize_ctx()`, which returns false (the call goes to libc)
once `global_shm_released` is set. libnvrm_mem's destructor closing
`/dev/nvmap` took the handler path on the unmapped segment, and every CUDA
loader died with SIGSEGV at exit (results `gpu/examples-20261109`, problem 9).
Test "The syscall server passes calls made after its segment is gone to libc"
(a DT_NEEDED library closes a bpftime map fd in its destructor).

The default logger is destroyed with spdlog's registry at exit, while probes
still run: a probe that logged after that wrote through a freed formatter and
crashed the traced process (`timeout` under the get_stack_id example, 1-2 of 4
runs, `uprobe/harness-gaps-20261104`). `bpftime_set_logger` registers
`bpftime_quiet_logger_at_exit` once the registry exists; exit handlers run in
reverse order, so it runs before the registry's destructor, keeps the logger
alive (a reference never released, reached through the registry's storage
afterwards) and turns it off: logs from exit onwards are dropped. Test "A log
after spdlog's teardown at exit is dropped" (a helper process logs from an exit
handler registered before the registry; exits 3 without the handler). Loggers
installed with `spdlog::set_default_logger` alone are not covered.

### Path Helpers

`bpftime_get_abs_path` (1003) and `bpftime_path_join` (1004) in
`runtime/extension/extension_helper.cpp` are in the ufunc group. From 2bcf61f3
(2023-12) to 2026-10 they sat under `#if BPFTIME_ENABLE_FS_HELPER`, which
nothing defined: a program calling one failed to JIT and was disabled
(benchmark/fuse's fs-cache never cached). Each call of 1003 makes a `getcwd`
system call (`std::filesystem::absolute`). Test: `[helpers]`.

### bpf_trace_printk Output

`bpf_trace_printk` never writes the host's stdio by default (it used to
`vprintf` into the host's stdout). Default: a bpftime log record
"bpf_trace_printk: <msg>" through the `BPFTIME_LOG_OUTPUT` sink (a rotating,
size-bounded file unless "console"). `BPFTIME_TRACE_PRINTK_OUTPUT` selects
`stdout`, `stderr`, `none` or a file (appended); those are written with one
`write` per message from a 512-byte stack buffer, so nothing interleaves with
or is lost from the host's stdio buffers. The sink is resolved once per
process. The helper returns the formatted length (kernel), not 0. Cost per
printk (malloc example, Jetson): default 453k calls/s, `stdout` 650k, `none`
3.0M, kernel 534k; the old buffered `vprintf` did ~2M. A kernel-like shared
trace ring (bounded, no system call, read by a tool) would be the fast default.

### Probe Reads

With `ENABLE_PROBE_READ_CHECK` (the CMake default; the official `make
benchmark` turns it off), `bpf_probe_read`, `_user`, `_kernel` and the string
helpers read through `process_vm_readv` on the process itself: a bad pointer
returns -EFAULT, as in bpf. Without it they are a plain memcpy (strings a byte
loop), and a bad pointer kills the traced process with SIGSEGV: NULL, an
unmapped page and a kernel address, 18 of 18 runs, where bpf returns -EFAULT
(`uprobe/more-dims-20261106/n1-probe-read`). Upstream replaced the SIGSEGV
handler that used to catch such faults (#642, "avoid process-wide signal
interception"); a fault-catching copy would have to interpose the
application's `sigaction` to keep the tests "Test probe access preserves
application SIGSEGV handlers" and "Test default SIGSEGV handler is preserved",
and runtimes that install their own handler with raw system calls (Go) would
still take its faults as theirs.

Strings are read straight into the program's buffer, one system call per
chunk: the first chunk at most 256 bytes (most strings end there), later ones
to the end of the source page; a bad destination fails the same call. The
bytes read past the NUL are the source's memory and are zeroed (bpf zeroes
the rest of the word it copied the NUL in; here up to the chunk's end, within
the buffer the program passed). Through a 256-byte scratch buffer and
`process_vm_writev`, every 256 bytes cost two system calls: a 255-byte string
2.1 us over the probe, bpf 0.12 us; nginx under sslsniff lost 7.5% of its
requests per second to the checked reads. A fault zeroes the whole
destination, as in bpf (`bpftime_probe_read` left a partial copy). A seccomp
filter that denies `process_vm_readv` (EPERM, ENOSYS) makes every probe read
fail with -EFAULT, logged rate-limited; the application goes on. Test
"Checked probe reads zero what is not data" (`[probe-read]`; mutations: no
zeroing after the NUL, none on a fault).

### Agent Start-up

An agent started with the process (`LD_PRELOAD`, or the transformer) looks for
the shared segment once: the tool runs before it. Only an injected agent
retries, 60 times 50 ms, for "spawn loader then inject agent" (fac864e5);
`BPFTIME_AGENT_SHM_WAIT_MS` sets the wait for either. With the retries on
every path, anything that kept `LD_PRELOAD` after the tool exited (a shell
that exported it, children of a traced service, a container's environment)
started every process 3 s late (`uprobe/more-dims-20261106`, n2-startup).
Test "Agent preload without shared memory does not delay the process"
(3,021 ms with the retries).

Each Frida probe resolved its module at every process start: the executable
path (`readlink` and a flushed info line), `gum_module_load` and Gum's module
enumeration, and a scan of `/proc/self/maps` stat-ing its files: 0.42 ms per
probe, 0.44 s for 1,000 (`uprobe/more-dims-20261106`, n4-many-probes). The
executable path is read once per process, a module's base is kept while
`dladdr` still finds a module loaded there (a library unloaded and loaded
elsewhere is looked up again), and a module found in the maps once is not
looked for again. Test "Module offset resolution keeps each module's base"
(two modules in turn; one cache slot for both fails it).

Where a traced process's start-up still goes (`uprobe/improve-20261106`,
investigate/startup, about 23 ms per start with one program): the program's
JIT compile in every process (`bpftime_prog_load`, a fresh LLJIT at O3) 44%,
the agent's static constructors (mostly LLVM's) 8.5%, Gum's first module
lookup 7% (half of it `memmem` in `gum_read_auxv_from_stack`, once per
process, for libc's name), Gum's thread context 3%, attaching 1.6%; most of the
rest is the kernel mapping and relocating the 114 MB agent (202,114 relative
relocations). The compile is gone now (AOT Cache, below). The agent
alone, with no tool: 8.8 ms. 3f8981e4 starts 0.9 ms later than d46ceb8f,
spread evenly over every part (not attributed).

### AOT Cache

Every traced process used to compile every program with a fresh LLJIT at
O3: 93% of a process's start under memleak (22 programs), almost all of it
the optimizer and code generation proper (one LLJIT per process would save
under 1.5%; `uprobe/remeasure-20261108`, startup-profile). Now the syscall
server compiles each program once, at `BPF_PROG_LOAD`
(`bpftime_progs_create_cached`, `bpftime_prog_cache.cpp`), into an AOT
object that agents link (`bpftime_prog_load_cached`, from
`instantiate_prog_handler_at`).

- The server registers the helpers an agent would through the same function
  (`register_prog_handler_helpers`: groups from the shared runtime config,
  typed map helpers chosen from shared memory, plus the uprobe impls' custom
  helpers as placeholders, from `uprobe_custom_helpers.hpp`, which Frida and
  trap register from too: keep them there), and prepares the program as
  `bpftime_prog_load` does (`prepare_load`: bindings, pending helpers, poison
  and dead-call rewrites).
- The object and its key are written into the new handler (`aot_insns`,
  `aot_key`) before it is published, so no agent sees half of one; nothing
  writes them later. Objects `bpftime-aot` stores have no key and agents
  ignore them.
- The key (`aot_cache_key`) is what the compiler sees: the VM, the map helper
  A/B mode, every helper registered with the VM by index and name
  (`register_vm_helper`: register through it, never `ebpf_register`
  directly), the inlined arrays' geometry (fd, value size, CPU count,
  entries, per-CPU), the maps taking the original helpers directly, which
  map value LDDWs are bound, and the instructions after the rewrites. An
  agent prepares the program itself and links the object only on an equal
  key; otherwise, or when linking fails, it writes the constants and
  compiles as before. Anything new that changes generated code must go into
  the key.
- Addresses of the loading process are symbols (`set_relocatable_map_addresses`,
  parent-owned llvmbpf patches): a map value LDDW is
  `__llvmbpf_pseudo_map_value_fd_<fd>_off_<off>`, defined from the retained
  binding (bound global data) or `map_val` at link time (unbound, where JIT
  code holds `map_val`'s result as a constant); an inlined array's value
  base is `__bpftime_array_value_base_<fd>`, its retained storage. The AOT
  compile inlines array lookups and re-optimizes as the JIT does, in the
  large code model (absolute addresses anywhere: movz/movk, as the JIT's
  constants). Helpers are linked by index from the loading process.
- Cached: LDDWs of constants, map fds and map values only (no map indexes,
  BTF ids, functions). Not used by trap-backend agents (programs run in
  SIGTRAP; `prepare_for_signal_execution` refuses AOT code).
  `BPFTIME_AOT_CACHE=0` in the server (no objects) or an agent (ignores
  them) turns it off.

Measured (`uprobe/startup-20261108`, checks on): a process starting under
memleak 308 -> 38 ms (bpf 0.7), with one program 22.5 -> 13.6 ms (bpf 0.5),
16 starting at once, the last 220 -> 80 ms (bpf 3); memleak's own set-up
432 -> 743 ms (the compile moved into the tool, once). The AOT code is not
slower than JIT code: output cost 0.98-1.03x, real tools within 1.5%, and
the same binaries with the cache off (aot-ab) are not faster;
funclatency-libbpf on one thread is 2.2% below dev 9c088441 with the cache
on or off (a difference of the builds, not attributed). The agent still
holds `shm_lifecycle_lock` from opening the segment until it has attached:
about 4.9 ms per process at once now (13 before); releasing it after
registering in the alive agent set would remove that (not done). What
remains of a start is mostly loading the 114 MB agent and LLVM in it.
Tests: `[aot-cache]` (another process image with the segment mapped
elsewhere, a fork child, keys that differ, a map replaced after compiling;
seven mutations in the commit messages).
