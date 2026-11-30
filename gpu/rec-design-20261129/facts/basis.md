# Basis: documented guarantees and measured primitive costs for a ring protocol

Reader report for the design of bounded record rings (`../BRIEF.md`), 2026-11-29. Nothing was built or
run on the GPU; this is a reading of saved documents and of earlier results.

Paths: `R` = `/home/jetson/src/results/gpu`, `W` = `/home/jetson/src/bpftime-gpu-work`,
`T` = `W/step0b/c5-guarantees/docs/text` (the local document copies), prototype =
`/home/jetson/src/bpftime-proto-70f7` (tip 004216068).

Classes, as step0b C5 defined them (`R/step0b-checks-20261116/c5-guarantees/README.md:50-64`):
**D** documented, **P** partly documented (the missing part is named), **NF** not found in the fetched
pages. "Measured agreement never upgrades a class" (same file, line 64).

Tags: [inferred] = my derivation from quoted text; [computed] = arithmetic on cited figures;
[reading] = a step that the text supports but does not state in so many words.

## 0. Where the documents are, and how the quotes here were checked

- **Local copies:** `T/*.txt`, one paragraph per line, made from `W/step0b/c5-guarantees/docs/raw/*.html`
  (62 pages fetched 2026-11-15 with curl; URLs in `docs/SOURCES.tsv`, sha256 and versions in
  `docs/MANIFEST.tsv`). The results repository keeps only the two lists
  (`R/step0b-checks-20261116/c5-guarantees/docs/`), not the pages.
  - `T/ptx-isa.txt`: PTX ISA 9.5, 52,889 lines; `T/cpg-*.txt`: CUDA Programming Guide v13.5 (48 pages);
    `T/cpg-legacy-12.9.txt`: the archived v12.9 guide (text that v13.5 dropped; weaker evidence);
    `T/drv-*.txt`: CUDA Driver API v13.5; `T/cuda-for-tegra.txt`; `T/cxx-draft-*.txt` (C++ working draft).
  - URLs of the pages quoted below (from `docs/SOURCES.tsv`):

    | page | URL |
    |---|---|
    | `ptx-isa` | https://docs.nvidia.com/cuda/parallel-thread-execution/index.html |
    | `cpg-asynchronous-execution` | https://docs.nvidia.com/cuda/cuda-programming-guide/02-basics/asynchronous-execution.html |
    | `cpg-understanding-memory` | https://docs.nvidia.com/cuda/cuda-programming-guide/02-basics/understanding-memory.html |
    | `cpg-advanced-host-programming` | https://docs.nvidia.com/cuda/cuda-programming-guide/03-advanced/advanced-host-programming.html |
    | `cpg-cuda-graphs` | https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/cuda-graphs.html |
    | `cpg-memory-sync-domains` | https://docs.nvidia.com/cuda/cuda-programming-guide/04-special-topics/memory-sync-domains.html |
    | `cpg-cpp-language-extensions` | https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/cpp-language-extensions.html |
    | `cpg-device-callable-apis` | https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/device-callable-apis.html |
    | `cpg-cuda-cpp-memory-model` | https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/cuda-cpp-memory-model.html |
    | `cpg-cuda-cpp-execution-model` | https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/cuda-cpp-execution-model.html |
    | `cpg-legacy-12.9` | https://docs.nvidia.com/cuda/archive/12.9.0/cuda-c-programming-guide/index.html |
    | `cuda-for-tegra` | https://docs.nvidia.com/cuda/cuda-for-tegra-appnote/index.html |
    | `drv-mem` | https://docs.nvidia.com/cuda/cuda-driver-api/cuda_driver_api/group__CUDA__MEM.html |
    | `drv-stream` | https://docs.nvidia.com/cuda/cuda-driver-api/cuda_driver_api/group__CUDA__STREAM.html |
    | `drv-api-sync` | https://docs.nvidia.com/cuda/cuda-driver-api/api-sync-behavior.html |
    | `cxx-draft-atomics-lockfree` | https://eel.is/c++draft/atomics.lockfree |
    | `cxx-draft-atomics-order` | https://eel.is/c++draft/atomics.order |

  - `docs/v13.2.2/text/`: the CUDA 13.2.2 versions of 21 pages (PTX ISA 9.2). The board runs 13.2.2.
- **Other saved excerpts:** `R/hash-round2-20261127/review/ptx-isa-9.5-ch8-memory-model.txt` (chapter 8
  whole, re-wrapped to 100 columns, so not line-identical to `T`);
  `R/step0b-checks-20261116/c4-batch-fence/docs/ptx-isa-9.5-excerpts.txt` and
  `cuda-programming-guide-excerpts.txt`.
- **Quote form here:** `[<page> L<line>] "<text>"`: `<page>.txt` in `T`, the line that holds the text.
  Every such quote in this file was checked mechanically against that line (whitespace normalized,
  nothing else), and against the 13.2.2 copy of the page where one exists. Results of that check:
  every quote is on the cited line; every quote of a page with a 13.2.2 copy is also in that copy,
  except one wording difference (G6: 13.2.2 writes "cudaHostMalloc" where 13.5 writes "cudaMallocHost").
  `cpg-legacy-12.9` and the C++ draft pages have no 13.2.2 copy.
- **Earlier verified quote sets** this report builds on: C5 (`R/step0b-checks-20261116/c5-guarantees/README.md`,
  ten claims, machine-checked, also against 13.2.2), C4 (`R/step0b-checks-20261116/c4-batch-fence/README.md:71-285`,
  75 pieces), the hash design's Basis (`R/hash-design-20261126/DESIGN.md:81-93`), C6
  (`R/hash-round2-20261127/c6/C6-report.md:30-44`).

## 1. Quote bank (the model's terms a ring uses)

### PTX ISA 9.5, chapter 8 (memory consistency model) and instruction descriptions

Applicability and what a read may return:
- P1 [ptx-isa L7117] "The constraints specified under this model apply to PTX programs with any PTX ISA version number, running on sm_70 or later architectures." (§8.1)
- P2 [ptx-isa L7113] "In the absence of any constraint, each read operation returns the value committed by some write operation to the same memory location, including the initial write to that memory location." (§8)
- P3 [ptx-isa L7159] "Each byte in memory is initialized by a hypothetical write W0 executed before starting any thread in the program." (§8.2.6)
- P4 [ptx-isa L7123] "When communicating with the host CPU, certain strong operations with system scope may not be performed atomically on some systems." (§8.1.1)
- P5 [ptx-isa L7151] "The memory consistency model relates operations executed on memory locations with scalar data types, which have a maximum size and alignment of 64 bits." (§8.2.4)

Operation types (§8.4, Table 20):
- P6 [ptx-isa L7187] "All variants of ld instruction and atom instruction (but not red instruction)." (read operation)
- P7 [ptx-isa L7193] "All variants of st instruction, and atomic operations if they result in a write." (write operation)
- P8 [ptx-isa L7211] "A memory operation with .acquire or .acq_rel qualifier." (acquire operation)
- P9 [ptx-isa L7217] "A memory operation with .release or .acq_rel qualifier." (release operation)
- P10 [ptx-isa L7229] "A membar, fence.sc or fence.acq_rel instruction." (memory fence operation)
- P11 [ptx-isa L7241] "A memory fence operation, or a memory operation with a .relaxed, .acquire, .release, .acq_rel, .volatile, or .mmio qualifier." (strong operation)
- P12 [ptx-isa L7247] "An ld or st instruction with a .weak qualifier." (weak operation)

Scopes (§8.5, Table 21):
- P91 [ptx-isa L7269] "The semantics of volatile operations are equivalent to a relaxed memory operation with system-scope" (§8.4.2)
- P13 [ptx-isa L7285] "Each strong operation must specify a scope, which is the set of threads that may interact directly with that operation and establish any of the relations described in the memory consistency model."
- P14 [ptx-isa L7311] "The set of all threads in the current program executing on the same compute device as the current thread. This also includes other kernel grids invoked by the host program on the same compute device." (`.gpu`)
- P15 [ptx-isa L7317] "The set of all threads in the current program, including all kernel grids invoked by the host program on all compute devices, and all threads constituting the host program itself." (`.sys`)
- P16 [ptx-isa L7319] "Note that the warp is not a scope; the CTA is the smallest collection of threads that qualifies as a scope in the memory consistency model."

Addresses, aliases, proxies (§8.2.2, §8.3, §8.6):
- P17 [ptx-isa L7141] "Two distinct virtual addresses are said to be aliases if they map to the same memory location."
- P18 [ptx-isa L7325] "Although virtual aliases use the generic method of memory access, since using distinct virtual addresses behaves as if using different proxies, they require a proxy fence to establish memory ordering."
- P19 [ptx-isa L7163] "The relations defined in the memory consistency model are independent of state spaces."

Morally strong, data race, mixed sizes (§8.7):
- P20 [ptx-isa L7365] "Two operations are said to be morally strong relative to each other if they satisfy all of the following conditions:"
- P21 [ptx-isa L7367] "The operations are related in program order (i.e, they are both executed by the same thread), or each operation is strong and specifies a scope that includes the thread executing the other operation."
- P22 [ptx-isa L7369] "Both operations are performed via the same proxy."
- P23 [ptx-isa L7371] "If both are memory operations, then they overlap completely."
- P24 [ptx-isa L7377] "Two overlapping memory operations are said to conflict when at least one of them is a write."
- P25 [ptx-isa L7379] "Two conflicting memory operations are said to be in a data-race if they are not related in causality order and they are not morally strong."
- P26 [ptx-isa L7385] "The axioms in the memory consistency model do not apply if a PTX program contains one or more mixed-size data-races."
- P27 [ptx-isa L7389] "In any program with or without mixed-size data-races, the following property holds for every pair of overlapping atomic operations A1 and A2 such that each specifies a scope that includes the other: Either the read-modify-write operation specified by A1 is performed completely before A2 is initiated, or vice versa."

Release and acquire patterns (§8.8):
- P28 [ptx-isa L7395] "A release pattern on a location M consists of one of the following:"
- P29 [ptx-isa L7397] "A release operation on M"
- P30 [ptx-isa L7399] "E.g.: st.release [M]; or atom.release [M]; or mbarrier.arrive.release [M];"
- P31 [ptx-isa L7405] "Or a release or acquire-release memory fence followed by a strong write on M in program order"
- P32 [ptx-isa L7407] "E.g.: fence.release; st.relaxed [M]; or fence.release; atom.relaxed [M];"
- P33 [ptx-isa L7417] "Any memory synchronization established by a release pattern only affects operations occurring in program order before the first instruction in that pattern."
- P34 [ptx-isa L7419] "An acquire pattern on a location M consists of one of the following:"
- P35 [ptx-isa L7421] "An acquire operation on M"
- P36 [ptx-isa L7423] "E.g.: ld.acquire [M]; or atom.acquire [M]; or mbarrier.test_wait.acquire [M];"
- P37 [ptx-isa L7429] "Or a strong read on M followed by an acquire memory fence in program order"
- P38 [ptx-isa L7431] "E.g.: ld.relaxed [M]; fence.acquire; or atom.relaxed [M]; fence.acquire;"
- P39 [ptx-isa L7441] "Any memory synchronization established by an acquire pattern only affects operations occurring in program order after the last instruction in that pattern."
- P40 [ptx-isa L7443] "Note that while atomic reductions conceptually perform a strong read as part of its read-modify-write sequence, this strong read does not form an acquire pattern."
- P41 [ptx-isa L7447] "For both release and acquire patterns, this effect is further extended to operations in other threads through the transitive nature of causality order."

Orders (§8.9):
- P42 [ptx-isa L7455] "It is a transitive relation that forms a total order over the operations performed by the thread, but does not relate operations from different threads." (program order)
- P43 [ptx-isa L7465] "Observation order relates a write W to a read R through an optional sequence of atomic read-modify-write operations."
- P44 [ptx-isa L7469] "R and W are morally strong and R reads the value written by W, or"
- P45 [ptx-isa L7471] "For some atomic operation Z, W precedes Z and Z precedes R in observation order."
- P46 [ptx-isa L7487] "A release pattern X synchronizes with an acquire pattern Y, if a write operation in X precedes a read operation in Y in observation order, and the first operation in X and the last operation in Y are morally strong."
- P47 [ptx-isa L7493] "Completion of a task enqueued in a CUDA stream synchronizes with the start of the following task in the same stream, if any."
- P48 [ptx-isa L7497] "Start of a CUDA kernel synchronizes with start of all threads in the kernel. End of all threads in a kernel synchronize with end of the kernel."
- P49 [ptx-isa L7501] "Start of a CUDA API call to enqueue a task synchronizes with start of the task."
- P50 [ptx-isa L7503] "Completion of the last task queued to a stream, if any, synchronizes with return from cudaStreamSynchronize."
- P51 [ptx-isa L7503] "Synchronizing a CUDA device or context behaves as if synchronizing all streams in the context, including ones that have been destroyed."
- P52 [ptx-isa L7505] "Returning cudaSuccess from an API to query a CUDA handle, such as a stream or event, behaves the same as return from the matching synchronization API."
- P53 [ptx-isa L7507] "In addition to establishing a synchronizes relation, the CUDA API synchronization mechanisms above also participate in proxy-preserved base causality order"
- P54 [ptx-isa L7519] "X precedes Y in program order, or"
- P55 [ptx-isa L7521] "X synchronizes with Y, or"
- P56 [ptx-isa L7529] "X precedes Z in base causality order and Z precedes Y in base causality order."
- P57 [ptx-isa L7535] "X and Y are performed to the same address, using the generic proxy, or"
- P58 [ptx-isa L7539] "X and Y are aliases and there is an alias proxy fence along the base causality path from X to Y."
- P59 [ptx-isa L7547] "X precedes Y in proxy-preserved base causality order, or"
- P60 [ptx-isa L7549] "For some operation Z, X precedes Z in observation order, and Z precedes Y in proxy-preserved base causality order."
- P61 [ptx-isa L7555] "Two overlapping write operations are related in coherence order if they are morally strong or if they are related in causality order."
- P62 [ptx-isa L7555] "Two overlapping writes are unrelated in coherence order if they are in a data-race, which gives rise to the partial nature of coherence order."

Axioms (§8.10) and the special case (§8.11.1):
- P63 [ptx-isa L7585] "Conflicting morally strong operations are performed with single-copy atomicity."
- P64 [ptx-isa L7593] "When an atomic operation A and a write W overlap and are morally strong, then the following two communications cannot both exist in the same execution, for the set of bytes accessed by both A and W:"
- P65 [ptx-isa L7595] "A reads any byte from a write W’ that precedes W in coherence order."
- P66 [ptx-isa L7597] "A follows W in coherence order."
- P67 [ptx-isa L7623] "Atomicity is guaranteed when the operations are morally strong."
- P68 [ptx-isa L7719] "Within any set of overlapping memory operations that are pairwise morally strong, communication order cannot contradict program order"
- P69 [ptx-isa L7752] "If a read R precedes an overlapping write W in causality order, then R cannot read from W."
- P70 [ptx-isa L7754] "If a write W precedes an overlapping read R in causality order, then for any byte accessed by both R and W, R cannot read from any write W’ that precedes W in coherence order."
- P71 [ptx-isa L7789] "This establishes the causality order W1 -> F1 -> W2 -> R1 -> F2 -> R2." (the message-passing litmus test; its F1 and F2 are `fence.sys`, R1 is [ptx-isa L7777] "R1: ld.global.relaxed.sys.u32 %r0, [flag];")
- P72 [ptx-isa L7845] "If each fence.sc in this example were replaced by a fence.acq_rel instruction, then this outcome is not guaranteed." (the store-buffering litmus test)
- P73 [ptx-isa L7851] "Atomic reduction operations like red do not form acquire patterns with acquire fences."
- P74 [ptx-isa L7881] "Using the atom instruction instead of red forbids this outcome."

Instructions:
- P75 [ptx-isa L26571] "Atomically loads the original value at location a into destination register d, performs a reduction operation with operand b and the value in location a, and stores the result of the specified operation at location a, overwriting the original value." (`atom`, §9.7.15.5)
- P76 [ptx-isa L26577] "The optional .sem qualifier specifies a memory synchronizing effect as described in the Memory Consistency Model. If the .sem qualifier is absent, .relaxed is assumed by default." (`atom`; the same sentence for `red` at L27033)
- P77 [ptx-isa L26579] "The optional .scope qualifier specifies the set of threads that can directly observe the memory synchronizing effect of this operation, as described in the Memory Consistency Model. If the .scope qualifier is absent, .gpu scope is assumed by default." (`atom`; `red` at L27035)
- P78 [ptx-isa L26818] "Two atomic operations (atom or red) are performed atomically with respect to each other only if each operation specifies a scope that includes the other. When this condition is not met, each operation observes the other operation being performed as if it were split into a read followed by a dependent write." (`atom`; `red` at L27250)
- P79 [ptx-isa L26864] "exch(r, s) =  s;" (`atom` semantics; the block above it reads `atomic { d = *a; *a = ... operation(*a, b); }`, from L26856)
- P80 [ptx-isa L26927] ".sem qualifier requires sm_70 or higher." (`atom`; `red` at L27342)
- P81 [ptx-isa L18610] "The .weak qualifier indicates a memory instruction with no synchronization. The effects of this instruction become visible to other threads only when synchronization is established by other means." (`ld`, §9.7.10.8; the same sentence for `st` at L19049)
- P82 [ptx-isa L18618] "The .weak, .volatile, .relaxed and .acquire qualifiers are mutually exclusive. When none of these is specified, the .weak qualifier is assumed by default." (`ld`)
- P83 [ptx-isa L19055] "The .weak, .volatile, .relaxed and .release qualifiers are mutually exclusive. When none of these is specified, the .weak qualifier is assumed by default." (`st`, §9.7.10.11)
- P84 [ptx-isa L26369] "fence.acq_rel is a light-weight fence that is sufficient for memory synchronization in most programs. Instances of fence.acq_rel synchronize when combined with additional memory operations as described in acquire and release patterns in the Memory Consistency Model. If the optional .sem qualifier is absent, .acq_rel is assumed by default." (§9.7.15.4)
- P85 [ptx-isa L26455] ".acquire and .release qualifiers for fence instruction require sm_90 or higher."
- P86 [ptx-isa L26383] "On sm_70 and higher membar is a synonym for fence.sc^{1}, and the membar levels cta, gl and sys are synonymous with the fence scopes cta, gpu and sys respectively."

Hardware ids:
- P87 [ptx-isa L46148] "The warp identifier provides a unique warp number within a CTA but not across CTAs within a grid." (§10.4)
- P88 [ptx-isa L46150] "Note that %warpid returns the location of a thread at the moment when read, but its value may change during execution, e.g., due to rescheduling of threads following preemption." (§10.4)
- P89 [ptx-isa L46310] "Note that %smid returns the location of a thread at the moment when read, but its value may change during execution, e.g. due to rescheduling of threads following preemption." (§10.8)
- P90 [ptx-isa L46947] "Special registers intended for use by NVIDIA tools. The behavior is target-specific and may change or be removed in future GPUs." (`%globaltimer`, §10.28)

### CUDA Programming Guide v13.5

- G1 [cpg-asynchronous-execution L178] "While the programming interfaces are asynchronous, the actual ability to carry out various operations concurrently will depend on the version of CUDA and the compute capability of the hardware being used" (§2.5.1)
- G2 [cpg-asynchronous-execution L556] "Most importantly CUDA streams are what are known as in-order streams. This means that the order of execution of the operations in a stream is the same as the order in which those operations were enqueued." (§2.5.5)
- G3 [cpg-advanced-host-programming L301] "Higher-priority tasks do not preempt already running lower-priority tasks." (§3.1.3.1)
- G4 [cpg-cuda-cpp-memory-model L177] "Each GPU thread is related to each other GPU thread in the same CUDA device and within the same memory synchronization domain by the device thread scope: cuda::thread_scope_device." (§5.8.1.1)
- G5 [cpg-cuda-cpp-memory-model L173] "Each program thread is related to each other program thread by one or more thread scope relations:" (§5.8.1.1)
- G6 [cpg-understanding-memory L452] "Host memory allocated with cudaMallocHost or cudaHostAlloc is automatically mapped. The pointers returned by these APIs can be directly used in kernel code to access the memory on the host." (§2.6.3.1.1)
- G7 [cpg-understanding-memory L500] "Unlike memory created with CUDA APIs, however, the memory cannot be accessed from the kernel using the host pointer. A pointer in the device’s memory region must be obtained using cudaHostGetDevicePointer(), and that pointer must be used for accesses in kernel code." (§2.6.3.1.2)
- G8 [cpg-memory-sync-domains L197] "When using domains, code must abide by the rule that ordering or synchronization between distinct domains on the same GPU requires system-scope fencing. Within a domain, device-scope fencing remains sufficient." (§4.16.2)
- G9 [cpg-memory-sync-domains L205] "To facilitate portable code, domains functionality can be used on all devices and CUDA will report a count of 1 on devices prior to compute capability 9.0." (§4.16.3)
- G10 [cpg-cuda-cpp-execution-model L150] "CUDA C++ aims to provide parallel forward progress [intro.progress.9] for all device threads of execution, facilitating the parallelization of pre-existing C++ applications with CUDA C++." (§5.9)
- G11 [cpg-cuda-cpp-execution-model L175] "Otherwise, all device threads in its thread-block cluster shall eventually make progress." (§5.9.2)
- G12 [cpg-cuda-cpp-execution-model L177] "[Note: Threads in other thread-block clusters are not guaranteed to eventually make progress. - end note.]" (§5.9.2)
- G13 [cpg-cpp-language-extensions L1725] "Reading from or writing to the same memory location without memory fences or synchronization results in undefined behavior." (§5.4.4.3)
- G14 [cpg-device-callable-apis L1256] "As such, it is unsafe to rely upon %smid or %warpid remaining unchanged across the lifetime of a thread or thread block." (§5.7.4.3)
- G15 [cpg-cuda-graphs L309] "It is also invalid to query the execution status of or synchronize a broader handle which encompasses an active stream capture, such as a device or context handle when any associated stream is in capture mode." (§4.2.2.1.2.2)
- G16 [cpg-cuda-cpp-memory-model L223] "The execution of a program contains a data race if it contains two potentially concurrent conflicting actions, at least one of which is not atomic at a scope that includes the thread that performed the other operation, and neither happens before the other" (§5.8.4)
- G17 [cpg-legacy-12.9 L3204] "A kernel from one CUDA context cannot execute concurrently with a kernel from another CUDA context. The GPU may time slice to provide forward progress to each context." (§4.2.8.2; **v12.9 only**, not in v13.5)
- G18 [cuda-for-tegra L657] "For all other Tegra platforms, EGLStream, NvSci, or the cuMemExportToShareableHandle() / cuMemImportFromShareableHandle() APIs can be used to communicate between CUDA contexts in two processes." (§4.7)

### CUDA Driver API v13.5 and the C++ working draft

- D1 [drv-stream L979] "Returns CUDA_SUCCESS if all operations in the stream specified by hStream have completed, or CUDA_ERROR_NOT_READY if not." (`cuStreamQuery`)
- D2 [drv-stream L1033] "Waits until the device has completed all operations in the stream specified by hStream." (`cuStreamSynchronize`)
- D3 [drv-stream L1144] "CU_STREAM_CAPTURE_MODE_RELAXED: The local thread is not prohibited from potentially unsafe API calls." (`cuThreadExchangeStreamCaptureMode`)
- D4 [drv-mem L1275] "Allocates bytesize bytes of host memory that is page-locked and accessible to the device." (`cuMemAllocHost`)
- D5 [drv-mem L1281] "The device pointer that may be used to access this host memory from those contexts is always equal to the returned host pointer *pp." (`cuMemAllocHost`, for devices with unified addressing)
- D6 [drv-mem L1615] "If any device visible to the application has a zero value for the device attribute, the device pointer returned by cuMemHostGetDevicePointer() will not match the original host pointer p, but it will be suitable for use on all devices provided Unified Virtual Addressing is enabled." (`cuMemHostGetDevicePointer`; the attribute is `CU_DEVICE_ATTRIBUTE_CAN_USE_HOST_POINTER_FOR_REGISTERED_MEM`)
- D7 [drv-mem L2817] "Copies from device to host memory. dstHost and srcDevice specify the base pointers of the destination and source, respectively. ByteCount specifies the number of bytes to copy." (`cuMemcpyDtoHAsync`: all it says about what the copy reads)
- D8 [drv-api-sync L67] "Details of concurrent kernel execution and data transfers can be found in the CUDA Programmers Guide."
- X1 [cxx-draft-atomics-lockfree L55] "This restriction enables communication by memory that is mapped into a process more than once and by memory that is shared between two processes." (a note to recommended practice, [atomics.lockfree] p5)
- X2 [cxx-draft-atomics-order L41] "An atomic operation A that performs a release operation on an atomic object M synchronizes with an atomic operation B that performs an acquire operation on M and takes its value from any side effect in the release sequence headed by A."

## 2. Conditions that every GPU-side step shares

For any two accesses of a ring's control word (cursor, commit word, switch word, counter) to be
**morally strong** (P20-P23), all of these must hold:

1. **Both are strong operations** (P11): `atom`/`red` (always `.relaxed` at least, P76), `ld`/`st`
   with `.relaxed`, `.acquire` or `.release` written out. A plain `ld`/`st` is weak (P82, P83), so one
   plain load or store of a control word anywhere breaks the condition for that pair.
2. **Each scope includes the other thread** (P21). `.gpu` covers all kernels of the program on this
   device (P14); it does not cover a host thread (P15 is `.sys`).
3. **Same proxy, same virtual address** (P22, P18). All GPU code must reach the word through one device
   pointer. Device memory from `cuMemAlloc` has one address in a context [inferred: `cuMemAlloc`
   returns one `CUdeviceptr`, and no second mapping is made]; registered host memory has a
   device pointer that differs from the host pointer on this board
   (`CAN_USE_HOST_POINTER_FOR_REGISTERED_MEM` = 0, `R/feasibility-20261109/gpu-env/attrs.out.txt:46`).
   State-space qualifiers do not matter to the relations (P19); 1531's adds and its snapshot's loads
   use the same `cvta.to.global` address in the same `.global` form anyway
   (prototype `runtime/src/bpf_map/gpu/nv_gpu_model_maps.cpp:141-147`).
4. **Complete overlap** (P23): the same width at the same address, at most 64 bits (P5).
5. **sm_70 or later** (P1; `.sem` needs sm_70, P80). The trampoline is written for sm_61 and patched
   modules are retargeted to the device's architecture before compiling
   (`R/hash-design-20261126/DESIGN.md:92`); every form below compiled for sm_87
   (`R/hash-round1-20261126/c3/forms.ptx:13-23`, `forms.sass`).
6. **One memory synchronization domain** for device scope (G4, G8). Documented to be 1 below compute
   capability 9.0 (G9); the Orin is 8.7 (`attrs.out.txt:4`). C5 lists the count as a start-up check
   (`c5-guarantees/README.md:570`). The count itself was not read on the board: not in `attrs.out.txt`.

## 3. The seven steps

### Step 1. Reserving a position with `atom.add` whose result is used

**Documented (D), one kernel and two kernels alike.**
- The instruction returns the old value and stores old + b as one atomic step (P75; default `.relaxed`
  and `.gpu`, P76, P77).
- Two such operations are atomic with respect to each other when each scope includes the other
  (P78), which is the formal RMW axiom for morally strong operations (P64-P67) and holds even with
  mixed sizes (P27).
- **Two kernels on two streams of one context are inside `.gpu` scope:** P14's second sentence, "This
  also includes other kernel grids invoked by the host program on the same compute device." No stream
  or launch ordering is involved; the guarantee is between the instructions.
- [inferred] All reservations on one word are pairwise morally strong writes, so coherence order
  relates every pair (P61); by P64-P66 each `atom` reads the write just before its own, so the returned
  values are the running sums and the reserved intervals [old, old + n) are disjoint. The word's final
  value is the sum of all increments (Litmus Test 1 before P67 ends in "FINAL STATE: x == 2",
  `T/ptx-isa.txt` L7599-7623). So a cursor that only fetch-adds counts every attempt exactly, including
  attempts past the ring's capacity.

**Conditions:** section 2, all six. In particular: no weak access and no CPU access to the cursor while
kernels run (a CPU thread is outside `.gpu`; C5 claim 7, `c5-guarantees/README.md:371-375`); the word
is 64 bits wide in every access.

**Not available / not documented:**
- `red` returns nothing, so it cannot reserve (P75 is `atom`'s text; C4 README:29).
- A reservation says nothing about the payload: `atom.relaxed` is not a release (P9), so a reader that
  reads the cursor has acquired no slot contents (step 4).
- Which lanes get which positions. ptxas turns an `atom.add` on a warp-uniform address into one
  `ATOMG` by an elected lane plus `SHFL.IDX`/`POPC` to hand out the values
  (`R/hash-round1-20261126/c3/forms.sass:71-111` for `forms.ptx:18`;
  `R/step0-checks-20261115/e2-cost/README.md:146`). That is the compiler's choice; contiguous positions
  within a warp follow from that emitted code [inferred from the SASS, not checked at run time] and are
  not promised. [inferred: the PTX semantics per thread are unchanged.]
- The hardware position as the shard key is a hint only (P87-P89, G14; C5 claims 1, 2). Two threads
  may hit one shard, and one thread may hit different shards at different times; the `atom` keeps the
  reservation correct either way.

**Measured, same direction:** 122,880 fetch-add claims from eBPF (`atom.add.u64`, no scope written =
`ATOM.E.ADD.64.STRONG.GPU`): counter = calls, 0 gaps, 0 duplicates; the plain `+=` control lost
122,790 (`R/step0-checks-20261115/README.md:98-99`). The tool-written CAS loop is broken in the JIT
(same lines), so a reservation by CAS must live in a helper.

### Step 2. Storing the payload words with ordinary (weak) stores

**Documented:** a weak store has no synchronizing effect of its own; it becomes visible to another
thread only through synchronization "established by other means" (P81). That is exactly what step 3
supplies. Without it the model promises nothing about which write a read returns (P2), and the guide
calls an unsynchronized conflicting access undefined behaviour (G13).

**Conditions (each [inferred] from the quoted definitions):**
- **One writer per slot per lap.** Exclusivity comes from step 1, not from hardware ids.
- **The reader's payload loads must be causally after the writer's stores** (step 3 and 4), or they
  are a data race (P25).
- **The same virtual address on both sides** (P57): writer and reader kernel both use the device
  pointer. A CPU read of the same pages through a host mapping is an alias (P17, P18, P58).
- **Reuse of a slot on a later lap.** The new store W2 and the old store W1 of a slot are both weak
  and by different threads. They are related in coherence order only if related in causality order
  (P61), otherwise they are a data race and unordered (P62). Axiom P70 then cannot exclude W1 for a
  reader that acquired W2. So reuse needs a causality chain W1 -> (old writer's release) -> (reader's
  acquire) -> (reader's release that frees the slot) -> (new writer's acquire of that release) -> W2.
  A new writer whose only shared operation is a relaxed `atom.add` on the cursor has no acquire in it.
  A design that never reuses a slot between two documented API edges (buffers that are switched and
  reset) needs the edge from the reset to the next writers instead (step 5).
- **Sizes.** The axioms are void for a program with a mixed-size data race (P26). With the causality
  chain there is no race and mixed widths are harmless; without it, byte stores against 64-bit loads
  are a mixed-size race. Today's helper copies byte by byte (`default_trampoline.cu:188-192`), and the
  JIT splits plain u64 accesses into two 32-bit ones (`R/hash-round1-20261126/README.md:22`). The
  examples' records are 56 B (7 x u64) and the measured cells used 16 B
  (`R/rec-current-20261128/survey/reader_a190ad.md:19-21`; `R/rec-current-20261128/README.md:112`):
  multiples of 8 B, so 64-bit payload words on both sides are possible.
- Vector stores count as scalar stores in unspecified order (§8.2.4, P5's paragraph): no extra rule.

**Not documented:** when a weak store reaches memory relative to wall-clock time. No clause bounds
visibility within a launch (`R/hash-round2-20261127/README.md:117`, review finding 3).

### Step 3. Committing: a release of a per-slot word that a later acquire pairs with

**Documented (D) in these forms, none of which needs a reading on sm_87:**
- `st.release.gpu [M]`: a release operation on M, the first release pattern (P29, P30).
- `atom.release.gpu [M]` or `atom.acq_rel.gpu [M]`: also release operations (P9, P30).
- `fence.acq_rel.gpu; st.relaxed.gpu [M]` (a store after a fence): the third release pattern names an
  "acquire-release memory fence" (P31), and `fence.acq_rel` is one by name (P10, P84).

**What the release covers:** only what the same thread did before the pattern's first instruction
(P33): its own payload stores. It reaches other threads' stores only through causality (P41), and the
warp is not a scope (P16). So with lanes arriving in any grouping, **each lane commits its own
record**; a leader's release for the other lanes' stores needs a warp barrier with a valid mask, which
exit probes cannot assume (C5 claims 4 and 9, `c5-guarantees/README.md:199-268`, 409-460).

**Forms that need a reading (P):**
- `membar.gl; st.relaxed` (= `fence.sc.gpu`, P86): §8.8 names "a release or acquire-release memory
  fence"; no sentence calls `fence.sc` one (C4 README:171-179; C5 README:246). libcu++ implements
  `seq_cst` fences with `fence.sc`, which is implementation evidence only (C4 README:179).
- `fence.release` does not exist on sm_87 (P85).

**Today's 1527 commit, in these terms** (the status `reader_aad0e7.md:63` left open): the helper does
`membar.sys`, a volatile store of tail, `membar.gl`, and an exchange of the busy word
(`default_trampoline.cu:579-583`; `st.volatile.u64` and `atom.exch.b32` in the shipped PTX,
`R/rec-current-20261128/survey/reader_aad0e7.md:14`). A volatile store is a relaxed system-scope store (P91), so the
commit is `fence.sc.sys; st.relaxed.sys`: a release pattern only under the `fence.sc` reading. The
busy word's CAS and exchange carry no scope and are `.gpu` (P77). The acquiring side is a CPU load in
another process through another mapping: the alias assumption (section 6, item 5).

**Conditions:** section 2 for the commit word (strong, `.gpu`, one address, 64-bit); the reader must
read **the value this release wrote** (P44, P46). [inferred] A commit value that repeats across laps
(a plain 0/1 flag never cleared through a causal chain) lets a reader pair with the previous lap's
release and so with the previous lap's payload; a lap or sequence number in the word, or the reuse
chain of step 2, avoids that.

**SASS** (sm_87): `st.release.gpu` = `MEMBAR.ALL.GPU; ERRBAR; STG.E.64.STRONG.GPU`;
`fence.acq_rel.gpu` = `MEMBAR.ALL.GPU; ERRBAR` (+ `CCTL.IVALL` in C4's probe)
(`R/hash-round1-20261126/README.md:61-65`; C4 README:57-67).

**Measured:** the design's pair in C6, 0 weak outcomes in 10^8 (variant A); see section 6 for what the
neighbouring variants showed and why they do not relax anything.

### Step 4. A reader kernel on another stream: acquire the commit word, then read the payload

**Documented (D) for two kernels of one context.**
- `ld.acquire.gpu [M]` is an acquire operation, the first acquire pattern (P35, P36), and compiles on
  sm_87 (`LDG.E.64.STRONG.GPU` + `CCTL.IVALL`: `R/hash-round1-20261126/README.md:62`;
  at `.version 7.0` too, `R/hash-build-20261127/README.md:17-18`).
- The reader kernel's threads are in the writers' `.gpu` scope (P14). If the acquire reads the value
  the release wrote, the release pattern synchronizes with it (P46; both ends are `.gpu` operations on
  one address, so morally strong).
- Chain: payload stores -> (program order, P54) -> release -> (synchronizes, P55) -> acquire ->
  (program order) -> payload loads; the payload stores precede the loads in causality order (P56,
  P57, P59), so the loads cannot return anything older (P70). This is the message-passing litmus test
  (P71) with `st.release` and `ld.acquire` in place of fence-plus-relaxed.
- The 1533 snapshot is built exactly so: headers with `ld.acquire.gpu.global`, paired with the
  inserts' `st.release.gpu` (prototype `nv_gpu_model_maps.cpp:207-209`, 275;
  `R/hash-design-20261126/DESIGN.md:90`).

**The acquire form that needs a reading (P):** `ld.relaxed [M]; fence.acq_rel.gpu`. §8.8 names an
"acquire memory fence" (P37) and its example `fence.acquire` (P38), which sm_87 lacks (P85). The MP
litmus closes its acquire with a default (`acq_rel`) fence (P71, P84), which supports the reading; the
1533 snapshot uses `ld.acquire` to avoid the question (`R/hash-round2-20261127/README.md:120`).
`atom.acq_rel` on a counter is the other literal acquire (C4's `rmw_ar`, C4 README:40, 123).

**What reading the cursor gives:** nothing about slots. The writers' `atom.relaxed.add` is not a
release, so a reader that learns that position p is reserved must still acquire p's commit word. A slot
that is reserved and not committed has no documented deadline (below).

**Not documented:**
- **That the reader kernel runs while the writers run.** G1: concurrency "will depend on the version
  of CUDA and the compute capability". Stream priority does not preempt a running kernel (G3; measured
  the same, `R/step0-checks-20261115/README.md:39`). So latency of a concurrent drain is not bounded,
  and nothing may promise a drain inside one launch.
- **Progress of a writer the reader waits for.** Forward progress is guaranteed within a thread-block
  cluster (G11) and explicitly not across clusters (G12); G10 is an aim. A reader that spins on an
  uncommitted slot of another kernel's thread has no documented end. Measured: a second process made
  warps stand still for about 2.5 ms (`R/step0-checks-20261115/README.md:39`;
  `R/step0b-checks-20261116/README.md:30`). So: bounded wait, then a counted skip.
- **Visibility within bounded time.** A committed slot may not yet be visible to an acquire that runs
  just after in wall-clock terms; the model orders, it does not time
  (`R/hash-round2-20261127/README.md:117`).
- **Two processes time-sliced on one GPU: not covered at all.** Every scope is "in the current
  program" (P14, P15); CUDA C++ states its scope relations for each "program thread" (G5). A kernel of another process is in no
  scope of this one, so no pair of operations across the two is morally strong (P21) and no pattern
  synchronizes (P46) [inferred from the scope definitions]. The only text about two contexts is the archived v12.9 sentence that they time
  slice (G17). Memory can be shared between two processes' contexts on this board only by
  export/import handles (G18; no CUDA IPC); step 0 measured that an importer's kernel and DtoH read
  the writer's updates (`R/step0-checks-20261115/README.md:85`), class D for the API and NF/P for
  reads concurrent with the writer (`c5-guarantees/README.md:538`). A ring therefore belongs to one
  process (as 1531's device copy does), and cross-process delivery is steps 6 and 7.

**Complete delivery at a boundary (D):** once the writer kernel has ended and an in-process thread
holds an API edge from that end, no protocol is needed: "End of all threads in a kernel synchronize
with end of the kernel" (P48), then stream order, an event, or a synchronize/query return (P47, P50,
P52), then the enqueue of the reader kernel (P49). The prototype's delivery reads the application's
synchronization count before it enqueues its snapshot for this reason
(`nv_gpu_model_maps.cpp:612-619`). The hop from the application thread's synchronize return to the
agent thread's enqueue is a CPU-side ordering (an atomic counter), not an NVIDIA guarantee
(C5 claim 8, `c5-guarantees/README.md:398-407`).

### Step 5. A switch word the reader exchanges and writers load; a counter the reader takes with `atom.exch`

**Counter taken with `atom.exch` against writers' `atom.add`/`red.add`: documented (D) for the count.**
- `exch` is an `atom` operation (P79) and is atomic against other `atom`/`red` on the word when scopes
  include each other (P78, P64-P67, P27).
- [inferred] So each add lands either before the exchange (and is in the value it returns) or after
  (and is in the next value): no add is lost or counted twice. `red` writers are fine for this, since
  P64 speaks of any atomic operation.
- To also **acquire what the adders wrote before their add**, the adders must release
  (`atom.release`/`atom.acq_rel`, or `red.release`: a release operation by P9 and P7 [inferred; the
  text gives no `red.release` example]) and the reader's
  `exch` must be an acquire (`atom.acquire.exch` / `atom.acq_rel.exch`, P35, P36). Observation order
  runs through the chain of atomic operations (P45), so the exchange synchronizes with every release
  whose add it counted (C4's completer argument, C4 README:137-147). A `red` on the reader's side
  would not acquire (P40, P73, P74).

**The same argument, already checked once:** round two's hash insert reads the reservation count with
`ld.acquire.gpu`, and each winner adds to it with `atom.acq_rel.gpu`; a reader of a count at or above
the limit has synchronized with every add below it ("Why the precheck is exact",
`R/hash-round2-20261127/README.md:9-28`; instruction forms in `review/c5-device-part.cu:131-187`). A
ring's full check on a cursor is this shape. Measured there: the claim, the precheck and the
reservation held in 2,805 trials, each control failed (`README.md:45-59`); the publish order is C6.

**Switch word (reader stores or exchanges a new buffer id; writers load it): documented only as far
as the word itself.**
- With strong accesses on both sides, a writer's load returns the old or the new value whole (P63),
  and a thread that has read the new value does not read the old one afterwards (P68).
- If the reader's store is a release and the writer's load an acquire, the writer is causally after
  whatever the reader did before the switch (for example resetting the buffer it now offers): the
  edge that step 2's reuse condition needs.
- **Not documented: that writers which loaded the old value have finished.** A writer may load the old
  id, then store its payload and commit at any later time (2.5 ms gaps measured, above; no bound
  written anywhere). The switch alone never makes the old buffer quiescent. The reader learns that a
  slot is final only by acquiring that slot's commit word, or at a kernel-end API edge.
- **A two-word handshake needs `fence.sc`.** [inferred] A writer that announces itself in word A and
  then reads switch word B, against a reader that writes B and then reads A, is the store-buffering
  shape. The model forbids the outcome in which each side misses the other only with `fence.sc` on
  both sides (the SB litmus, `T/ptx-isa.txt` L7816-7845) and says so for the lighter fence (P72). `membar.gl` is `fence.sc.gpu` (P86). Putting both facts in
  **one** word and using one RMW on it avoids the fence: RMW atomicity orders the two sides (P64-P66).
- A CPU-written switch word read by GPU writers is a different case: system scope and
  `hostNativeAtomicSupported` (C5 claim 7); step 0 tested CPU release-store then GPU CAS with `.sys`
  atomics (`R/step0-checks-20261115/README.md:92`). A ring whose control words stay on the GPU does not
  need it.

### Step 6. Hand-over: the reader kernel completes, the agent thread synchronizes its own stream and reads pinned staging memory

**Documented (D) for the thread that synchronizes** (C5 claim 8, `c5-guarantees/README.md:378-385`).
- End of the reader kernel's threads -> end of the kernel (P48) -> completion of the stream's last
  task -> return of the synchronize (P50), or a successful query (P52). The chain composes by P54-P56,
  so every store of the reader kernel precedes whatever the agent thread does after the call returns.
- The API mechanisms also carry proxy-preserved causality (P53), which is what a read through another
  address needs (P57, P58).
- The guide's own example reads registered memory through the host pointer after a synchronize
  (`T/cpg-understanding-memory.txt` L500-523: kernel writes through `devA`, `cudaDeviceSynchronize`,
  host reads `a`; C4 README:243-247).
- **The agent thread's capture mode:** RELAXED (D3); never synchronize the context or device (G15).
  Measured both ways: a context synchronize from the copier crashed the process (rc 139) in four
  passes; the relaxed-mode remedy held (`R/step0b-checks-20261116/README.md:92`). The prototype sets
  the mode in `context_scope` (`nv_gpu_model_maps.cpp:828-847`) and waits with `cuStreamQuery`
  (`:490-506`).

**Readings inside this step (P):**
- The text names the runtime's `cudaStreamSynchronize` and `cudaSuccess`; the agent calls the
  driver's `cuStreamSynchronize` / `cuStreamQuery` (D1, D2). That the driver calls carry the same edge
  is a reading (C5 README:385). The driver's own sentence of equivalence is limited (`cuStreamQuery`):
  - D9 [drv-stream L981] "For the purposes of Unified Memory, a return value of CUDA_SUCCESS is equivalent to having called cuStreamSynchronize()."
- How a CPU load maps to the model's operations is not specified (C4 README:270-273, H1 a). For reads
  after completion this is what every CUDA program relies on.
- **Is the staging memory an alias?** The prototype allocates staging with `cuMemAllocHost` and gives
  the kernel `cuMemHostGetDevicePointer`'s result (`nv_gpu_model_maps.cpp:1022-1024`, 1297-1298); the
  agent reads through the host pointer (`:692`). D5 says the device pointer of `cuMemAllocHost` memory
  "is always equal to the returned host pointer" under unified addressing (1 on the Orin,
  `attrs.out.txt:42`); G6 says the returned pointers "can be directly used in kernel code"; D6 says the
  pointers differ where the registered-memory attribute is 0 (0 on the Orin, `attrs.out.txt:46`), in a
  paragraph about `cuMemHostAlloc` memory. Which holds for this staging buffer on this board was not
  recorded in any result I found (gap). If equal: same address, no alias question. If not: the read
  rests on P53 plus the guide's example, as for registered memory.

**Not documented: a DtoH copy against a running writer.** A copy is not a thread of the model and D7
says nothing about order; D8 defers to the guide, which is silent (C5 claim 5,
`c5-guarantees/README.md:271-322`). The copy engine on Tegra is the driver's choice (same section).
So device-memory payload reaches the CPU either through a reader kernel that writes staging, or by a
copy enqueued after the reader/writer completed (stream order, P47, G2).

### Step 7. The agent copies into a shared segment that another process reads

**No fetched NVIDIA text covers this (NF as a GPU guarantee; it is ordinary CPU shared memory).**
- C5 claim 8: the hop "rests on the CPU's memory model, not on a fetched text"; the Arm architecture
  manual was not fetched (`c5-guarantees/README.md:398-407`, 607).
- C++ addresses it as recommended practice only (X1), with the usual release/acquire edge between
  atomic operations (X2).
- Today's model maps do it with relaxed atomic stores of the values and one release increment of a
  delivery counter, which readers acquire before they read (`nv_gpu_model_maps.cpp:690-709`,
  `:103-106`). [inferred] A record stream needs the same shape per batch: copy records, then
  release-store the new tail; a reader acquire-loads the tail and reads only below it.
- **What this step removes:** the reader process never touches memory the GPU writes, so the
  undocumented alias assumption of today's 1527 path (C4 README:201-247, H1 b; BRIEF section 3) is
  not needed.

## 4. Measured cost of each primitive

All from the Orin (sm_87), clocks fixed. "Empty kernel" = hand-written kernels that do only the
operation; cost is fully exposed and the percentages earlier rounds attach are projections. Shapes:
anchor = 512 x 512 threads (8,192 warps), large = 8,192 x 512, full = 24 x 512 (12,288 resident
threads). Step 0 values are pass 1 unless stated (pass 2 within 0.71-1.17, median 0.998:
`R/step0-checks-20261115/README.md:128`).

### 4.1 Atomic adds by shard

| what | operation | unit | value | where measured | source |
|---|---|---|---|---|---|
| one word per bucket for the grid | `red.global.add.u64`, result unused | ns per thread, **carry included** | 1.090 / 1.103 (anchor), 1.086 / 1.099 (large) | empty kernels, nearly every thread in one bucket, two passes | `R/map-model-proto-20261116/README.md:196-203`; `merge-cost/result-q1q2.txt:3-7`; `merge-cost/merge_cost.cu:67-69`, 94-102 |
| one word per SM | same | same | 0.363 / 0.366, 0.353 / 0.356 | same | same |
| one word per lane | same | same | 0.297 / 0.287, 0.292 / 0.281 | same | same |
| one word per (SM, lane) | same | same | 0.163 / 0.159, 0.159 / 0.154 | same | same |
| the carry alone (no add) | - | same | 0.098 / 0.101, 0.094 / 0.097 | same | same |
| add alone [computed: row minus carry] | | ns per thread | one word 0.99-1.00; per SM 0.26-0.27; per lane 0.18-0.20; (SM, lane) 0.057-0.065 | | README:31 gives "about 1.0" and "about 0.06" |
| per-lane add on the lane's own word | `atom.global.add.u64`, **result used** | ns per thread | device 0.057 / 0.153 / 0.195 (anchor / large / full); registered 0.291 / 0.275 / 0.489 | empty kernels | `R/step0-checks-20261115/README.md:68-69` |
| all 32 lanes on one word per warp (not aggregated by ptxas) | same | ns per thread | device 0.275 / 0.465 / 0.445; registered 59.95 / 58.88 / 81.37 | empty kernels | `e2-cost/real-run/run-20261115-050452/summary.csv` rows `atom_warp_all` f0 R1; `summary.md:74`, 112, 152 |
| lane 0 on one word per warp | `atom` (result used) / `red` | ns per warp | device: atom 1.57 / 2.06 / 5.56, red 0.93 / 0.76 / 5.06; registered: atom 50.54 / 47.75 / 55.68, red 17.64 / 17.74 / 44.47 | empty kernels | `R/step0b-checks-20261116/c3-costparts/README.md:259-262` (step 0's data) |
| the same, steady state (slope from R = 1 to R = 8) | | ns per warp | device: atom 0.634, red 0.234 (anchor) | empty kernels | `summary.csv` rows `atom_warp_leader`/`red_warp_leader` dev f0 R8 |
| lane 0 of every warp on one word per SM (48 warps per SM; ptxas-aggregated form) | `atom` | ns per warp | device 1.78 (large), 5.57 (full); registered 293.6, 107.0 | empty kernels | `c3-costparts/README.md:264` |
| the same, per counted op over all 8 SMs, R = 16, full | `atom` | ns per counted op | device 49.9 (1 warp per SM) to 1.3 (48); registered 105.8 to 81.7 | empty kernels | `e2-cost/real-run/run-20261115-050452/summary.md:212-218`, 240-246; reading rule `e2-cost/README.md:147` |
| CAS increment loop on one word per SM, 48 warps, R = 16 | `ld.volatile` + `atom.cas` | ns per counted op | device 43.8; registered 3,808.5 | empty kernels | same file, 274, 302 |
| every lane increments one chunk counter (device) after its own gpu fence, plus a 256-B warp store | `fence.acq_rel.gpu; atom.relaxed.gpu.add` | ns per warp record | 18.7-33.6 over chunk sizes 1-8,192 warps; 33.2-33.6 from 384 warps up ([computed] about 1.04 ns per lane) | empty kernels, converged warps | `R/step0b-checks-20261116/c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md:94-96` (l8 table, rows `ar32_*`) |
| cursor claim in device memory, one per warp | `atom` by lane 0, broadcast | ns per warp record | about 1.1 [computed: 2.61 - 1.50] | empty kernels | C4 README:519 |
| cheapest correct per-lane slot claim (claim, tag, release, exit accounting) | lock-free per-SM per-lane pool | ns per thread | 0.214 (0.117 over an unclaimed slot) | empty kernels | `R/step0b-checks-20261116/README.md:38` |
| acquire CAS claim + `st.release` on the lane's own slot | `atom.acquire.gpu.cas`, `st.release.gpu` | ns per thread | 0.417 (0.312 over a tag store) | empty kernels, anchor, pass 2 | `c3-costparts/real-run/run-20261116-001331/summary.md:212`, 222 |
| add into (SM, lane) shards on a real kernel, shortest form | `red.global.add.u64` | ns per thread | 0.010-0.015 | tg128, mul_mat_vec_q, every thread, three passes | `R/probe-cost-20261117/README.md:203` (`addmin`), verdict R5 `:222` |
| same add as the generic atomic the JIT emits (with `isspacep`) | generic `atom.add` -> `ATOM.E` + predicate | ns per thread | 0.061-0.069; the form alone 0.035-0.042 dearer than `red.global` | same | same file `:208` (`locc`), `:213` (`locc - addg`) |
| a generic `red` against `red.global` | | ns per thread | 0.028-0.033 dearer | same | same file `:216` (`addmingen - addmin`) |

Registered memory serializes atomics at 82-106 ns per op on one word per SM
(`R/step0-checks-20261115/README.md:76`); a chunk counter in registered memory cost 98-656 ns per warp
record (`R/step0b-checks-20261116/README.md:71`). Control words belong in device memory.

### 4.2 `atom` against `red`

- Empty kernels, lane 0 on a per-warp word, device: 1.57 vs 0.93 ns per warp at R = 1 (0.64 apart);
  steady state 0.634 vs 0.234 (rows above).
- Real kernel: only the generic `ATOM.E` form against `RED` was timed (0.035-0.042 ns per thread,
  above). `atom.global.add.u64` with the result **unused** compiles to the same `RED` plus one `YIELD`
  (compiled, not timed: `R/probe-cost-20261117/README.md:193`, `addmina`).
- **A value-returning `atom.global.add` on a real kernel was never compiled or timed:** "A fetch
  needs the reply, so it stays an `atom` (on `.global` for a known-origin pointer; not compiled or
  timed here)" (`R/probe-cost-20261117/README.md:234`).

### 4.3 Fences, release stores, acquire loads

| what | unit | value | where | source |
|---|---|---|---|---|
| a fence alone, all 32 lanes (one warp instruction) | ns per warp | `membar.sys` 6.860, `fence.acq_rel.sys` 6.869, `membar.gl` 1.001, `fence.acq_rel.gpu` 1.002 | empty kernels, anchor, pass 2 | `c3-costparts/real-run/run-20261116-001331/summary.md:279-282` |
| a fence alone, lane 0 only | ns per warp | 6.750 / 6.744 / 1.016 / 1.016 (same order) | same | same, 283-286 |
| fence part after an 8-B store by every lane | ns per warp | device: sys 7.058, gpu 0.981 (acq_rel 7.054 / 0.978); registered: sys 6.124, gpu 0.032 (6.128 / 0.030) | same | same, 288-296 |
| fence part after lane 0's 8-B store | ns per warp | device: sys 6.210, gpu 0.896; registered: 5.934, 0.893 | same | same, 298-302 |
| lane-0 fence alone (C4's harness) | ns per warp | gpu 0.88, sys 6.63-6.64 | empty kernels, anchor, pass 2 | `c4-batch-fence/real-run/run-20261116-002008-full/cost/summary.md:12-25` |
| 32-B record by lane 0, then a fence | ns per warp | none 1.90; gpu 2.58; sys 10.63-10.64 | same | same file, 16-20 (`rec`, `rf_argpu`, `rf_arsys`) |
| 8 B per lane (256 B per warp), then a fence | ns per warp | none 2.09; gpu 2.10; sys 8.15 | same | same lines, l8 column |
| `membar.sys` inside today's helper 25 | ns per record | 2.15 / 1.05 (the second at the resolution of 1.04) | rms_norm, real kernel, 16-B record | `R/rec-current-20261128/README.md:116` |
| how long a `membar.sys` lasts while the GPU publishes | us | median 29.1 (stress), 6.7 (normal), p99 under 42 | hand-written publisher | `R/step0-checks-20261115/README.md:90`; `e4-publish/README.md:219` |
| acquire on a CAS plus release on a store, against the relaxed forms | ns per thread | 0.0199 (anchor), 0.0197 (large), 0.0275 (full) | empty kernels, every lane, own slot, pass 2 | `c3-costparts/real-run/run-20261116-001331/summary.md:223`, 246, 269 |
| contributor gpu release + completer gpu acquire, no system fence, over the unfenced protocol | ns per warp record | 0.74-1.30 (32-B record by lane 0); 0.17-1.19 (8 B per lane) | empty kernels, anchor | same file, 75 and 133 ("Fence share", row `nosys`) |
| `atom.acq_rel.gpu` against `atom.release.gpu` as the contributor's counter add (the acquire adds `CCTL.IVALL`) | ns per warp record | -0.02 to +0.29 over chunk sizes 1-8,192; +0.09 to +0.14 from 32 warps up [computed from rows `rmw_ar`, `rel_ar`] | empty kernels, anchor, w32 | same file, 41 and 43 |
| a strong load of a header word, compare, dependent address (not an acquire) | ns per thread | +0.034-0.037 over 1531's add | tg128, mul_mat_vec_q, real kernel | `R/hash-round1-20261126/README.md:43-52` |

Not isolated anywhere: one `st.release.gpu` against one `st.relaxed.gpu`; one `ld.acquire.gpu` against
one `ld.relaxed.gpu`. C6 ran both forms for correctness only; its wall times (12.8-17.7 s per 10^8
instances, `c6/C6-report.md:157-160`) are whole-harness figures with polling, not costs.

### 4.4 Plain stores, device against registered memory (empty kernels, hand-written, coalesced)

| what | unit | device | registered | source |
|---|---|---|---|---|
| 8-B store per thread | ns per thread, anchor / large / full | 0.032 / 0.060 / 0.174 | 0.065 / 0.060 / 0.215 | `R/step0-checks-20261115/README.md:64-65` |
| 8-B store per thread + `membar.sys` | same | 0.259 / 0.249 / 0.282 | 0.258 / 0.246 / 0.337 | same, 66-67 |
| 8-B store per thread, steady state (slope) | ns per thread, anchor | 0.086 | 0.080 | `e2-cost/real-run/run-20261115-050452/summary.csv` rows `st_lane32` f0 R8 |
| 32-B record per thread (4 x u64 per lane) | ns per thread, anchor / large / full | 0.748 / 0.739 / 0.867 | 2.99 / 2.93 / 3.01 | README:72-73 |
| 32-B record per warp, lane 0 | ns per warp, anchor | 1.50 (7.98 with `membar.sys`) | 1.61 (10.06) | `e2-cost/real-run/run-20261115-050452/summary.md:22-25` |
| 32-B record per warp, lanes 0-3 | ns per warp, anchor | 1.38 (7.63) | 1.38 (7.41) | same, 26-29 |
| read-modify-write over a plain store | ns per thread, anchor | +0.022 | 0.16 for the RMW ("uncached read") | `c3-costparts/real-run/run-20261116-001331/summary.md:49`; `R/step0b-checks-20261116/README.md:53` |

Real code, registered memory, today's helper 25 on rms_norm: 53.95-54.87 ns per 16-B record; the byte
loop replaced by 8-byte loads and stores saves 39.36-40.11 ns; CAS + exchange of the busy word
3.05-3.78 ns (`R/rec-current-20261128/README.md:112-116`); 15.3-16.1 ns per extra byte and 238-241 ns
for the same record in 128-B slots, cause not measured (same file, section 3). No device-memory
payload store through a helper has been timed.

### 4.5 A record into a per-SM ring (step 0 e2 `comp_rec`; step 0b C3 reused the data)

**How it was built** (`R/step0-checks-20261115/e2-cost/src/kernels.cu:377-404`, constants `:30-32`):
- one ring per SM (`%smid & 63`), 4,096 slots of 64 B (4 record words, a lap word at +4), cursors 128 B
  apart at the start of the buffer;
- lane 0 does `atom_add(cursor, 1)`; `__shfl_sync(FULL_MASK, pos, 0)` hands the position to the warp;
- lanes 0-3 store 8 B each into slot `pos % 4096`; `__syncwarp(FULL_MASK)`;
- lane 0 optionally `membar.sys`, then `st.relaxed.sys` of the lap word (`pos + 1`);
- **no full check, no drop path, no reader: the ring wraps silently and "lap words are never read"**
  (`e2-cost/README.md:149`); one record per warp; the cursor `atom` is ptxas-aggregated
  (`e2-cost/README.md:146`); full-mask warp collectives, so converged warps only.

| memory | fence | ns per record, anchor / large / full | source |
|---|---|---|---|
| device | none | 2.61 / 2.39 / 7.10 (pass 2 anchor 2.62) | `e2-cost/real-run/run-20261115-050452/summary.md:33`, 46, 59; `run-20261115-060441/summary.md:33` |
| device | `membar.sys` | 9.22 / 8.78 / 13.26 (pass 2 anchor 9.15) | same, 32, 45, 58; pass 2 `:32` |
| registered | none | 112.42 / 110.11 / 129.50 | same, 31, 44, 57 |
| registered | `membar.sys` | 211.83 / 216.83 / 130.28 | same, 30, 43, 56 |

Step 0b C3 took no new measurement for it: "(c) Thread-end operations from step 0's data (no new
runs)" (`c3-costparts/README.md:249`); its projection is 7.0-7.7% unfenced and 25.8-27.1% fenced of a
512-token prefill, device memory (`R/step0b-checks-20261116/README.md:56`), and it adds that the
figure needs converged warps, "which exit probes cannot assume". It is a per-warp, lane-0, collective
ring: **not the price of a per-lane ring with a commit word and a full check.**

### 4.6 The batched-fence protocols of C4 (what the names mean, and the numbers)

Setting (C4 README:14-33, 299-311): records in registered memory, one flag line per chunk in
registered memory, one completion counter per chunk in **device** memory; each contributing warp
writes its record, releases at gpu scope, and increments the chunk's counter; the warp whose
increment completes the chunk acquires at gpu scope, issues one **system** fence and stores the flag;
the CPU acquire-loads the flag. Chunk membership is static (warp index / G). Layout `w32` = one 32-B
record per warp by lane 0; `l8` = 8 B per lane.

| name | contributor, after its record | completer | status in the model (C4 README:37-52, 165-189) |
|---|---|---|---|
| `rel_ar` | `atom.release.gpu.add` | `fence.acq_rel.sys; st.relaxed.sys` | literal patterns; one fence closes the acquire and opens the release (the "endpoint reading") |
| `rmw_ar` | `atom.acq_rel.gpu.add` | same | literal; the only variant whose acquire is an acquire operation |
| `ar_aa` | `fence.acq_rel.gpu; atom.relaxed.gpu.add` | `fence.acq_rel.gpu; fence.acq_rel.sys; st.relaxed.sys` | literal; acquire fence by the MP litmus |
| `ar_ar` | `fence.acq_rel.gpu; atom.relaxed.gpu.add` | `fence.acq_rel.sys; st.relaxed.sys` | as `rel_ar` |
| `ar_sc`, `rel_sc`, `tf_sc` | as above (`tf_sc`: `membar.gl` first) | `fence.acq_rel.gpu; fence.sc.sys; st.relaxed.sys` | need "`fence.sc` is at least an acq_rel fence" |
| `ar32_*` | every lane: `fence.acq_rel.gpu; atom.relaxed.gpu.add` | as the matching variant | literal without `bar.warp.sync` |
| `nofence` / `none` | `atom.relaxed.gpu.add` | `st.relaxed.sys` | control: no synchronization |
| `sysonly` | `atom.relaxed.gpu.add` | completer's system fence only | control: contributors do not release |
| `nosys` | gpu release | gpu acquire, no system fence | control: nothing reaches the host's scope |
| `early` | flag before the record | | control: must fail |

Cost, anchor, pass 2, ns per warp record (`.../run-20261116-002008-full/cost/summary.md:28-45`, w32 table;
summarized in `R/step0b-checks-20261116/README.md:60-71`):

| warps per system fence | 1 | 8 | 48 | 96 | 384 | 1,536 | 8,192 |
|---|---:|---:|---:|---:|---:|---:|---:|
| `rel_ar` | 15.10 | 11.69 | 6.54 | 4.99 | 3.68 | 3.34 | 3.20 |
| `rmw_ar` | 15.13 | 11.67 | 6.67 | 5.11 | 3.82 | 3.46 | 3.29 |
| `ar_aa` | 19.80 | 10.52 | 6.38 | 5.09 | 3.82 | 3.50 | 3.34 |
| `nosys` (gpu scope only) | 4.51 | 4.00 | 3.47 | 3.33 | 3.23 | 3.22 | 3.22 |
| `nofence` | 3.76 | 2.70 | 2.56 | 2.52 | 2.49 | 2.48 | 2.48 |
| `ar_sc`, counter in registered memory | 98.33 | 274.83 | 435.85 | 515.11 | 615.03 | 650.60 | 655.50 |

References in the same run: record only 1.90; record + one system fence per warp 10.63-10.64;
per-warp publication 11.20-11.23. Correctness (`.../pubc/summary.md`): every protocol variant 0
violations in up to 2.0 x 10^8 chunk-rounds; `none` 1,220 of 7.8 x 10^7 at one warp per fence and 35%
at 48; `early` fails everywhere; **`nosys` failed at one warp per fence in the l8 layout: 76 of
7.76 x 10^7 in pass 2 (`:16`), 32 of 7.82 x 10^7 in pass 1** (`run-20261115-235928-full/pubc/summary.md:16`),
and 0 at larger chunks and in w32; `sysonly` 0 everywhere. The completer's system fence lasted
51-55 us at the median in a launch's first round and 1.6-1.7 us in other rounds (pass 2, `:206-213`). These protocols publish to the CPU while the kernel runs, so their
GPU-to-host link rests on the alias assumption H1 b (C4 README:201-247). A ring whose reader is a GPU
kernel needs none of the system fences: `nosys`'s row is the nearest measured figure for a gpu-scope
release per record with a counter, at 3.2-4.5 ns per **warp** record, lane 0 only.

### 4.7 Hand-over and delivery

| what | value | source |
|---|---|---|
| DtoH copy speed, 64 KiB / 1 MiB / 16 MiB | idle 20.6 / 26.0 / 28.3 GB/s (p50 latency 28 / 65 / 616 us); writer saturating DRAM 3.3 / 6.3 / 6.9 GB/s (83 / 234 / 2,515 us) | `R/step0-checks-20261115/README.md:82` |
| a copier thread inside llama-bench (pp512 / tg128 loss) | idle 0.2% / 0.0%; 1 MiB per 1 ms 0.3% / 0.6%; 16 MiB per 1 ms 3.5% / 7.9%; continuous 5.4% / 12.2% | same file, 84 |
| 1531 delivery (snapshot kernel, query, copy), `lat` | average 0.61-0.65 ms (pp512), 0.30-0.31 ms (tg128); longest 3.9-4.1 / 15.9-16.3 ms | `R/map-model-proto-20261116/README.md:214-219` |
| 1533 delivery | 7.2-7.8 ms at 262,144 entries | `R/hash-build-20261127/README.md:105` |
| CPU reader through `bpf()` | about 7M 40-B records/s | `R/step0-checks-20261115/README.md:103` |

## 5. Places where the brief's figures are looser than their sources

1. **Atomics by shard: "(1531, tg128 mul_mat_vec_q, every thread): a global word per bucket 1.09-1.10
   ns per thread, (SM, lane) shards 0.15-0.16"** (BRIEF section 4). The source is the merge-cost
   benchmark: **empty kernels** at 512 x 512 and 8,192 x 512, `red.global.add` (no result), nearly
   every thread in one bucket, and the figure **includes the carry** (0.094-0.101)
   (`R/map-model-proto-20261116/README.md:196-203`). It is not a tg128 measurement and not an `atom`.
2. **"`atom` with a used result dearer by 0.035-0.042"** (BRIEF section 4). The source difference is
   `locc - addg`: the JIT's **generic** atomic behind `isspacep.global` (an `ATOM.E` that sets a
   predicate) against `red.global`, both with the result unused
   (`R/probe-cost-20261117/README.md:213`, "the atomic's form"). A fetch-add on the `.global`
   address was not compiled or timed (`:234`).
3. **"a gpu-scope fence about 1.0 ns per warp against 6.9 for a system fence (step0b C3)"** is the
   fence alone or after a device-memory store by every lane. After a registered-memory store by every
   lane the gpu fence part was 0.03 ns per warp, and in C4's l8 layout 0.01 (section 4.3). The range
   is 0.0-1.0 ns per warp.

## 6. Where a ring design would be tempted to rely on something measured but not documented

Each line: the temptation; the measured result; the class; what the documents require instead.

1. **Dropping the release or the acquire because the test passed with one half.** C6 variants B
   (relaxed publish, reader fence) and C (release publish, no reader fence): 0 weak in 10^8 each; D
   (neither): 78,461, all across SMs (`R/hash-round2-20261127/README.md:86-102`). NF for B and C: the
   order is guaranteed only with both patterns (P46). Keep both.
2. **Dropping the contributors' release or the completer's fence in a batched protocol.** C4 `sysonly`
   0 violations everywhere; `nosys` 0 at 8 and 48 warps but 76 and 32 violations at one warp per fence
   in the two passes (section 4.6). NF; `nosys` also fails in practice.
3. **Reading zeros as proof of an ordering.** A system fence lasts microseconds (6.7-29.1 us median)
   and a fenceless wait of the same length also showed 0 violations
   (`R/step0-checks-20261115/README.md:90`). Every zero-violation result in step 0, C4 and C6 is "consistent
   with the model" (the wording of C4's rule, C4 README:422). The duration of a fence is never a guarantee (`c5-guarantees/README.md:590-594`).
4. **A DtoH copy of ring memory while writers run**, flags first then payload. Step 0's `sepff`: 0
   violations at every size (`R/step0-checks-20261115/README.md:82`). NF (C5 claim 5). Allowed only as
   a performance path with per-record validation and counted rejects, or after a completion edge.
5. **The reader process reading GPU-written registered memory directly** (today's 1527 poll). Works
   in every run so far; rests on the alias assumption H1 b, which no document states
   (C4 README:201-247; `R/step0b-checks-20261116/README.md:73`). P at best. Steps 6 and 7 avoid it.
6. **The hardware position as an exclusive slot** (one writer per (SM, warp slot, lane), so no
   atomic and no commit word). Step 0: 0 collisions in 33 launches, 0 id changes under time-slicing
   (`R/step0-checks-20261115/README.md:37-39`). NF, contradicted by weaker text (P87-P89, G14).
7. **Whole warps at exit probes** (one reservation per warp, a leader's commit for 32 lanes). Every
   llama.cpp exit-probe call had 32 lanes (`R/step0-checks-20261115/README.md:110`); a warp claim with
   an `__activemask()` mask and a retry had 3.5-41.7M violations
   (`R/step0b-checks-20261116/README.md:37`). NF for the mask; a workload property for the 32 lanes.
   The cheap per-warp figures of sections 4.5 and 4.6 all use full-mask collectives.
8. **Assuming a committed record is visible to the reader a moment later.** Never violated in the hash
   rounds; no clause bounds visibility in time within a launch
   (`R/hash-round2-20261127/README.md:117`). A reader pass may miss a slot; completeness comes from a
   kernel-end API edge (step 4), not from polling.
9. **Assuming the old buffer is quiet after the switch, or that a reserved slot will be committed soon.**
   Not measured as such; warps stood still for about 2.5 ms under time-slicing, and progress across
   kernels is not guaranteed (G12). Requires per-slot commit words and a bounded wait with a counted
   outcome.
10. **A drain inside one launch** by a higher-priority stream. Never happened in 30 tries; and here
    the document agrees it will not (G3). Concurrency of the reader kernel with the writers is not
    promised either (G1).
11. **The synchronize from the agent as a context synchronize.** Crashed the process in every pass
    (rc 139); invalid by G15.
12. **`membar.gl` as the release half** (it is what the trampoline has today as `fence_gpu`). Same SASS
    family as `fence.acq_rel.gpu` and the same price (1.00 ns per warp); a release fence only by a
    reading of `fence.sc` (step 3). `fence.acq_rel.gpu` or `st.release.gpu` cost the same and need none.
13. **`%globaltimer` for ordering records across shards.** Fine as a label for people; P90 says the
    behaviour "may change or be removed". An ordering promise cannot rest on it.
14. **ptxas's warp aggregation of a cursor add** (contiguous positions per warp, one atomic per warp).
    Observed in SASS (step 1); a compiler choice that depends on the address being provably uniform.
    May set cost expectations only.
15. **Plain stores "cost the same in both memories"** (BRIEF section 4). Measured for coalesced hand-written stores on
    empty kernels (ratio 1.0-1.3; 2.0 for the 8-B per-thread store at anchor and 3.5-4.0 for 32-B
    per-thread records, section 4.4). Through today's helper on a real kernel, registered memory cost
    54 ns per 16-B record with causes only inferred. A parameter, to be measured in the combination.

## 7. Gaps (not found or not measured)

- **A value-returning `atom.global.add` contended by shard on a real kernel**: never compiled or
  timed. Nearest proxies and their limits: step 0's `atom_lane` (own word, no contention),
  `atom_warp_all` (32 lanes on a per-warp word, empty kernels), `atom_sm` (lane 0 only, aggregated,
  per counted op over 8 SMs); C4's `ar32_*` (includes a per-lane fence and a store); merge-cost (`red`,
  not `atom`); C2's per-lane claim (a whole mechanism).
- **One `st.release.gpu` or one `ld.acquire.gpu` in isolation**, and any release store on a real
  kernel per record: not timed (section 4.3).
- **`atom.exch` in device memory**: not timed in isolation anywhere I found (C2 uses it inside a
  mechanism, `R/step0b-checks-20261116/c2-claim/README.md:182`).
- **The combination** (reservation + payload store + commit + reader kernel + staging + segment copy):
  never measured (BRIEF section 7; `R/step0b-checks-20261116/README.md:103`).
- **A device-memory payload store through a helper on a real kernel**: not timed; only today's
  registered-memory helper and hand-written empty-kernel stores exist.
- **Whether `cuMemAllocHost` staging has host pointer == device pointer on this board**: not recorded
  (step 6). D5 and D6 point different ways for this board's attributes.
- **The memory sync domain count on the Orin**: documented as 1 below compute capability 9.0 (G9), not
  read on the board.
- **A reader kernel in a second process against writers in the first**: outside every documented scope
  (step 4); step 0 part C measured that it reads updates, with no ordering test against a protocol.
- **The CPU side of step 7**: no CPU-architecture text was fetched; C++ gives recommended practice.
- **Not searched:** the CUDA Runtime API reference, libcu++/CCCL pages, the driver API's module and
  library sections (C5's known limits, `c5-guarantees/README.md:603`). NF means not found in the 62 fetched pages.
- **Version:** the quotes are PTX ISA 9.5 / CUDA 13.5; the board runs 13.2.2 (PTX ISA 9.2). All quotes
  of pages with a 13.2.2 copy are present there too (one wording difference, G6).
