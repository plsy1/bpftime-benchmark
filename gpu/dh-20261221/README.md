# The device hash map for nvcc hosts (2026-12-21)

Rules: [RULES-dh.md](RULES-dh.md) (written before the change). gpu-maps 1f19dcd -> 5c8bbea.

**Kept by the rule as written. Decision: kept (user 12-21: "保留并推送").**

## What is added (device/gpu_maps.cuh)

| function | what it does |
|---|---|
| `make_hash_geom(base, max_entries, shards)` | the numbers a lookup needs (from `bpftime_devhash::layout_for`), made once on the host or the device |
| `hash_slot(geom, key)` | the calling thread's address of key's value, as the emitter's `hash_lookup`: the home slot's header, one relaxed load; live with key: the thread's (SM group, lane) shard of a row below r, the row's single word from r on; empty: 0; anything else: the device functions' walk |
| `hash_insert(geom, key, value)` | the device functions' BPF_NOEXIST insert (the value added into the caller's shard): 0, -17, -7, -1 |
| `hash_add(geom, key, v)` | the counting pattern: lookup; absent: insert with v; -17: lookup again; then add v |

gpu_maps.cuh includes devhash/devhash.cu (its symbols stay in devhash_impl). The device sources
are not changed.

## Checks

| | result |
|---|---|
| H1 `test/device_hash` (built as is and with `-maxrregcount=24`; maps of 64 and 2,000 entries) | PASS in both builds (`out/device_hash.log`) |
| (a) `hash_slot` against the emitter's PTX, same thread, 16 x 64 threads | 64 entries: 106,496 lookups (32 keys in sharded rows; absent keys: 48 with an empty home slot, 24 with a taken one), 0 differ; 2,000 entries: 3,080,192 lookups (512 keys in sharded rows, 488 in single rows; absent: 1,507 empty home, 501 taken), 0 differ; no present key 0, no absent key non-zero |
| (b) `hash_add`, 64 x 256 threads x 4 adds over max_entries / 2 keys | every call 0; the mirror after a delivery holds every key with exactly its adds (32 and 1,000 keys) |
| (c) a full map, 1.5 x max_entries keys added once each | exactly max_entries inserts (64; 2,000), the rest -7 (32; 1,000); the mirror holds the inserted keys with value 1; the E2BIG loss count equals the -7 returns, live slots max_entries |
| H2 regenerated `*_ptx.h` | 5 of 5 byte-identical (`out/regen.txt`) |
| H3 NVBit tools (bsx, mtx, icx, gm_smoke) against 1f19dcd's | every function present before identical, same registers, stack and local memory; 22 new functions each (the hash map's device functions, kept by NVBit's build of every device function) (`out/sass-compare.txt`) |
| H4 no_leak, recwait (control CAUGHT), device_forms, emit_golden | all PASS |

One check of (c) was wrong at first, not the code: it expected the refused-slot status word to
equal the -7 returns, but a key that finds the map already full returns -7 without claiming a
slot (64 entries: 32 -7 returns, 0 refused slots; 2,000: 1,000 and 162). The test now checks
the E2BIG loss count, which every -7 increments.

bpftime does not include `device/gpu_maps.cuh`, and the PTX headers are unchanged: nothing it
builds changed.

## Against the rules

| | result |
|---|---|
| H1-H4 | met |
| prediction: met; one header load per lookup, as the emitter's | met (the same text path: a hit is one load and the address arithmetic) |
