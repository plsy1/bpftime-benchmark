# Packaging gpu-maps (2026-12-21)

Rules: [RULES-pk.md](RULES-pk.md) (written before the change). gpu-maps 5c8bbea -> 4349f52;
bpftime moves its submodule.

**Kept by the rule as written. Decision: kept (user 12-21: "推送并发布"), released as v0.1.0.**

## What is added

- version 0.1.0 in `capi/gpu_maps_version.h` (CMake reads it); the shared libraries get
  VERSION 0.1.0 and SOVERSION 0 (`libgpu_maps_emit_c.so.0`, `libgpu_maps_stream_c.so.0`);
- `install()` (only when gpu-maps is the top-level project, or GPU_MAPS_INSTALL=ON): the shared
  C libraries, the static C++ libraries, the headers in the tree's layout under
  `include/gpu_maps/`, a CMake package (`gpu_maps::emit_c`, `::stream_c`, `::device`, `::layout`,
  `::emit`, `::store`, `::deliver`) and `gpu-maps.pc`; the same `gpu_maps::` names in a build
  tree;
- ctest: emit_golden; no_leak (label nvcc); device_forms, recwait, device_hash (label gpu);
- `.github/workflows/ci.yml`: the build without CUDA, the tests that need no GPU, the install,
  and `test/consumer` (a C project that finds the install and calls the emitter);
- `CHANGELOG.md`, the README's build-and-install section.

## Checks

| | result |
|---|---|
| P1 install into a scratch prefix | libraries with SONAME `libgpu_maps_*_c.so.0`, 21 headers in the tree's layout, the CMake package (no source-tree path in it), `gpu-maps.pc` (`out/install-tree.txt`, `out/gpu-maps.pc`) |
| P2 a CMake project outside the tree (`find_package(gpu_maps 0.1)`, CUDA) builds test/device_hash's program against the install | PASS, linked to the installed `.so.0` (`out/consumer-find_package.log`) |
| P2 a project built with `pkg-config --cflags --libs gpu-maps` (nvcc) builds the wait-mode test | overflow case PASS (`out/consumer-pkgconfig.log`) |
| P3 ctest in the top-level build | 6 of 6 pass: emit_golden, no_leak, device_forms, recwait, device_hash (and the fixture) (`out/ctest.log`) |
| P4 the workflow's steps on this board without CUDA | build, ctest -LE "gpu\|nvcc" (emit_golden), install, test/consumer PASS, pkg-config 0.1.0 (`out/ctest-cpu.log`) |
| P5 bpftime with the new submodule (add_subdirectory) | its agent, syscall server, three pass libraries and both test binaries byte-identical to the build before (`out/sums-before.txt`, `out/sums-after.txt`); GPU_MAPS_INSTALL and GPU_MAPS_BUILD_TESTS OFF there; only gpu-maps' own C libraries differ (their SONAME) |

The workflow itself has not run on GitHub yet (it runs on the first push).

A correction: the TIMELINE entry of gpu/dh-20261221 says the nvcc hosts can use "all five
maps"; gpu-maps holds four (the sum array, the per-thread array, the device hash map, the record
stream). The thread-local map (1530) stays in bpftime.

## Against the rules

| | result |
|---|---|
| P1-P5 | met |

## Addendum: 0.1.1 (packaging only)

gpu-maps a778cc9 (no code or interface changes):

- `gpu-maps.pc` finds its prefix relative to itself (the install can be moved); the install
  carries LICENSE, README.md and CHANGELOG.md;
- the two C libraries export only the C interface (hidden visibility, linker version script
  `capi/gpu_maps_c.map`): `libgpu_maps_stream_c` 17 symbols, `libgpu_maps_emit_c` 12, the same
  lists as before; without it, a build with the C++ runtime static still exported 41 (then 22)
  `std::` template and typeinfo symbols that a host's own could meet;
- the CI's second job builds all five libraries for x86_64 Linux in NVIDIA's CUDA 12.4 container
  (Ubuntu 22.04, GCC 13, the C libraries with the C++ runtime static), runs the tests that need
  no GPU (the nvcc one included), uses the install from another directory with a C and a CUDA
  project, and keeps the package; a third job attaches it to a v* tag's release.

Checked on this board (aarch64; the container cannot run here without root): the same link
flags, ctest 6 of 6 (the GPU tests included), the install moved and used by test/consumer's C
program and its CUDA build of the hash map test (both run, PASS), no libstdc++ among the C
libraries' needs, the exports as listed. The x86_64 package is first built by the CI on the push;
it is not run on an x86_64 GPU.
