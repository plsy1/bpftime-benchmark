# bpftime with gpu_maps as a submodule (2026-12-17)

User 12-16 ("bpftime 改用 gpu-maps"). bpftime 053d82a56 replaces the in-tree `gpu_maps/` with the
submodule plsy1/gpu-maps at ae5b627 (the same sources; only the build file differs: it sets
`GPU_MAPS_WITH_CUDA`, which bpftime takes from `BPFTIME_ENABLE_CUDA_ATTACH`). Untimed: the code
and the compile flags are the same.

- Compile flags of the five layer targets before and after: identical but for the CUDA include
  path spelled /usr/local/cuda instead of /usr/local/cuda-13.2 (the same directory) and the stream
  library linking the driver stub directly instead of an rpath to the stub directory.
- The 71 reference objects' patched PTX on the frozen build `sub-wip`: identical to `inl-wip`
  (03e23ea7a), 71 of 71.
- Suites: record stream 27/27, GPU 81/81, no-device 1/1, nv_attach 130 of 131 (the known
  `[ptx-failure]`).
- The standalone repository's own libraries ran block_sched under Neutrino (12-16): rope_norm and
  mul_mat_vec_q delivered every record.
