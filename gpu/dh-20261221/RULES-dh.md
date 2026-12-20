# RULES-dh: the device hash map for nvcc hosts (2026-12-21)

User 12-21: "给 gpu_maps.cuh 加上哈希表的写法". Base: gpu-maps 1f19dcd.

## What is added (device/gpu_maps.cuh)

- `hash_geom`: the numbers a lookup needs (base, max_entries, shards, the directory's,
  rows' and single words' offsets, r, log2 of the slots), from `bpftime_devhash::layout_for`,
  made once (host or device);
- `hash_slot(geom, key)`: the calling thread's address of key's value, as the emitter's
  `hash_lookup` without the patch-time `.const` word: the home slot's header, one relaxed
  load; live K: the thread's (SM, lane) shard of the row below r, the row's single word at r
  and above; empty: 0; anything else: the device functions' walk (`__bpftime_devhash_lookup`);
- `hash_insert(geom, key, value)`: `__bpftime_devhash_insert` with BPF_NOEXIST (the value
  added into the caller's shard): 0, -17 EEXIST, -7 E2BIG;
- `hash_add(geom, key, v)`: the counting pattern (lookup; absent: insert with v; EEXIST:
  lookup again; then add v to the slot).

gpu_maps.cuh includes devhash/devhash.cu (its symbols stay in devhash_impl). No change to
the device sources: their PTX stays as it is.

## Kept if

- H1 a new test (test/device_hash, nvcc, linked with the C libraries, also built with
  -maxrregcount=24 as NVBit's cap): (a) every thread's `hash_slot` equals the emitter's
  `gpu_maps_c_hash_lookup` PTX (inline asm, the same module) for present keys in sharded and
  single rows, absent keys whose home slot is empty, and keys whose home slot holds another
  key (the walk); (b) `hash_add` from many threads over K keys, then the host mirror
  (`gpu_maps_c_hash_entries` after a delivery) holds exactly the expected count per key;
  (c) more distinct keys than max_entries: max_entries keys live, the rest refused
  (E2BIG), and the sum of the live keys' values equals the inserted adds of those keys.
  Two maps: max_entries 64 (every row sharded) and 2,000 (r = 512, single rows above).
- H2 the regenerated `*_ptx.h` byte-identical; H3 NVBit tools (bsx, mtx, icx, gm_smoke): every
  function present before has identical machine code and resources (the new functions are
  extra); H4 no_leak, recwait (control CAUGHT), device_forms, emit_golden pass.

Prediction: H1-H4 met; the shared fast path costs one header load per lookup, as the
emitter's.
