# bpftime Virtual Machine (VM) Architecture

The bpftime VM subsystem provides a high-performance, modular framework for executing eBPF programs in userspace. It features multiple execution backends, advanced optimization capabilities, and seamless integration with the bpftime runtime system.

## Architecture Overview

The VM subsystem employs a layered architecture with clean abstractions:

```
┌─────────────────────────────────────────────────────────────┐
│                    External Consumers                        │
├─────────────────────────────────────────────────────────────┤
│                 VM Core API (C Interface)                    │
│                    (vm-core/ebpf-vm.h)                      │
├─────────────────────────────────────────────────────────────┤
│              Compatibility Layer (C++ Interface)             │
│                 (compat/bpftime_vm_compat.hpp)              │
├─────────────┬─────────────────┬─────────────────────────────┤
│  LLVM JIT   │   uBPF Backend  │   Future Backends...        │
│  Backend    │                 │                              │
└─────────────┴─────────────────┴─────────────────────────────┘
```
See [example/main.cpp](example/main.cpp) for how to use it.

## Build

Build the vm only:

```sh
make build-llvm # build llvm backend
make build-ubpf # build ubpf backend
```

see [llvm-jit/README.md](llvm-jit/README.md) for how to use the LLVM JIT backend.

You can also build the llvm JIT/AOT for eBPF as a standalone library in it's own directory:

```sh
sudo apt install llvm-15-dev
cd llvm-jit
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target all -j
```

You can see the cli for how to use [AOT compile](cli/README.md).

see [ubpf-vm/README.md](ubpf-vm/README.md)

## cli for VM only.

A tool for loading and running eBPF programs in the VM only.

```console
$ bpftime-cli
Usage: build/vm/cli/bpftime-cli <path to ebpf instructions> [path to memory for the ebpf program]
```

See [cli](cli/README.md) for more details. Since cli is dependent on libbpf for loading eBPF programs, you need to compile it from the project root:

```sh
make release-with-llvm-jit
```

See [.github/workflows/test-aot-cli.yml](../.github/workflows/test-aot-cli.yml) for more details.

## Components

### 1. VM Core (`vm-core/`)

The VM core provides the primary C API interface for external consumers. It acts as a thin wrapper that delegates to the compatibility layer while maintaining a stable C ABI.

**Key Files:**
- `include/ebpf-vm.h` - Main C API header
- `src/ebpf-vm.cpp` - API implementation

**Core Functions:**
```c
// VM lifecycle management
struct ebpf_vm *ebpf_create(const char *vm_name);
void ebpf_destroy(struct ebpf_vm *vm);

// Code loading and execution
int ebpf_load(struct ebpf_vm *vm, const void *code, uint32_t code_len, char **errmsg);
int64_t ebpf_exec(struct ebpf_vm *vm, void *mem, size_t mem_len, int64_t *result);

// Compilation
ebpf_jit_fn ebpf_compile(struct ebpf_vm *vm, char **errmsg);
```

### 2. Compatibility Layer (`compat/`)

The compatibility layer provides a unified C++ abstraction for different VM backends. It implements a factory pattern for dynamic backend registration and selection.

**Key Classes:**
- `bpftime_vm_impl` - Abstract base class for VM implementations
- Factory registry for backend registration

**Key Features:**
- Pluggable VM backends
- Unified error handling
- Helper function management
- LDDW (Load Double Word) instruction support

### 3. LLVM JIT Backend (`llvm-jit/`)

High-performance JIT/AOT compiler using LLVM infrastructure. This is the primary backend for production use.

**Architecture:**
```
eBPF Bytecode → LLVM IR → Optimization Passes → Native Code/PTX
```

**Key Components:**
- `llvm_bpf_jit.hpp` - Main JIT compiler class
- `compiler.cpp` - eBPF to LLVM IR compiler
- `optimizer.cpp` - LLVM optimization passes
- `native_code_gen.cpp` - Native code generation
- `ptx_code_gen.cpp` - CUDA PTX generation

**Features:**
- Just-In-Time (JIT) compilation
- Ahead-Of-Time (AOT) compilation  
- CUDA/GPU support via PTX
- Aggressive optimizations
- Helper function inlining

### 4. uBPF Backend (`compat/ubpf-vm/`)

Lightweight interpreter and basic JIT backend based on the uBPF project.

**Features:**
- Simple interpreter mode
- Basic JIT compilation
- Lower memory footprint
- Compatibility fallback

**Limitations:**
- Helper function ID remapping (uBPF supports only 64 helpers)
- Less optimization compared to LLVM backend
- No GPU support

## Design Patterns

### Factory Registration Pattern

VM backends self-register at library load time:

```cpp
// In each VM backend implementation
__attribute__((constructor)) 
static inline void register_llvm_vm_factory() {
    register_vm_factory("llvm", []() -> std::unique_ptr<bpftime_vm_impl> {
        return std::make_unique<llvm_bpf_jit>();
    });
}
```

### Abstract VM Interface

The `bpftime_vm_impl` base class defines the complete VM interface:

```cpp
class bpftime_vm_impl {
public:
    // Core operations
    virtual int load_code(const void *code, size_t code_len) = 0;
    virtual int64_t exec(void *mem, size_t mem_len, int64_t &result) = 0;
    virtual precompiled_ebpf_function compile() = 0;

    // Helper management
    virtual void register_external_function(size_t index, 
                                          const std::string &name,
                                          external_function_t fn) = 0;

    // Advanced features
    virtual std::vector<uint8_t> do_aot_compile() = 0;
    virtual std::optional<std::vector<std::string>> do_get_ptx() = 0;
};
```

### LDDW Helper System

Support for eBPF's Load Double Word instruction with configurable callbacks:

```cpp
struct lddw_helpers {
    int (*map_by_fd)(uint32_t fd);      // FD to map address
    int (*map_by_idx)(uint32_t idx);    // Index to map address
    int (*map_val)(uint64_t map_ptr);   // Map to value address
    int (*var_addr)(uint32_t idx);      // Variable address lookup
    int (*code_addr)(uint32_t idx);     // Code address lookup
};
```

## VM Backends

### Backend Comparison

| Feature | LLVM JIT | uBPF |
|---------|----------|------|
| JIT Compilation | ✓ (Advanced) | ✓ (Basic) |
| AOT Compilation | ✓ | ✗ |
| Interpreter | ✗ | ✓ |
| GPU Support | ✓ | ✗ |
| Helper Inlining | ✓ | ✗ |
| Performance | Excellent | Good |
| Memory Usage | Higher | Lower |
| Compile Time | Slower | Faster |

### Selecting a Backend

```c
// Create VM with specific backend
struct ebpf_vm *vm = ebpf_create("llvm");  // High performance
struct ebpf_vm *vm = ebpf_create("ubpf");  // Lightweight
```

## API Reference

### Core VM Operations

#### Creating and Destroying VMs

```c
// Create a VM instance with specified backend
struct ebpf_vm *ebpf_create(const char *vm_name);

// Destroy a VM instance and free resources
void ebpf_destroy(struct ebpf_vm *vm);
```

#### Loading and Executing Code

```c
// Load eBPF bytecode into the VM
int ebpf_load(struct ebpf_vm *vm, 
              const void *code, 
              uint32_t code_len, 
              char **errmsg);

// Execute loaded program
int64_t ebpf_exec(struct ebpf_vm *vm, 
                  void *mem,        // Memory buffer
                  size_t mem_len,   // Buffer length
                  int64_t *result); // Execution result
```

#### Compilation

```c
// JIT compile to native function
ebpf_jit_fn ebpf_compile(struct ebpf_vm *vm, char **errmsg);

// Enable/disable bounds checking
void ebpf_set_pointer_secret(struct ebpf_vm *vm, uint64_t secret);
void ebpf_toggle_bounds_check(struct ebpf_vm *vm, bool enable);
```

### Helper Function Management

```c
// Register external helper function
int ebpf_register(struct ebpf_vm *vm, 
                  unsigned int idx,      // Helper ID
                  const char *name,      // Function name
                  external_function_t fn); // Function pointer

// Unregister helper function
int ebpf_unregister(struct ebpf_vm *vm, unsigned int idx);
```

### Advanced Operations

```c
// Set LDDW instruction helpers
void ebpf_set_lddw_helpers(struct ebpf_vm *vm,
                          int (*map_by_fd)(uint32_t),
                          int (*map_by_idx)(uint32_t),
                          int (*map_val)(uint64_t),
                          int (*var_addr)(uint32_t),
                          int (*code_addr)(uint32_t));

// AOT compilation
int ebpf_aot_compile(struct ebpf_vm *vm,
                    struct ebpf_aot_options *options,
                    uint8_t **elf_buffer,
                    size_t *elf_size);
```

## Advanced Features

### GPU Execution Support

The LLVM backend supports generating PTX code for NVIDIA GPUs:

```cpp
// Get PTX code for GPU execution
auto ptx_code = vm->do_get_ptx();
if (ptx_code.has_value()) {
    // Use PTX code with CUDA runtime
}
```

### Ahead-Of-Time (AOT) Compilation

Pre-compile eBPF programs to ELF objects:

```cpp
// Generate AOT compiled bytecode
std::vector<uint8_t> aot_bytecode = vm->do_aot_compile();

// Save to file for deployment
std::ofstream out("program.o", std::ios::binary);
out.write((char*)aot_bytecode.data(), aot_bytecode.size());
```

### Inline Map Operations

The LLVM backend supports inlining map operations for zero-overhead access:

```cpp
// Configure inline maps
vm->set_inline_map(map_fd, map_ptr);

// Map operations become direct memory accesses after JIT
```

## Performance Optimizations

### LLVM Optimization Pipeline

The LLVM backend applies sophisticated optimizations:

1. **IR Generation**: Convert eBPF to LLVM IR
2. **Standard Passes**: Apply LLVM's optimization pipeline
3. **eBPF-Specific Passes**:
   - Helper function inlining
   - Map operation optimization
   - Bounds check elimination
4. **Code Generation**: Generate optimized native code

### Memory Management

- **Stack Size**: 512 bytes (configurable via `EBPF_STACK_SIZE`)
- **Max Instructions**: 65536 (configurable via `EBPF_MAX_INSTS`)
- **Max Helpers**: 8192 (configurable)
- **Thread Safety**: Compilation protected by spinlocks

### Performance Tips

1. **Use JIT Compilation**: Always prefer JIT over interpreter
2. **Enable Helper Inlining**: Significant performance boost
3. **Use AOT for Production**: Eliminate runtime compilation
4. **Batch Operations**: Reduce VM creation/destruction overhead
5. **Profile First**: Identify bottlenecks before optimization

## Integration Guide

### Basic Usage Example

```c
#include <ebpf-vm.h>

// eBPF program that returns packet length
uint8_t code[] = {
    0xb7, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // r0 = 0
    0x95, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // exit
};

int main() {
    struct ebpf_vm *vm = ebpf_create("llvm");
    char *errmsg;
    
    if (ebpf_load(vm, code, sizeof(code), &errmsg) < 0) {
        fprintf(stderr, "Load failed: %s\n", errmsg);
        free(errmsg);
        return 1;
    }
    
    // JIT compile
    ebpf_jit_fn fn = ebpf_compile(vm, &errmsg);
    if (!fn) {
        fprintf(stderr, "Compile failed: %s\n", errmsg);
        free(errmsg);
        return 1;
    }
    
    // Execute
    uint8_t packet[64] = {0};
    int64_t result = fn(packet, sizeof(packet));
    printf("Result: %ld\n", result);
    
    ebpf_destroy(vm);
    return 0;
}
```

### Integrating with bpftime Runtime

```cpp
// In bpftime runtime
auto vm = std::make_unique<ebpf_vm>("llvm");

// Configure LDDW helpers for map access
vm->set_lddw_helpers(
    [](uint32_t fd) { return map_fd_to_addr(fd); },
    [](uint32_t idx) { return map_idx_to_addr(idx); },
    // ... other helpers
);

// Register runtime helpers
vm->register_external_function(1, "bpf_trace_printk", bpf_trace_printk);
vm->register_external_function(2, "bpf_map_lookup_elem", bpf_map_lookup_elem);
```

## Development Guide

### Adding a New VM Backend

1. **Implement the Interface**:
```cpp
class my_vm : public bpftime::vm::compat::bpftime_vm_impl {
    // Implement all pure virtual methods
};
```

2. **Register the Backend**:
```cpp
__attribute__((constructor))
static void register_my_vm() {
    register_vm_factory("myvm", []() {
        return std::make_unique<my_vm>();
    });
}
```

3. **Add Build Configuration**:
```cmake
add_library(bpftime-vm-myvm STATIC
    myvm/my_vm.cpp
)
target_link_libraries(bpftime-vm-myvm
    bpftime::vm::compat
)
```

### Testing

Run VM tests:
```bash
# Run conformance tests
./build/vm/test/test_conformance

# Run specific backend tests
./build/vm/llvm-jit/test/test_llvm_jit

# Run benchmark tests
./build/vm/benchmark/vm_benchmark
```

### Debugging

Enable debug output:
```bash
# Set environment variables
export BPFTIME_LOG_LEVEL=DEBUG
export LLVM_JIT_DUMP_IR=1  # Dump LLVM IR

# Run with debug symbols
cmake -DCMAKE_BUILD_TYPE=Debug ..
```

## Implementation notes (moved from CLAUDE.md)

These sections were moved verbatim from the repository's `CLAUDE.md`, which keeps
the rules they explain.

### Ordinary Array JIT Specialization

Array lookup specialization is automatic for eligible LLVM JIT programs; the
`BPFTIME_ARRAY_JIT_INLINE` enable switch is obsolete and not read. Descriptor
kind is per map (explicit even when a per-CPU allocation has one CPU), and LLVM
selects individual constant-handle lookup sites. Mixed ordinary/per-CPU arrays,
hash maps, updates and unrelated helpers may coexist. Unknown handles and
non-array calls retain the exact original helper. Never bypass custom or
diagnostic helpers. Programs with map-index, BTF-ID, function or other
unsupported LDDW relocations, CUDA, MPK or indirect helper calls remain on the
original path. Interpreter and AOT do not acquire JIT bindings; bound programs
still reject signal use.

Direct map-value LDDWs (libbpf global data: .rodata/.data/.bss/.kconfig) no
longer disqualify a program, but only on the kernel's terms: the target is a
single-element ordinary array and the offset lies inside its value. Each such
map is bound and owned exactly like an inlined lookup target, and the loaded
copy of the program replaces the LDDW with a plain 64-bit constant of the
retained element-0 address plus offset; the stored instructions keep their
relocations. A bound program must never resolve global data through
`map_val(fd)`, eagerly or through lazy compilation. Any other direct value
target (multi-element, per-CPU, hash, out-of-range offset) keeps the whole
program on the original path. Global data alone, without an array lookup to
specialize, does not create a binding.

Generated addresses must be owned, not cached from a reusable FD. Program
bindings share the existing implementation reference count and retain the
exact local shared-memory mapping. Miss fallbacks must resolve the same pinned
map as inlined hits. Handler mutation and reference acquisition use the named
map-binding mutex. No mutex or reference increment belongs in the inlined hit
path. Abrupt process termination can strand shared references until the shared
segment is removed, as with the existing shared-reference machinery; do not
claim crash-recovery or mix incompatible runtime versions in one segment.
The private helper names `bpftime_bound_array_lookup_v1`,
`bpftime_bound_percpu_array_lookup_v1` and `bpftime_bound_array_lookup_v2` are
reserved for this standard-helper contract. Only for these may the JIT canonicalize a
proven out-of-range lookup to FD -1, whose result is ENOENT/null without another
FD-table or binding lookup. Custom helpers keep their original arguments.
Management APIs still require their existing external serialization, and this
feature does not add concurrent-detach/quiescence guarantees to attach backends.
Fork children execute inherited bound programs (forking servers such as
nginx attach in the master and run probes in workers). The atfork prepare
handler takes one shared reference per live binding for the child before the
fork, under a process-local lock that also serializes binding creation and
release. The counter is shared, so the parent must not return them. The child
owns its inherited copies and releases them normally. A failed fork, or a child
that execs or _exits without destructors, strands those references, like
abrupt termination; do not
take the shared map-binding mutex in atfork handlers. Do not claim support for
fork from a signal handler interrupting an active JIT invocation.

Standard update/delete calls in bound programs must resolve the same owned
array identity as lookup, including after FD reuse; other map kinds keep their
original helper. Custom helper pointers are selected BEFORE compilation and
never overridden by this optimization. Dynamic array bindings are retained
for an invocation; this does not extend non-array map lifetime guarantees.

The llvmbpf safety changes are parent-owned patches applied to a generated
translation unit and descriptor header in the build directory, not an
uncommitted submodule edit. All native VM consumers must use the same generated
descriptor header; do not mix objects built with different definitions.
Patch conflicts on upstream updates must fail configuration for explicit review.

Use workloads that consume lookup values and check results when measuring JIT
specialization. An unused lookup result can simplify after inlining; those
timings must not replace or be compared directly with the historical C++ map
operation table. Test close/reuse/reset, mapping replacement, duplicate handles,
last-reference reclamation and concurrent/cross-process lifetimes.

The per-CPU extension is selected per eligible map. Its descriptor stride is value_size times
the implementation CPU count. JIT code must call the known standard helper 8
once per in-range lookup, including within a single invocation; never cache its result,
mark it pure, or assume benchmark affinity is an execution guarantee. A custom
or missing CPU helper disables per-CPU specialization, not ordinary arrays in
the same program. Check the CPU against the bound
allocation's CPU count before forming a usable result. This preserves existing
userspace selection-at-lookup behavior; it does not provide kernel-style
preemption disabling or make per-CPU values safe against thread migration while
the caller subsequently uses a returned pointer. CPU topology/hotplug support
is not added by this experiment.

The LLVM overlay may weakly resolve `bpftime_resolve_array_cpu_query_v1` at
compile time. The runtime supplies callbacks only for its exact standard CPU
helper pointer. The direct query uses the existing public CPU API once per
in-range lookup. On raw return -1, invoke the same cold error handler as helper
8 (log once through the selected sink, return CPU 0), then apply the same CPU
bounds check. Other negative values retain signed extension and fail bounds.
Keep legacy helper 8 and custom/helper-only VM behavior intact; absence of the
optional resolver retains the original helper call. Do not introduce CPU
caching, private TLS offsets, new BPF helper numbers, query purity attributes
or weaker map-lifetime, null/key/CPU bounds, fork, AOT or signal restrictions.
The sched_getcpu wrapper used to inject failures belongs only to unit tests.

### llvmbpf Local Call Overlay

`vm/compat/llvm-vm/local-call-return-block.patch` generates
`compiler_local_call.cpp` in the build tree, replacing upstream
`src/compiler.cpp` the same way as the array JIT overlay. Upstream registered
the return block of a bpf-to-bpf call only for calls after pc 0, so a program
starting with a call (libbpf-tools funclatency's kretprobe) stored a null block
address and crashed the traced process while compiling. Conflicts on upstream
updates must fail configuration.

A call also moved r10 by `STACK_SIZE` (64), a count of 8-byte slots used as
bytes, at the call and at the return (upstream llvmbpf 7abedb57 still does):
the callee's frame began 64 bytes below the caller's r10 and overwrote the
caller's stack below r10-64. Both now move it by one frame, `STACK_SIZE * 8`
(512 bytes), the step the stack allocation (32 frames of `STACK_SIZE` slots)
was sized for; the GPU lowering shares the code. The kernel-compatible mode
(never enabled by bpftime) has its own stack and is unchanged. Of the
programs measured so far none was affected (memleak's and funclatency's
callers use at most 24 bytes; DeepFlow has no bpf-to-bpf calls). Test "A
bpf-to-bpf callee's stack frame does not overlap its caller's" (2 and 8
levels, JIT and AOT; fails with either site back at 64).

On the GPU every thread holds the whole stack array in local memory, and when
a stack address escapes (a pointer to the stack passed to a helper) the 32
frames stay: 16,464 bytes a thread, backed by the driver for every resident
thread. The same patch gives a GPU program without bpf-to-bpf calls one frame
(`stack_frames`; 592 bytes); with a call, or on the CPU, it keeps 32. Test
"A GPU program without bpf-to-bpf calls gets one stack frame"
(bpftime_nv_attach_tests, `[ptxpass_core]`; compares the PTX local depots).

### Failed JIT Compiles

The LLVM VM has no interpreter, and its `exec` retried the compile on every
invocation after a failed one (about 1 ms each, logged each time: 1,122
calls/s for funclatency with the unsupported helper 37). `bpftime_prog_load`
now marks such a program `jit_failed`, logs once that it is disabled, and
`bpftime_prog_exec` returns `-ENOEXEC` without running; the Frida callback
does not log it again. Since upstream #705 a program calling a helper nobody
registered never gets here: it is refused at load. VMs with an interpreter (ubpf) still fall back to it.
A disabled program is not a stub for the missing helper: the tool loads but
records nothing.


libbpf turns instructions of a branch it knows is dead into calls of helper
2001000000 + map index (the load of a map it did not create) or 2002000000 +
extern index (a kfunc it did not find), and an instruction whose CO-RE
relocation failed (a field this kernel lacks, read behind
`bpf_core_field_exists`) into a call of 195896080 (0xbad2310, "bad relo", both
halves of an ldimm64); the kernel's verifier removes the dead code. bpftime has no verifier: such a program did not compile and was disabled
(opensnoop, whose libbpf-tools compat buffer creates only its ringbuf or only
its perf map). `bpftime_prog_load` points those calls at a private slot
(`BPFTIME_LIBBPF_POISON_SLOT`, 8188) whose helper reports that it ran and
returns -EINVAL. The CO-RE form was missed until 11-05: memleak's tracepoint
programs were disabled for it (`Ext func not found: _bpf_helper_ext_195896080`).
Tests "Calls libbpf poisoned in dead code do not disable the program", "Calls
libbpf poisoned for a failed CO-RE relocation do not disable the program"
(disabled, -ENOEXEC, without the rewrite).

libbpf-tools keep their options in `.rodata`, a `BPF_F_RDONLY_PROG` array that
libbpf freezes before loading the programs, and the code of an option that is
off may call helpers bpftime does not have (opensnoop's `full_path`:
`bpf_get_current_task_btf`, `bpf_probe_read_kernel_str`; syscount's `-P`:
`bpf_get_current_task`). The kernel's verifier treats a frozen read-only map's
value as constant and drops that code; bpftime disabled the whole program.
`BPF_MAP_FREEZE` is now recorded (`bpf_map_handler::freeze`: later syscall
updates, deletes, pushes, pops and lookup-and-deletes are EPERM, as is a
writable mmap of a frozen array through the syscall server (a read-only one
still points into the shared value, which stays writable memory), and a second
freeze EBUSY; it was a no-op; push, pop, lookup-and-delete and mmap were left
out until 11-05, test "A frozen map refuses every syscall write"), and when
a program calls a helper nobody registered, `bpftime_prog_load` runs
`reachable_instructions` (`bpftime_prog_reachability.cpp`): a forward
analysis that tracks scalars and pointers into frozen read-only array values
and follows a branch decided by them one way only. Calls of missing helpers it
finds unreachable go to a private slot (`BPFTIME_DEAD_CALL_SLOT`, 8187) whose
helper reports that it ran; a reachable one is refused at load (`-EINVAL`,
upstream #705, as the kernel's verifier; the audit runs on the rewritten
instructions, and the private slots count as registered). A kfunc
call (`BPF_PSEUDO_KFUNC_CALL`, src_reg 2, imm a BTF id) is never registered and
counts as missing (before 11-05 one in dead code kept the program disabled). It is
conservative: unmodeled instructions leave their registers unknown, joins turn
differing registers unknown, calls clobber r0-r5, bpf-to-bpf callees and
callbacks (ldimm64 `BPF_PSEUDO_FUNC`, target `pc + imm + 1`) are entries; the
stack is not tracked, so a constant spilled and reloaded is unknown. Tests:
"Branches on read-only constants are followed one way", "Reachability keeps
subprograms, callbacks and joined paths", "A missing helper behind a
read-only constant does not disable the program" (no constants, calls keeping
r1-r5, or joins keeping a value each fail one). Sound for programs the kernel
accepts: nothing stops a program from writing a `BPF_F_RDONLY_PROG` map in
bpftime (no verifier), and then the constant would be stale. Not applied to
AOT-loaded programs (they skip `bpftime_prog_load`'s rewrites), nor to maps
restored by `bpftimetool import` (not frozen again). `bpftime aot` compiles
after the rewrites, so its objects call the two private slots:
`load_aot_object` registers them too (it did not, and such an object failed to
load). Test "An AOT object of a program with poisoned calls loads" (the
branch is on the input: LLVM drops a call behind a constant one).
