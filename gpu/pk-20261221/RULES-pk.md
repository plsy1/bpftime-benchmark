# RULES-pk: packaging gpu-maps (2026-12-21)

User 12-21: "那想办法把这个库包装一下吧". Base: gpu-maps 5c8bbea (bpftime f8c4d4b43).

## What is added

- a version: `capi/gpu_maps_version.h` (GPU_MAPS_VERSION_MAJOR/MINOR/PATCH, the string), read
  by CMake as the project's version; 0.1.0; the shared libraries get it as VERSION and SOVERSION;
- `install()`: the shared C libraries, the static C++ libraries, and the headers a host uses, in
  the source tree's layout under `include/gpu_maps/` (the device sources' relative includes keep
  working); only when gpu-maps is the top-level project (bpftime's add_subdirectory build
  installs nothing of it) unless GPU_MAPS_INSTALL says otherwise;
- a CMake package (`find_package(gpu_maps)`: targets gpu_maps::emit_c, gpu_maps::stream_c,
  gpu_maps::device (an interface target for nvcc probes), and the C++ ones) and a pkg-config
  file (`gpu-maps.pc`);
- ctest: emit_golden (no GPU), no_leak (nvcc), and the GPU tests (device_forms, recwait,
  device_hash) labelled `gpu`;
- a GitHub Actions workflow: the CPU-only build (GPU_MAPS_WITH_CUDA=OFF), its install, a consumer
  of the installed emitter, and the tests without the `gpu` label;
- CHANGELOG.md; README's build, install and use sections.

## Kept if

- P1 an install of the top-level build into a scratch prefix holds the libraries (with their
  SONAME), the headers in the tree's layout, the CMake package and the .pc file;
- P2 a project outside the tree finds the install with `find_package(gpu_maps)` and builds and
  passes test/device_hash's program (nvcc, GPU) against it; another builds the wait-mode test
  with `pkg-config --cflags --libs gpu-maps` and passes its overflow case;
- P3 ctest in the top-level build: every test passes on this board;
- P4 the CPU-only build (as the workflow): builds, installs, a consumer of gpu_maps::emit_c
  builds and runs, ctest -LE gpu passes;
- P5 bpftime's build with the new submodule: the same targets build; its agent, syscall
  server, pass libraries and test binaries are byte-identical to before the change (built from
  the same tree before and after), or, if they differ, the 71 probe objects are identical and
  the suites as before.
