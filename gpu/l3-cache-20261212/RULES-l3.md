# L3: compiled patched modules cached on disk across starts (2026-12-12)

Written before the build and every run of this step. User 12-12: "开始 L3"; asked whether the
cache is on by default: "默认开启" (on by default, as the CUDA driver's own `~/.nv/ComputeCache`).
PLAN (`gpu/opt-plan-20261207`) P17 / L3: at every start the agent compiles the patched module
again (FAISS k-selection: 5.4 MB of PTX, 68 s of a 71-74 s start on L2). The in-process cache
(`ptx_pool`) lives only as long as the process.

## The change (bpftime, on L2 = 4651aa0b3 / 13dcf3b61)

A new unit `nv_module_cache` (no CUDA in it) and its use in `fatbin_record::compile_ptxs`:
- **Where:** `BPFTIME_CUDA_MODULE_CACHE_DIR`, else `$XDG_CACHE_HOME/bpftime/cuda-modules`, else
  `$HOME/.cache/bpftime/cuda-modules`. `BPFTIME_CUDA_MODULE_CACHE=0` turns it off. At most
  `BPFTIME_CUDA_MODULE_CACHE_MAX_MB` (default 1024) of entries; a store that would pass it is
  skipped (no eviction).
- **Key:** sha256 over a format tag, the PTX exactly as compiled (after the target rewrite), the
  SM architecture, every compile option, the compiler's version, and the compiler library's
  path, size and modification time. Anything that changes the generated code is in the key.
- **Entry:** `<key>.cubin`: a magic, the payload size, the payload's sha256, the payload.
- **Read only what this user wrote:** the directory must be a directory (not a link) owned by
  the effective user and not group- or other-writable, else the cache is off for the process
  (one warning). An entry is used only if it is a regular file (opened with `O_NOFOLLOW`) owned
  by the user, not group- or other-writable, with the expected size, magic and sha256; anything
  else is ignored and the module compiled.
- **Write:** a new file in the directory (`O_EXCL`, mode 0600), then `rename` onto the entry, so
  a reader sees a whole entry or none. A missing directory is created (mode 0700).
- **Fail open:** no cache error throws out of the cache functions; on any failure the module is
  compiled as before. The PTX override (measurement aid) bypasses the cache, read and write.
- Order: in-process `ptx_pool`, then the disk cache, then the compiler; a compiled or read module
  goes into both caches.
- `CLAUDE.md`: the "Effects On The Application" rule names this cache as the one file the agent
  leaves by default; a rule line for the cache's checks.

## Checks

- **G1 (tests):** new unit tests for `nv_module_cache` (round trip; a corrupted payload, a
  group-writable entry, a symlinked entry, a wrong size, a directory owned by nobody's rule all
  ignored; off switch; the size cap; the key changes with each of its parts). Suites as L2:
  record stream 25/25, other GPU suites 81/81 plus `[cuda-no-device]` 1/1,
  `bpftime_nv_attach_tests` with only `[ptx-failure]` failing.
- **G2 (same machine code):** for fsel and fivf (`mo1532`): a cold start with an empty cache
  directory A, a cold start with another empty directory B, then a warm start with A. The two
  cold entries must be byte-identical (the compile is deterministic), and the warm start must
  log a cache hit and compile nothing. Then the warm start runs what a cold start compiles, so
  the timed regions are not rerun.
- **G3 (the target, untimed):** client time of fsel and fivf, cold and warm, in the harness's
  lazy mode and under eager loading; valid, counts as 12-03.
- **G4 (failure cases, untimed, fivf):** an entry with one payload byte flipped (ignored,
  compiled, rewritten); the cache directory made mode 0777 (cache off for the process, compiled,
  warning); `BPFTIME_CUDA_MODULE_CACHE=0` (compiled, nothing written). Each run valid, counts as
  12-03.
- **G5 (patching unchanged):** the 71 probe objects dump byte for byte as on L2 (the dump is
  written before the cache lookup).

## Predictions (for honesty, not a rule)

- G2: the cold entries are identical; the warm start compiles nothing.
- G3: fsel warm start about 3-5 s (L2: 71.4 s lazy, 74.0 s eager); fivf warm a little under its
  cold time (its compile is 1 s); the cold starts as L2 plus a few ms of hashing and writing.
- G4: all three runs valid and probed.
- G5 holds for all 71 objects.

## Addendum 1 (12-12, after G1-G5; untimed)

- **Override bypass:** the rule above says the PTX override bypasses the cache; no check covered
  it. One fivf start on L3 with the warm `cache/fivf-A` and an override (the L3 dump plus one
  trailing comment line, `ovr-bypass/`): expected one "PTX override", one compile, no cache hit,
  no store, the 1532 count as 12-03, the directory's entry unchanged. The harness marks the unit
  INVALID (an override on a non-CUTLASS cell); it is read by hand.
- The size of one dump pass's entries (`xdg-dumps`) is measured for the README.
