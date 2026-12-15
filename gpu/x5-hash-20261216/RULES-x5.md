# X5 (narrow): the device hash map's mirror and copy-making in the layer (2026-12-15)

Plan gpu/extract-plan-20261214, step X5, narrowed by the user 12-15 ("按窄的做"): the cross-process
coordination (the claim on the segment file's lock bytes, the 256 writer slots, holder liveness,
fork handlers, the seal against phase-0 CPU writers, the takeover choice) and phase 0 stay in
bpftime as bpftime's own multi-process feature. Written before any code of this step and any run.
Layer at 0b1abe8fa (X4).

## What moves

- store: the mirror (headers, values, status words; max_entries, slots, log_slots) as a view, with
  its operations moved verbatim from `nv_gpu_device_hash_map.cpp`: mirror_find,
  mirror_live_header (without the PHASE check, which stays in bpftime's forwarder), takeover_image,
  seed_mirror, reset_mirror, apply_delivery, mirror_live_rows, apply_rows, finish_delivery,
  delivery_count_read_hook; `devhash_image`. The four test hook points the mirror calls go through
  a hook the layer exposes (bpftime forwards its own to it).
- deliver: the device part of a copy (`block_of`, `device_shards`, allocate, upload, seed the
  mirror for a first copy, register for delivery; on a failure it frees its block and stream and
  empties a seeded mirror, and returns 0) as `make_hash_block`; and a single-process
  `hash_target` over a mirror (`mirror_hash_target`: claim always held) for hosts without
  bpftime's claim.
- bpftime keeps `make_device_hash_copy` (claim, image, the copies cache, the test hook after the
  claim, unseal / release_claim on failure, PHASE 2) and calls `make_hash_block` for the device
  part; its object forwards the mirror operations; every public method and test accessor stays.
- C library: a hash map in a host's process (empty image, one owner) and its contents; emitter
  entries for hash_lookup / hash_update.

## Checks (any miss: not kept, cause found first)

- C1 moved-lines diff (bodies unchanged but for call targets; the PHASE check's move and the
  device part's split stated).
- C2 the 71 objects' patched PTX byte-identical to X0; `check_devhash_orders.sh` passes on the new
  build (the four bpftime_devhash_* functions are not moved).
- C3 suites as X4 (their 1533 cases include the seal with writers in flight, a dead sealer's
  recovery, takeover and claim loss).
- C4 values: mo1533 on lud and tg: contents and deterministic status words equal to the control.
- C5 timed: mo1533 on lud and tg, X5 against the control (P1) run twice per pass, two passes,
  third-pass tie-break as X4. Phase-0 CPU writes have no timed cell and do not change in this step
  (the writer path is not moved).
- C6 Neutrino: a hash key-count tool on rope_norm tg (key = SM id, add 1 per warp leader): values
  sum to warps x launches (90,816 at REPS 1), at most 8 keys, EXIT_DELIVERY 1.

## Amendment A1 (12-16, after a first check run; before the rerun and any timing)

- The first check run (build x5-852df4fa1): PTX 71/71 identical, but `[gpu-devhash-*]` 15 of 81 cases
  failed and mo1533's SYNCS_COVERED read 0 and LAUNCHES_AFTER_LAST_SYNC UINT64_MAX (the layer's
  default): bpftime's `make_device_hash_copy` now reaches the layer's registration directly, past the
  wrapper that installed bpftime as the host. Fixed (5442de08b: install the host first); suites
  81/81 on the fix. All checks are rerun on the fixed build (x5f-5442de08b).
- C5 runner: `x5/run_cum_r1.sh` timed, items {ludi, tg} x mo1533 x {x5f, p1, p1b}; analysis
  `x5/analyze_x5t.py` (X4's rule).
- C6: `x5/c6/count_hash.toml` (TOML, as X4's counters), max_entries 64, `x5/c6/run_c6.sh`.
