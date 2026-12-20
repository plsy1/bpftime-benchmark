# RULES-dv: the device-side names and refactor (2026-12-20)

User 12-20: "先修名字泄漏那一条 然后重构". Base: gpu-maps 8c92dfc (bpftime 446d8b4ee).

Baseline checked before any change: `make -B` of layout/devhash, layout/recstream and
layout/recwait in a scratch copy with clang 16.0.6 reproduces all five checked-in
`*_ptx.h` byte for byte.

## Step 1: the name leak

recstream.cu ends its device functions with a file-scope `using namespace recstream_impl;`
(which itself imports bpftime_recstream); device/gpu_maps.cuh includes recstream.cu, so an
nvcc host's global namespace gets u64, u32, smid, laneid, MAGIC, WORD_OFF, RET_*, CTR_*,
HDR_* and the rest. Fix: the C-linkage functions inside the namespace (as recwait.cu does),
no file-scope using-directive in any file a host includes.

Kept if: L1 a new test (test/no_leak) that declares those names at global scope and uses them
unqualified fails to compile against 8c92dfc and compiles after; L2 the regenerated headers
are byte-identical to the checked-in ones (the fix changes no PTX); L3 nvcc consumers build
(test/recwait, test/device_forms, NVBit bsx/mtx/icx/gm_smoke) and test/recwait and
device_forms pass.

## Step 2: the device-side refactor

- one shared header (layout/ptx_forms.cuh): the clang shim and the PTX instruction wrappers,
  each named after its exact instruction (forms that differ today, such as st.global.b64
  and st.global.u64, or nanosleep with and without a memory clobber, stay separate forms);
  the four device sources use it in place of their own copies;
- device/gpu_maps.cuh: the SM-group refusal count, the closed/full hint and the
  reserve-store-commit sequence written once each;
- the reader's switch kernel split into phases (always-inline functions);
- the other device sources' file-scope using-directives moved into their namespaces.

Kept if: D1 the regenerated `*_ptx.h` are byte-identical to the checked-in ones (any part
that changes PTX is reverted, not kept); D2 for nvcc consumers (test/recwait and the NVBit
tools bsx, mtx, icx, gm_smoke built against before and after): the machine code (cuobjdump
-sass) and register counts identical, or, where they differ, NVBit block_sched (bsx drop and
wait modes) timed on hotspot and lud, two passes of 3, no cell more than 2% slower in both;
D3 test/emit_golden, test/recwait (control CAUGHT), test/device_forms, test/no_leak pass;
D4 bpftime with the new submodule: 71 of 71 probe objects identical to rf, suites as rf.

Prediction: step 1 and D1 byte-identical; the gpu_maps.cuh change may move nvcc's register
allocation (NVBit's 24-register cap), so D2 may need the timing.

Amended before any timing (12-20): the reader's switch kernel split changed its PTX (a struct
in local memory, depot 48 -> 136 bytes) and was reverted, as D1 says. After the
gpu_maps.cuh change only the pointer form of the drop-mode write (record_output) has
different machine code; bsx's default drop and wait modes (record_output_words,
record_output_wait_words) and both wait forms are byte-identical. So D2's timing is of the
tools that changed: NVBit mtx (memtrace, drop mode, record_output) on hotspot and lud and bsx
in its pointer mode (gmp) on hotspot and lud, before (gpu-maps 8c92dfc) vs after, two passes
of 3, no cell more than 2% slower in both.
