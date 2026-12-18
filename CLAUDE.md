# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

bpftime is a high-performance userspace eBPF runtime and general extension framework. It enables running eBPF programs in userspace for observability, networking, GPU, and other use cases, achieving up to 10x better performance than kernel eBPF for certain operations.

## Common Development Commands

### Build Commands

```bash
# Build with tests and all components (Debug mode)
make build

# Build release version
make release

# Build with LLVM JIT support
make release-with-llvm-jit

# Build with static library
make release-with-static-lib

# Clean build artifacts
make clean

# Build specific components
cmake --build build --target <target_name>
```

### Testing Commands

```bash
# Run all unit tests
make unit-test

# Run runtime tests only
make unit-test-runtime

# Run daemon tests only
make unit-test-daemon

# Build eBPF test programs (from runtime/test/bpf)
make -C runtime/test/bpf

# Run specific test binary
./build/runtime/unit-test/bpftime_runtime_tests
./build/daemon/test/bpftime_daemon_tests
```

### Running Examples

```bash
# Build example programs
make -C example/malloc

# Load and run eBPF program
export PATH=$PATH:~/.bpftime/
bpftime load ./example/malloc/malloc
bpftime start ./example/malloc/victim

# Attach to running process (requires sudo)
sudo bpftime attach <pid>
```

### Development Tools

```bash
# Install to system (after build)
sudo cmake --install build

# Build with specific features
cmake -Bbuild -DBPFTIME_ENABLE_IOURING_EXT=1  # IO uring support
cmake -Bbuild -DBPFTIME_LLVM_JIT=1           # LLVM JIT backend
cmake -Bbuild -DBPFTIME_ENABLE_MPK=1         # Memory Protection Keys
```

## Architecture & Code Structure

### Component Organization

The codebase is organized into distinct components that interact through well-defined interfaces:

1. **`vm/`** - Virtual Machine implementations
   - `vm-core/`: Core VM interface and abstractions
   - `llvm-jit/`: LLVM-based JIT/AOT compiler (high performance)
   - Supports multiple backends (LLVM JIT, ubpf)

2. **`runtime/`** - Core runtime functionality
   - `include/`: Public APIs and interfaces
   - `src/handler/`: Handler pattern for managing eBPF objects (programs, maps, links)
   - `src/bpf_map/`: Map implementations (hash, array, ringbuf, etc.)
   - `syscall-server/`: Intercepts eBPF syscalls for compatibility
   - `agent/`: Library injected into target processes

3. **`attach/`** - Event attachment mechanisms
   - `base_attach_impl/`: Abstract interface for all attach types
   - `frida_uprobe_attach_impl/`: Dynamic instrumentation via Frida
   - `syscall_trace_attach_impl/`: Syscall interception
   - `nv_attach_impl/`: CUDA/GPU event attachment

4. **`daemon/`** - System monitoring and kernel interaction
   - Monitors kernel eBPF operations
   - Can redirect to userspace runtime

5. **`bpftime-verifier/`** - Safety verification
   - Wraps PREVAIL verifier for userspace
   - Optional kernel verifier integration

### Key Architectural Patterns

1. **Shared Memory Architecture**: Uses boost::interprocess for zero-copy IPC between processes
   - Central `handler_manager` registry in shared memory
   - File descriptor abstraction for kernel compatibility

2. **Handler Pattern**: All eBPF objects (programs, maps, links) managed through handlers
   - Consistent interface for create/destroy/access
   - Enables cross-process object sharing

3. **Modular Attach System**: New event sources added by implementing `base_attach_impl`
   - Each attach type provides its own helpers
   - Supports custom context preparation

4. **VM Abstraction**: Multiple VM backends through common interface
   - Switch between interpreter/JIT/AOT transparently
   - Extensible helper function registration

### Important Files and Interfaces

- `runtime/include/bpftime.hpp`: Main runtime API
- `runtime/include/bpftime_shm.hpp`: Shared memory management
- `vm/vm-core/include/ebpf-vm.h`: VM interface
- `attach/base_attach_impl/base_attach_impl.hpp`: Attach interface
- `runtime/src/handler/handler_manager.hpp`: Central object registry

### Development Workflow

1. **Adding new functionality**: Check existing patterns in similar components
2. **Testing**: Add unit tests in component's test directory
3. **eBPF programs**: Use standard clang/libbpf toolchain, test with both userspace and kernel
4. **Performance**: Consider shared memory overhead, prefer batch operations

The architecture prioritizes performance (bypassing kernel), compatibility (same APIs as kernel eBPF), and extensibility (modular design for new features).

## Host-process safety invariants

Code loaded into a third-party process through `LD_PRELOAD`, runtime
injection, or a breakpoint/trap is a guest of that process. The host process
must keep running with its own semantics whenever bpftime itself fails. Every
invariant below is a review requirement: a change that weakens one must update
the tracking entry and the regression coverage in the same pull request.

1. **Never terminate the host.** No bpftime initialization, configuration,
   allocation, attach, or execution path may call `exit`, `_exit`, `abort`,
   `terminate`, or otherwise end the host because of an internal error.
   Return or record the error and disable only the affected bpftime
   operation. No C++ exception may cross an exported C or interposition
   boundary; catch at the boundary and fail open. Tracked residual sites are
   collected under issue #605. The text-segment transformer's `exit(1)`
   sites were removed in #761, which now returns the failure and leaves the
   untransformed segment running. A reinitialized global shm can still leave
   the agent-local `local_runtime_config` empty until `set_runtime_config`
   runs again; `get_runtime_config()` then dereferences an empty
   `std::optional` and can SIGSEGV the host
   (`runtime/src/bpftime_shm_internal.cpp`), a residual host-crash path
   tracked under #605.
2. **Fail open to the host operation.** When an interposed call, shim, or
   attach cannot be serviced, fall back to the original libc/syscall
   behavior (or skip the affected probe) instead of failing the host call.
3. **Leave host standard streams untouched.** Do not write to, close,
   redirect, or flush the host's stdin, stdout, or stderr unless the user
   explicitly selected console output (`BPFTIME_LOG_OUTPUT=console`). Route
   diagnostics and `bpf_trace_printk` through the configured bpftime sink;
   a sink setup failure falls back to a silent sink. A residual
   initialization-logging path is tracked under issue #692. When stdout is
   redirected and CI ends the process with an uncatchable `SIGKILL` timeout,
   fully-buffered output printed only after the run loop is lost; examples
   must emit their required contract output inside the loop and flush it
   (as in #799).
4. **Preserve host signal disposition.** Never replace a host signal handler
   without chaining to it or restoring the previous disposition. Trap/SIGTRAP
   handlers forward signals that do not originate from our breakpoints.
   Process-wide SIGSEGV handling for protected memory copies is opt-in,
   scoped to the protected-copy window, and rethrows faults that occur
   outside the window to the previous disposition.
5. **Fault-safe host memory access.** Helpers that dereference host pointers
   (`bpf_probe_read*`, `bpf_probe_write_user`, stack unwinding) must never
   dereference an unchecked pointer. A safe backend (`process_vm_readv`/
   `process_vm_writev`, a scoped signal-recovery backend, or a bounded stack
   snapshot) must be selected at build time; the bare-`memcpy` backend is an
   explicit, named opt-in for controlled benchmarks, never a silent default.
   Faults are reported as `-EFAULT`, never as a host crash. See the
   "Host memory access safety" section of `runtime/README.md`.
6. **Validate attach inputs against mapped extents.** Resolved hook
   addresses must be bounds-checked against the target module's mapped
   ranges before a trampoline is installed; malformed attach specs are
   rejected through the normal failure path. Tracked under issue #716.
7. **Admission of untrusted programs.** eBPF programs are externally
   supplied code. Where a verifier or helper whitelist exists, programs
   that fail it are rejected at load/link time; a rejected helper is never
   replaced with a silent no-op (load-time rejection of unregistered helper
   calls is implemented in #705). JIT compilation required for
   signal-context execution finishes before a probe is armed. The verifier
   is currently opt-in (`ENABLE_EBPF_VERIFIER`, default OFF) and
   kprobe-shaped sections are not yet verified; this gap is tracked in
   issue #699, and deployments that cannot verify probes must treat them
   as trusted.
8. **Restore global host state and release resources.** CPU affinity,
   signal masks, page permissions, and dynamic linker state touched by
   bpftime are restored on every exit path. Shared-memory ownership must
   leave no `/dev/shm` residue across process exit orders; tracked under
   issue #701. A forked child must stay inert until `execve`: stale
   Frida/shared-memory state in a single-threaded child can crash after a
   multi-threaded fork; the fork-guard behavior is covered by the bpftrace
   TRACE/INFO matrix in #802.
9. **Regression coverage is part of the invariant.** Each invariant needs
   a test that fails when it is violated: host exit status and default
   stdio silence under shm exhaustion, bad-pointer survival for every
   probe-read backend, signal chaining, attach bounds, and admission
   rejection. CI must observe the instrumented victim's real exit code;
   a victim segfault is a hard failure, never a retried flake
   (issue #743).

The syscall-trace transformer (`agent-transformer.cpp`) follows it too: an
agent that cannot be loaded, or lacks `injected_with_frida`, leaves the host
running untraced (it called `exit(1)` and dereferenced the missing symbol), and
its entry message is debug level (spdlog's default logger, before the stderr
logger is set, wrote it to the host's stdout). Test: "The transformer leaves
the host running when the agent is unusable".

## Trap and RISC-V backend constraints

Trap callbacks execute inside SIGTRAP. Runtime-managed BPF links must reject
programs whose concrete helper implementations have not been audited as
async-signal-safe, and must finish JIT compilation before arming a probe.
Other attach backends retain their existing helper support. Never replace a
rejected helper with a silent no-op. Native/opaque callbacks are responsible
for satisfying the same signal-safety contract themselves.

RISC-V trap validation must include a real 4-byte instruction at an address
congruent to 2 modulo 4, with assertions on both instruction width and the
three-phase write counter. Test late dlopen after worker threads already exist,
and permission failures during arm, disarm and rollback. QEMU results do not
establish native concurrent patch/restore behavior.

## Repository Documentation

Keep cross-cutting constraints in this file; keep detailed component design
next to the code in that component's `README.md`
(see `attach/trap_uprobe_attach_impl/README.md` for the established format,
including its Host process contract section). Do not create a root `docs/`
directory and do not commit pull-request review artifacts. The main README
stays user-facing and does not host maintenance invariants.

`CLAUDE.md` holds the rules a change must keep; each subsystem section here is a short rule
list with a pointer. The history behind a rule, measurements, result paths and test lists
belong in the component README it points to ("Implementation notes"); add new detail there,
not here.

## Syscall Interception and Seccomp Layering

Syscall interception has three independent layers. Keep them physically
separate; do not merge mechanisms that intercept at different points.

1. **`runtime/syscall-server/` - the fake kernel.** It owns the only
   fd/mmap resource ledger and emulated syscall state. Anything it does not
   emulate must fall through to the real syscall (`call_original()`). It does
   not include any `attach/` header and must stay buildable without the agent.
   When it needs seccomp, it implements its own small, self-contained seccomp
   hook inside this directory; it must not reach into an attach implementation.
2. **`attach/` - BPF event sources.** Each attach mechanism is a module under
   `attach/` that is linked into `bpftime-agent` (see
   `runtime/agent/CMakeLists.txt`); attach implementations are not standalone
   shared objects. A seccomp-based attach mechanism lives in its own
   `attach/seccomp_attach_impl/` module and is linked into the agent like every
   other attach impl. It produces events for BPF programs and reaches the fake
   kernel only through the `get_call_hook()` / dispatcher function-pointer seam,
   never by linking `bpftime-syscall-server` directly.
3. **`attach/text_segment_transformer/` - Frida/libc binary rewriting only.**
   It exists solely because the Frida trampoline must run before the agent and
   hijack `__libc_start_main`. Seccomp code does not belong here; do not add
   seccomp filters, workers, or resource tables to this module.

The two seccomp implementations are deliberately separate because they serve
different masters: the syscall-server version intercepts to emulate resources
without an agent; the attach version intercepts to feed BPF callbacks inside
the agent. Do not unify them into one shared implementation.

Cross-layer coupling is allowed only through the existing function-pointer
seam (`get_call_hook`/`set_call_hook`). No new link dependency or `#include`
may cross the syscall-server / attach boundary.

## Change Size and Scope Discipline

- Make the smallest change that satisfies the task. Prefer deleting dead or
  duplicated code over adding new code.
- Do not modify files unrelated to the change. A refactor that moves a module
  must touch only that module, its build target, and the docs describing it;
  leave neighboring modules, formatting, and unrelated call sites untouched.
- Do not duplicate state or helpers that already exist in another layer. In
  particular, never keep a second fd/mmap ledger outside `syscall-server`.
- Before introducing a structure, enum, or register-layout type, check for an
  existing shared definition and reuse it instead of declaring a parallel one.

## Ordinary Array JIT Specialization

- Specialization is automatic for eligible LLVM JIT programs (`BPFTIME_ARRAY_JIT_INLINE` is
  obsolete). Unknown handles, non-array calls and custom or diagnostic helpers keep the exact
  original helper; programs with unsupported LDDW relocations, CUDA, MPK or indirect helper
  calls stay on the original path. Interpreter and AOT get no JIT bindings.
- Direct map-value LDDWs only on the kernel's terms (a single-element ordinary array, the offset
  inside the value); a bound program never resolves global data through `map_val(fd)`.
- Generated addresses are owned, never cached from a reusable FD. No mutex or reference
  increment in the inlined hit path; handler mutation and reference acquisition take the named
  map-binding mutex, and atfork handlers never take the shared one. The `bpftime_bound_*`
  helper names are reserved for this contract.
- Miss fallbacks and standard update/delete resolve the same pinned array as the inlined
  lookup, also after FD reuse. The atfork prepare handler takes one reference per binding for
  the child, and the parent never returns them. All native VM consumers use the one generated
  descriptor header. Bound programs reject signal (trap) use.
- Per-CPU arrays: call helper 8 once per in-range lookup (never cache it or mark it pure) and
  check the CPU against the allocation's CPU count before forming a result.
- The llvmbpf changes are parent-owned patches on generated files, never submodule edits; a
  patch conflict must fail configuration. Measure with workloads that consume lookup values.

Details: `vm/README.md`, "Ordinary Array JIT Specialization".

## Software Perf Event Output

- A sample that does not fit returns `-ENOSPC` and is reported by a `PERF_RECORD_LOST`
  published with the next sample that fits; a loss is never discarded silently. Output without
  a mapped ring returns `-ENOSPC`, uncounted (as the kernel).
- Wakeups follow the consumer's `perf_event_attr` (perf) and `bpf_ringbuf_commit`'s rule
  (ringbuf). The producer fences and loads `waiters` and wakes only when it is non-zero: keep
  both fences. `bpftime_epoll_wait` never masks or collects signals; a handler ends its wait
  with EINTR.
- Producer shards are matched by pid, tid and pid namespace, and the per-thread caches carry a
  fork generation: keep all of it (fork children, containers). Reclaim only shards of the own
  pid namespace, rate-limited. Write the overflow shard only under `overflow_lock`.
- Identities: the aarch64 clone hook (`note_clone_syscall`) bumps `bpftime_identity_epoch` and
  makes no system call; an identity older than the epoch is read again and cached only if its
  pid is `process_pid`.
- Ringbuf: submit reads the owner slot from the header before the exchange, publishes with one
  exchange and releases the slot only if the record was still BUSY; no ownership check before
  the exchange. The header's second word is the tag (map fd and owner slot); any reserve check
  that uses the consumer position must allow a stale one.

Details: `runtime/src/bpf_map/README.md`, "Software Perf Event Output".

## Credential Cache

- `bpf_get_current_uid_gid` caches only while all eight set*id interposers resolve to the
  agent's hooks; keep both invalidation paths (the hooks and the atfork child handler); a filler
  re-checks the generation after storing. Raw set*id system calls are not observed: do not
  claim otherwise, and do not add the helper to the async-signal-safe list for this cache.

Details: `runtime/README.md`, "Credential Cache".

## Uretprobe Stacks

- `generate_stack` falls back to the Gum invocation's CPU context; `on_leave` does not set the
  thread-local. The aarch64 frame-pointer walk reads only inside the thread's stack, upwards
  and aligned, with PAC stripped: never read through an unchecked x29, and do not write the
  strip as a naked asm function.

Details: `attach/frida_uprobe_attach_impl/README.md`, "Uretprobe Stacks".

## Process Exit

- Once `global_shm_released` is set, `bpftime_prog_exec` returns `-ENODEV` and every
  syscall-server interposer passes the call to libc; any new exit-time path must respect it.
  Logs after spdlog's teardown are dropped (`bpftime_quiet_logger_at_exit`): install loggers
  through `bpftime_set_logger`.

Details: `runtime/README.md`, "Process Exit".

## Syscall Server Fork Children

- A child forked before the server started passes every call to libc; a child of a started
  server keeps the inherited state and closes only its own fd of an inherited object.

Details: `runtime/syscall-server/README.md`, "Syscall Server Fork Children".

## Hash Map Update Flags

- `fix_size_hash_map_impl` follows the kernel htab's flags (`EEXIST`, `ENOENT`, `E2BIG`,
  `EINVAL`, as -1 plus errno), with the existence check in the same walk under the stripe lock;
  `BPF_F_LOCK` is still ignored.

Details: `runtime/src/bpf_map/README.md`, "Hash Map Update Flags".

## Hash Map Concurrency

- The hash map locks itself (`should_lock = false`): callers never take the handler's map lock
  for it.
- Lookups take no lock and write nothing shared; they re-check the element's word and the link
  they came through: keep both checks. `lookup_read` readers on 4-byte-key maps use acquire
  loads, never memcpy. Writers lock only the key's stripe; lock order is stripe, then free
  list, never the reverse. Never copy into a caller's buffer while holding a stripe lock.
- Inserts write key and value after a release fence, then `next`, the word (release), the head
  (release).
- An update of an existing key replaces its element through the stripe's spare, never in
  place; a delete unlinks before it retires the element. Values are aligned (8 for values of
  8 bytes or more).
- The per-map hash seed stays (`BPF_F_ZERO_SEED` / `BPFTIME_HASH_ZERO_SEED` only for trusted
  keys). The inline `bpftime_spin_lock` protocol is for aarch64 glibc only; elsewhere
  `pthread_spin_lock`.

Details: `runtime/src/bpf_map/README.md`, "Hash Map Concurrency".

## llvmbpf Local Call Overlay

- `compiler_local_call.cpp` is generated in the build tree from a patch; conflicts fail
  configuration. A bpf-to-bpf call moves r10 by one frame (`STACK_SIZE * 8`); a GPU program
  without such calls gets one frame.

Details: `vm/README.md`, "llvmbpf Local Call Overlay".

## Failed JIT Compiles

- A failed compile marks the program `jit_failed` (logged once, `-ENOEXEC`), never retried per
  call (LLVM VM; VMs with an interpreter fall back to it). Calls libbpf poisoned go to the poison slot; calls to missing helpers proven
  unreachable (frozen read-only constants) go to the dead-call slot; reachable ones are refused
  at load. `load_aot_object` registers both slots too. A frozen map refuses syscall writes.
  Keep `reachable_instructions` conservative: anything unmodeled is unknown, callees and
  callbacks are entries.

Details: `vm/README.md`, "Failed JIT Compiles".

## Stack Trace Map

- Follows the kernel's `__bpf_get_stackid` (truncate, zero-pad, `-EEXIST` unless
  `BPF_F_REUSE_STACKID`, `-EFAULT` with no frame left; errors stay negative). Never free a
  trace record before the map is destroyed (a delete clears the count). Writers clear the
  count, write frames and hash, then store the count (release); lock-free readers load it
  (acquire) and match only through the hash, compared before the frames; anything else takes
  the lock.

Details: `runtime/src/bpf_map/README.md`, "Stack Trace Map".

## aarch64 System Call Rewriting

- Every register but x0 is preserved across a rewritten `svc` (x0-x30, NZCV, FPSR, FPCR,
  q0-q31); `rt_sigreturn`, `clone` and `clone3` take the gate's direct path.
- The hook runs on a per-thread stack of its own; keep the live-frame marker and the
  `sigaltstack` check. Below the application's sp it writes 32 bytes (96 with the sigaltstack
  check); a thread's first traced call still runs on the caller's stack. Offer a hook stack for
  reuse only if the exiting thread mapped it and it is not `shared`.
- Rewrite only `SHF_EXECINSTR` sections of the mapped file (same device and inode; the inode
  alone on btrfs); never `MAP_SHARED` code, `[stack]`, `syscall_addr`,
  `__kernel_rt_sigreturn`, trampoline regions or the agent's namespace (loaded inside
  `unhooked_scope`). Patch each site with one aligned word store plus an I-cache flush. A
  failure skips the site or mapping and logs; it never ends the host.
- Rescans run inside ld.so's dlopen with the loader lock held: never call `dl_iterate_phdr`,
  `dlsym` or `dlopen` there. Keep the hook's unwind information and the forced-unwind
  rethrow; keep the asm in file-scope blocks and `syscall_hooker_cxx` `used` (LTO drops them).

Details: `attach/text_segment_transformer/README.md`, "aarch64 System Call Rewriting".

## aarch64 Lazy System Call Rewriting (seccomp, research)

- `BPFTIME_SYSCALL_LAZY=1` is research only: its seccomp filter cannot be removed, so while
  active the hook refuses `execve`/`execveat`. The SIGSYS handler uses raw system calls and
  fixed storage only; keep the fork handlers' order (`rescan_mutex`, then the patch lock). Our
  traps carry data 0xb7e5; forward any other SIGSYS. `lazy_rewrite_site` never patches the
  hook's own svc or the allowed ranges; keep SIGSYS out of the application's masks; forget the
  cached mapping after every call that changes mappings.

Details: `attach/text_segment_transformer/README.md`, "aarch64 Lazy System Call Rewriting (seccomp, research)".

## System Call Hook Re-entrancy

- `in_hook` (initial-exec TLS) sends the hook's own system calls straight to the kernel; keep
  it initial-exec and keep `syscall_hooker_cxx`'s common path short (mapping calls out of
  line).

Details: `attach/text_segment_transformer/README.md`, "System Call Hook Re-entrancy".

## x86-64 System Call Hook Registers

- The zpoline hook leaves every register as the kernel would (only rax, rcx and r11 change):
  argument registers saved and restored, vector state with XSAVE, the frame below the red
  zone. Never rewrite without OS-enabled XSAVE; keep `bpftime_xsave_area_size` defined in the
  asm.

Details: `attach/text_segment_transformer/README.md`, "x86-64 System Call Hook Registers".

## Agent Namespace And pthread Keys

- The agent's pthread keys stay below 32. Register fork handlers through
  `bpftime::register_fork_handlers` (from static initializers only), never `pthread_atfork`
  alone: the agent's own libc does not run on the application's fork. Register
  `bpftime_agent_fork_hook` with the main libc exactly once.

Details: `attach/text_segment_transformer/README.md`, "Agent Namespace And pthread Keys".

## System Call Dispatch

- `dispatch_syscall` must not allocate on the untraced path: the override callback is set only
  around programs and captures one pointer. Numbers outside the 512-entry lists run only global
  programs.

Details: `attach/syscall_trace_attach_impl/README.md`, "System Call Dispatch".

## Path Helpers

- `bpftime_get_abs_path` (1003) and `bpftime_path_join` (1004) are always built, in the ufunc
  group.

Details: `runtime/README.md`, "Path Helpers".

## Per-CPU Hash Maps

- Keys live in a `bpftime_hash_map`, values in slots; nothing takes the handler's map lock, the
  pool lock only for inserting or deleting a key, and `BPF_NOEXIST` looks the key up first. A
  delete returns the slot to the pool and frees nothing; updates of an existing key write
  under the key's stripe lock.
- Per-CPU maps hold `bpftime_cpu_index_limit()` values, packed at `value_size` and indexed by
  CPU number (the JIT depends on it), and check the current CPU on every path. Through `bpf()`
  they copy one slot per CPU in the possible mask (not highest + 1), each rounded up to 8 bytes.
- Map creation checks sizes as Linux 6.8 does for hash, array and queue/stack maps; allocation
  failures are `ENOMEM`; a handler is removed whatever `map_init` throws.

Details: `runtime/src/bpf_map/README.md`, "Per-CPU Hash Maps".

## Cgroup Array And bpf_current_task_under_cgroup

- Slots store cgroup v2 paths, not fds; never do file I/O under the map lock; fork children
  reopen the per-thread proc fds.

Details: `runtime/src/bpf_map/README.md`, "Cgroup Array And bpf_current_task_under_cgroup".

## bpf_trace_printk Output

- Never write the host's stdio unless `BPFTIME_TRACE_PRINTK_OUTPUT` selects it; the helper
  returns the formatted length.

Details: `runtime/README.md`, "bpf_trace_printk Output".

## Shared Memory Size And bpf() Failures

- A `bpf()` or `perf_event_open()` that bpftime handles and that fails in userspace returns -1
  with `ENOMEM` (`EINVAL` for other exceptions); never fall back to the kernel. The segment is
  committed memory, not a sparse limit.

Details: `runtime/syscall-server/README.md`, "Shared Memory Size And bpf() Failures".

## Probe Reads

- With `ENABLE_PROBE_READ_CHECK` (the default) probe reads go through `process_vm_readv` and
  return `-EFAULT` on a bad pointer; a fault zeroes the whole destination, and string reads
  zero the bytes past the NUL.

Details: `runtime/README.md`, "Probe Reads".

## Rate-Limited Runtime Errors

Errors on paths that run per event (helpers, map access from programs, probe
dispatch, `bpftime_prog_exec`, stack generation, unsupported-map dispatch) use
`BPFTIME_LOG_ERROR_RATELIMITED` / `BPFTIME_LOG_WARN_RATELIMITED`
(`attach/base_attach_impl/bpftime_ratelimited_log.hpp`): each call site logs
its 1st, 10th, 100th, ... occurrence with the count, one relaxed atomic
increment per error. Use them for any new per-event diagnostic; load-time and
control-plane errors keep plain `SPDLOG_*`. The format must be a literal.
The logging is a cold, non-inlined template taking the arguments by value
(and file/line as plain values); never inline it or capture locals by
reference: the inlined version made `bpf_probe_read` take a stack-protector
canary on every call (+31% probe read, +27% probe write in the full ten).

## Agent Start-up

- Only an injected agent retries for the segment; a preloaded one looks once unless
  `BPFTIME_AGENT_SHM_WAIT_MS` is set.

Details: `runtime/README.md`, "Agent Start-up".

## AOT Cache

- Register helpers through `register_vm_helper`, never `ebpf_register` directly, and put
  anything that changes generated code into the AOT key. The uprobe impls' custom helpers come
  from `uprobe_custom_helpers.hpp`. Trap-backend agents do not use AOT objects.
- Write `aot_insns` and `aot_key` before the handler is published, never later. An AOT object
  holds no address of the loading process (relocation symbols instead); cache only programs
  whose LDDWs are constants, map fds or map values.

Details: `runtime/README.md`, "AOT Cache".

## Agent Work Is Invisible To Probes

- Wrap new agent-side work on the host's threads in `agent_internal_section`; agent threads
  ignore probes for their lifetime; make Gum's thread context with `ensure_gum_thread_context`
  before an unguarded Gum call.

Details: `attach/frida_uprobe_attach_impl/README.md`, "Agent Work Is Invisible To Probes".

## Detaching Uprobes While The Process Runs

- Never ask Gum to detach or revert while the process runs: swap the hook slot's `dispatch` and
  wait for the grace period; free an attach or program only after it. The replacement reads only
  the dispatch's `override_attach`; override return values are per call, never in the shared
  entry; never drop the first slot's interceptor reference. Slots are keyed by the address Gum
  instruments (jumps followed). `frida_attach_impl` is not thread-safe.

Details: `attach/frida_uprobe_attach_impl/README.md`, "Detaching Uprobes While The Process Runs".

## Daemon Tracer Programs

- Drop syscall tracepoints the kernel lacks; follow `dup`/`dup2`/`dup3`/`fcntl` in the fd table
  (perf fds are not copied);
  write back exactly the bytes read from the loader's memory; never index the handler table by
  kernel ids.

Details: `daemon/README.md`, "Daemon Tracer Programs".

## Kernel-User Proxy Maps

- Never store descriptors or value buffers in the shared proxy objects (the array proxy still
  keeps its fd and mmap there: a known exception); each process opens a kernel map once.

Details: `runtime/src/bpf_map/README.md`, "Kernel-User Proxy Maps".

## CUDA Attach: Load-Time Substitution

- Substitution needs every probe attached before cudart loads the fatbin. Agent-side CUDA set-up
  before the load hook uses the driver API only (never initialize cudart). Lock order:
  `late_bootstrap_mutex` before `load_substitution_mutex`. Any failure loads the original
  image. Never free a substituted image (the driver keeps pointing into it). Every pass gates
  its probe functions (`gate_probe_function`); the last detach switches them off through
  `__bpftime_probes_enabled`, a `.const` word (a global costs a load in every probe call).
- Helpers 0502/0509/0510/0511 in probe functions become register reads at patch time
  (`route_function_body`); a block that is not a plain call keeps the call.
- A patched module's `.version` is the highest of its parts' (`filter_out_version_headers_ptx`),
  never the trampoline's alone; `rewrite_ptx_target` only raises it.
- At load time a fatbin goes to extraction only if the driver finds a probed kernel in its
  original load (`cuLibraryGetKernel` in `load_library_with_probes`); keep that check before
  `patched_image_for_fatbin`. The late-attach path (`bootstrap_existing_fatbins`) still extracts
  every fatbin with PTX.
- The CUDA module cache (`nv_module_cache.hpp`) reads only entries of the effective user (its
  directory and file owned by the user, not group- or other-writable, no links) whose sha256
  checks; its key holds everything that changes the code (PTX, SM, options, compiler version and
  library); any cache error compiles as before; the PTX override bypasses it.
- A probed kernel is capped (`.maxnreg`, `nv_reg_cap.hpp`) only when the load-time check recorded
  the original's registers and, at the kernel's declared block size, the patched registers give
  fewer blocks per SM than the original's (limits read from the device); no declared size, no
  cap. Kept only without extra spills; the cap's inputs (originals, limits) are in the cache key.

Details: `attach/nv_attach_impl/README.md`, "CUDA Attach: Load-Time Substitution".

## CUDA Attach: Host Calls And GPU Ringbuf

- The trampoline and the host share `trampoline/gpu_helper_protocol.h`; after changing it,
  regenerate `trampoline_ptx.h` (`make -C attach/nv_attach_impl/trampoline CLANG=clang++-16
  ../trampoline_ptx.h`). Keep the host-call orders (module lock, `occupy_flag`, `membar.sys`,
  `flag1`/`flag2`).
- The watcher waits by `cuda_watcher_policy.hpp`. No launch note for a stream being captured;
  `any_running` only try-locks; the watcher thread runs in relaxed capture mode.
- Lanes of a warp take the host-call lock in turn (no intra-warp spin). Map lookups return NULL
  for host memory the GPU cannot reach; the watcher makes the primary context current at start.
- The agent launches its own kernels only through `probed_launch_activity::agent_launch` (the
  record stream's delivery, in `gpu_maps/deliver`, through the host's `own_launch`, which bpftime
  maps to it); the
  `cuLaunchKernel` hook passes such a launch to the original before any other step (its
  probed-code check waits for `load_substitution_mutex`).
- The blocking driver copies and frees (`nv_attach_prewait_hooks`, 18 functions) pre-wait
  through `gpu_maps` (`prewait_*`) before the original call; keep each call's wait (copies:
  their stream, legacy or per-thread; frees: the context; asynchronous copies only into
  pageable memory) and the replacement in the driver (cudart reaches it via cuGetProcAddress).
- The record stream's scan kernel strides over the records written; launch it with
  `scan_blocks(E)` (at most the default size's 128 blocks), never a grid that grows with E.
- The consume step copies staging in bulk (`enqueue_slots`): a staging slot and a queue entry
  keep the same layout (8-B word + S payload); never write past the room computed for the pass.
- The pass guard counts the delivering thread's CPU time and never puts a pass past the time
  half of E fills at the last pass's rate (between switch launches): records before CPU.
- GPU ringbuf: write the record, `membar.sys`, then publish the tail; drop oversize records;
  the drain reads the tail (acquire) and stores each head (release) after reading; one poller
  per map.
- GPU array maps: a thread or key beyond the map gets NULL / `-E2BIG` with one warning. Inline
  1532 lookups warn for threads on the CPU at launch (graph launches unchecked) and give a key
  past the map NULL without a warning.

Details: `attach/nv_attach_impl/README.md`, "CUDA Attach: Host Calls And GPU Ringbuf".

## CUDA Attach: Effects On The Application

- The agent's CUDA code must not change process state (no `setenv`, no `setlocale`, no files
  left in `/tmp` unless `BPFTIME_CUDA_KEEP_PTX=1`). The one thing it keeps on disk by default is
  the CUDA module cache (`~/.cache/bpftime/cuda-modules`, off with `BPFTIME_CUDA_MODULE_CACHE=0`).
  Without a usable GPU only CUDA attach is disabled, never the agent.

Details: `attach/nv_attach_impl/README.md`, "CUDA Attach: Effects On The Application".

## GPU Map Model Layer (gpu_maps)

- `gpu_maps/` is the submodule plsy1/gpu-maps: change the layer there and move the submodule;
  never edit it in place here. bpftime sets its `GPU_MAPS_WITH_CUDA` from the CUDA attach.
- `gpu_maps/` includes no bpftime header: its CMake targets see only `gpu_maps/` (and CUDA's
  headers for `deliver`). The layer reaches its host only through `gpu_maps/host/gpu_maps_host.h`
  (set once, before the first block or hash copy; bpftime: `recstream_agent::install_host`); its diagnostics go
  to the host's sink, never the application's stdio. Recognizing map operations in llvmbpf's PTX stays in
  `attach/nv_attach_impl/nv_thread_local_routing.cpp`; the emitters take values and register
  names, never llvmbpf text.
- A change to an emitter or a device source must keep the patched PTX of the reference probe
  objects as intended (byte-identical for a move); regenerate the checked-in PTX headers after
  changing a device source or a layout header.
- 1534 wait-when-full mode (map flag `nv_gpu_record_stream_map_impl::F_WAIT`, 1 << 30): the
  patched text gets `recwait_ptx.h` only when a call on such a map is routed; maps without the
  flag keep their text. The layer's overflow drainer makes no CUDA call while it runs; keep the
  host's sync listener on the application's thread (it launches the partial-round flush) and
  `own_sync_begin`/`own_sync_end` per thread.

Details: `gpu_maps/README.md` (the layer) and `runtime/src/bpf_map/gpu/README.md`, "The gpu_maps
layer" (bpftime's side, implementation notes).

## GPU Device Hash Map (1533)

- `gpu_maps/layout/gpu_devhash_layout.h` is the only definition of the
  layout; regenerate the PTX after changing it or `devhash/devhash.cu`
  (`make -C gpu_maps/layout/devhash`, and the trampoline as above).
- The trampoline stays sm_61-legal; the device functions (sm_70) go only into modules compiled
  for the device's architecture. The devhash text goes before the module's first function.
- Copies are made in the pre-pass (`prepare_device_hash_copies`), never under
  `map_binding_mutex` and never after a CUDA link of that init exists;
  `get_gpu_map_extra_buffer` and `get_gpu_map_max_thread_count` only read the cache.
- The claim check tests the claim's byte against each fdinfo lock line's range (the kernel
  merges a description's adjacent locks), never only a line's start.
- GPU tests run each configuration in a child process under a deadline; Catch test names must
  not contain commas.
- A constant key gets a `.const` word only when it is live at patch time (a live header never
  changes in a block's life); never give other keys a word to bind later (every miss would read
  it). A delivery reads the reservation count (acquire, its own kernel) before any directory
  read, and skips the directory only when that count equals the last full delivery's and that
  delivery left no claiming slot: keep both orders.

Details: `runtime/src/bpf_map/gpu/README.md`, "GPU Device Hash Map (1533)".

## Map Usage Counters

- `BPFTIME_ENABLE_MAP_USAGE_STATS` is off by default; never measure performance with a counting
  build.

Details: `runtime/src/bpf_map/README.md`, "Map Usage Counters".
