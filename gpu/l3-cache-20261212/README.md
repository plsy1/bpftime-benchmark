# L3: compiled patched modules cached on disk across starts (2026-12-12)

PLAN step L3 (`gpu/opt-plan-20261207`, problem P17). User 12-12: "开始 L3"; the cache is on by
default ("默认开启", asked before building). Rules written before the build and every run:
`RULES-l3.md`.

## Outcome

| start (untimed, one process each) | cold: empty cache | warm: entry present |
|---|---:|---:|
| FAISS k-selection, lazy (the harness's mode) | 72.0 / 71.8 s | 3.3 s |
| FAISS k-selection, eager | 74.6 s | 5.1 s |
| FAISS IVF, lazy | 3.8 / 3.8 s | 2.7 s |
| FAISS IVF, eager | 5.6 s | 4.5 s |

- A warm start compiles nothing and reads one entry; a cold start compiles once and stores one.
  Every run valid, 1532 counts as 12-03 (k-selection 4,456,448, IVF 54,525,952).
- **Same machine code warm and cold:** two cold starts with separate empty directories wrote
  byte-identical entries (k-selection 4,789,640 bytes, IVF 151,560), and the eager cold start the
  same bytes again. The compile is deterministic, so a warm start runs exactly what a cold start
  compiles, and the timed regions were not rerun.
- bpftime 284a6c96b on `proto/map-model-70f7bc1f`; frozen build `builds/l3-284a6c96b` (agent
  29a9d086, server 4c4d89f0; pass libraries the same files as L1's and L2's).

## The change (284a6c96b)

- New unit `nv_module_cache` (no CUDA): `config_from_env`, `key`, `lookup`, `store`.
- `fatbin_record::compile_ptxs`: the in-process `ptx_pool`, then the disk cache, then the
  compiler; a compiled module goes into both. The PTX override bypasses the cache.
- Where: `BPFTIME_CUDA_MODULE_CACHE_DIR`, else `$XDG_CACHE_HOME/bpftime/cuda-modules`, else
  `~/.cache/bpftime/cuda-modules`; `BPFTIME_CUDA_MODULE_CACHE=0` off;
  `BPFTIME_CUDA_MODULE_CACHE_MAX_MB` (default 1024) caps the entries, with no eviction.
- Key: sha256 over a format tag, the PTX as compiled, the SM architecture, every compile option,
  the compiler version and the compiler library's path, size and modification time.
- Entry: magic, payload size, the payload's sha256, payload; written as a new file (`O_EXCL`,
  0600) and renamed onto `<key>.cubin`.
- Trust: only a directory (not a link) of the effective user closed to group and others, and only
  regular files (`O_NOFOLLOW`) of the user, not group- or other-writable, whose size, magic and
  sha256 check. Anything else is ignored and the module compiled.
- `CLAUDE.md`: the "Effects On The Application" rule names the cache as the one thing the agent
  keeps on disk by default; one rule line for its checks. Detail and the variables in
  `attach/nv_attach_impl/README.md`.

## Checks

| check | result |
|---|---|
| G1: new `[module-cache]` tests (round trip; corrupted and truncated entries; group-writable entry; directory open to all; symlinked entry and directory; off switch; size cap; key parts) | 7 of 7 (50 assertions) |
| G1: record stream suites | 25 of 25 |
| G1: other GPU suites, then `[cuda-no-device]` | 81 of 81, 1 of 1 |
| G1: `bpftime_nv_attach_tests` | 121 of 122; the failure is `[ptx-failure]`, failing since before S2 (L2: 114 of 115; 7 new cases) |
| G2: cold A, cold B, warm A (k-selection, IVF) | A and B byte-identical; warm: 0 compiles, 1 cache hit |
| G3: starts, lazy and eager | table above |
| G4: an entry with one payload byte flipped (IVF) | warning "not a valid entry", compiled, stored again (the entry equals the original again) |
| G4: the cache directory mode 0777 | warning "not a directory of this user closed to others", compiled, nothing stored |
| G4: `BPFTIME_CUDA_MODULE_CACHE=0` | compiled, the directory not even created |
| G5: 71 probe objects dumped on L3 | 71 of 71 byte-identical to L2's, no patch failure |
| Addendum: the PTX override with a warm cache (IVF) | 1 override, 1 compile, no cache hit, no store, 1532 count right, the entry unchanged (`out/out-ovr-bypass.log`; the harness marks the unit INVALID only because it expects no override on this cell) |

No suite stores an entry (the suites' cache directory stayed empty), so the evidence for the
`compile_ptxs` integration is G2-G5 and the addendum; the `[module-cache]` tests cover the unit.

All runs named their cache directory under `proto/l3` (`EXTRAVX`, `XDG_CACHE_HOME`); the user's
`~/.cache` was not touched.

## Predictions against results

| prediction (`RULES-l3.md`) | result |
|---|---|
| G2: cold entries identical, warm compiles nothing | held |
| G3: k-selection warm about 3-5 s | held: 3.3 s lazy, 5.1 s eager |
| G3: IVF warm a little under cold | held: 3.8 -> 2.7 s lazy, 5.6 -> 4.5 s eager |
| G3: cold starts as L2 plus a few ms | held: k-selection 72.0 / 71.8 s (L2 71.4), IVF 3.8 s (L2 3.8) |
| G4: all three valid and probed | held |
| G5 holds | held |

## What this does not cover, and what it changes for measurement

- No eviction: a cache at its cap stores nothing new (one message per process). Entries of old
  compilers or programs stay until the directory is removed. One dump pass over the 71 probe
  objects wrote 71 entries, 83.1 MiB, so about 12 such passes fit under the 1,024 MiB default;
  any bpftime change that alters patched PTX makes every key new. Whether to add eviction is
  open.
- The key hashes the whole patched PTX, which carries values of the run (for example the 1532
  lookup's base address and thread count). On this board all 71 objects produced the same PTX
  start after start (G5), but a different configuration is a miss and a new entry.
- An entry does not record its key, and `.tmp` files left by a process killed while storing are
  neither counted against the cap nor removed.
- A run as root with the user's `HOME` leaves a root-owned directory, which turns the cache off
  (with one warning) for the user's later runs.
- **Frozen builds load the compiler library from `build-cuda`** (the agent holds its absolute
  path), like the pass libraries before 12-10. Rebuilding that library changes every frozen
  build's compiler and makes every cache key new.
- The compiler library's identity is its path, size and modification time; a library replaced
  in place with the same size and time would hit old entries.
- **Measurement rounds on L3 and later builds start warm after the first start of each probe
  object**, unless they set `BPFTIME_CUDA_MODULE_CACHE=0` or their own directory. Timed regions
  are unaffected (same machine code; compiling happens before them); start-up times depend on
  the cache's state and must say which.

## Files

- `RULES-l3.md`.
- `scripts/`: `run_l3.sh`, `run_cum_l3.sh`, `runs.sh` (G2-G4 runs), `dumps.sh`, `g23_read.py`,
  `g5_l3.py`.
- `out/`: `g23.txt` / `out-g23.log` (G2, G3), `g4.txt` / `out-g4.log` (G4), `g5-l3.txt` /
  `out-dumps-l3.log` (G5), `out-ovr-bypass.log` (addendum), `cache-entries-sha256.txt`, `g1/`.
