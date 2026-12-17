# bpftime's gpu_maps submodule moved to gpu-maps 11c8e67 (2026-12-17)

bpftime f249f582e moves the submodule `gpu_maps/` from gpu-maps ae5b627 to 11c8e67 (CUDA C device
forms for probes compiled by nvcc, `gpu_maps_c_record_geom`, nvcc-clean device sources whose
shipped PTX is unchanged; results gpu/nvbit-20261217).

- The 71 reference objects' patched PTX on the frozen build `gm2-wip`: identical to `sub-wip`
  (053d82a56, gpu-maps ae5b627), 71 of 71.
- Suites: record stream 27/27, other GPU 81/81, no device 1/1, nv_attach 130 of 131 (the known
  `[ptx-failure]` case), as before.
- No timing: the patched code and the layer's libraries' behaviour for bpftime are unchanged.

`build_check.sh` (the build, freeze, dumps and suites), `out-build-check.log`.
