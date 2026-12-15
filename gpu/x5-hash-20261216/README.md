# X5 (narrow): the device hash map (1533) mirror and copy-making in the layer (2026-12-16)

Plan: `gpu/extract-plan-20261214/PLAN.md`, step X5, cut chosen by the user ("按窄的做", 12-15):
the mirror and the device part of a copy move into `gpu_maps/`; the claim, seal, writer slots,
phase 0 (CPU table) and cross-process coordination stay in bpftime. Rules: `RULES-x5.md`
(written before the runs; amendment A1 after the first check run).

bpftime (`proto/map-model-70f7bc1f`): 852df4fa1 (the move), 5442de08b (fix: install bpftime as
the layer's host before a copy's device part). Frozen build: `builds/x5f-5442de08b`.

## What moved

- `gpu_maps/store/hash_store.{hpp,cpp}` (new): `mirror_view` and the mirror methods
  (find, live header, takeover image, seed, reset, apply delivery, live rows, apply rows, the
  delivery's count-read hook, finish delivery), `devhash_image`, the test hook enum.
- `gpu_maps/deliver/model_deliver.{hpp,cpp}`: `make_hash_block` (shards, block layout, allocate,
  upload, seed the mirror on a first copy, register for delivery; frees and resets on failure),
  `mirror_hash_target` for single-process hosts (always holds its claim).
- `gpu_maps/capi`: hash lookup/update emitters and the device functions' PTX (no CUDA);
  `gpu_maps_c_hash_open` / `_entries` / `_status` (stream library).
- bpftime: the map object forwards to `mirror()`; `make_device_hash_copy` keeps claim, image,
  cache, copy hook and roll-back, then calls `make_hash_block` with `bpftime_hash_target`.

## Checks

| Check | Result |
|---|---|
| C1 moved code (`scripts/c1_x5.py`) | 12 functions, 11 identical; the live-header check differs only by the PHASE test kept in bpftime's forwarder. `check_devhash_orders.sh`: OK |
| First check run (build x5-852df4fa1, `out/out-x5-first.log`) | PTX 71/71 identical, but `[gpu-devhash-*]` 15 of 81 failed and tg's SYNCS_COVERED read 0: the layer's registration was reached past the wrapper that installed bpftime as host. Fixed in 5442de08b; everything below is on the fix |
| C2 GPU code | 71 objects' patched PTX (+ snapshot kernels) byte-identical to X0's B2 dumps: 71 files, 0 differ |
| C3 suites | record stream 27/27, other GPU 81/81, no-device 1/1, nv_attach 127/128 (only `test_ptx_failure`, as before) |
| C4 values (mo1533, lud and llama tg) | key/value dump md5 equal to p1 (lud 20890546, tg 3bea53f2); status words equal (tg: SYNCS_COVERED 2580 = AT_EXIT 2580, LAUNCHES_AFTER 0; EXIT_DELIVERY 1 both) |
| C5 timing (`timing.txt`) | see below: holds |
| C6 Neutrino (`out/neutrino-count_hash.json`) | key = SM id, +1 per warp leader at rope_norm's exit (llama tg): 5 keys (max key 6, at most 8), values sum 90,816 = warps x launches, 273 deliveries, exit delivery 1 |

C5 (X4's rule: X5 minus the slower of two p1 controls, against resolution; a cell missing one
pass gets a third pass):

| Cell | pass 1 | pass 2 | pass 3 |
|---|---|---|---|
| lud, ms/run | +0.018 vs 0.017: miss | +0.028 vs 0.072: holds | -0.028 vs 0.018: holds |
| llama tg, us/token | -12.3 vs 9.4: holds | -99.7 vs 41.1: holds | - |

Absolute: lud 73.05-73.16 ms/run (p1 73.04-73.13), tg 16,102-16,104 us/token (p1 16,105-16,204).

## Neutrino side (`patches/`)

A "hash" map type: the patcher converts the u64 key to b32, calls the layer's insert
(BPF_NOEXIST, value 0) and lookup, and adds with the layer's slot add; the shim opens the map
from `NEUTRINO_GPUMAPS_HASH=<max_entries>`, writes `hash base shards max` to the descriptor and
reports entries and status at exit. The first try faulted (illegal address): the insert takes
the value's address, as an eBPF update does, and was given the literal 0; fixed by a zeroed
`.local` slot. The probe is TOML (`scripts/count_hash.toml`), as X4's counters.

## Decision

Kept (user 12-16: "保留并推送").
