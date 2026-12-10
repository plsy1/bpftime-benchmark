# K3-20261209-try1/logs: build log of build dsigpc

Added 2026-12-10 by the local freeze (completeness sweep, gap 2). Copied with `cp -p` from the NUC run tree:

- `build-dsigpc/` <- `paper-20261124/logs/build-dsigpc/` (build.log, configure.log, cmake-options.txt,
  source-state.txt, toolchain.txt, started-at.txt, finished-at.txt)
- `build-dsigpc.out` <- `paper-20261124/logs/build-dsigpc.out` (driver output, "built dsigpc")

## What it is
The configure and ninja log of build **dsigpc**, made 2026-12-09 00:03:43 to 00:04:23 JST, about ten minutes
before this session started (00:13:14). Every fault-report number in the paper uses this build: K3 here,
the BM3 sessions, and the VM sig session (`other-runtimes/x86-nuc-c1-20261204/vm-sig-20261209`).

- Source: ffd8e69b plus the then-uncommitted patch `../build-dsigpc/dsig.diff` (source-state.txt shows the dirty
  `runtime/src/bpf_helper.cpp`). The patch is now committed unchanged as 68aee53e on branch
  ladder/dsigpc-ffd8e69b, tagged atc27-submission/dsigpc.
- The build ran in the NUC worktree directory `bpftime-paper/dsec-6b6b247e` (build dir `build-paper-dsigpc`).
  The directory name is historical; the checked-out commit is the one in source-state.txt (ffd8e69b on
  ladder/dall-a8888d42). The same worktree built dallpcL64 (`../../LY-20261209/logs/build-dallpcL64`).
- The log has no `error:` or `FAILED` lines; the build finished (`build-dsigpc.out`).
- `cmake-options.txt`, `source-state.txt` and `toolchain.txt` are byte-identical to the copies in
  `../build-dsigpc/` (those come from `builds/dsigpc/`).
- The resulting binaries are not copied (ELF, see `../NOT-COPIED.txt`); their hashes are in
  `../build-dsigpc/sha256.txt` and in `rows.jsonl` (`build_sha256`).

Nothing from these two source paths was left out. Hashes are appended to `../SHA256SUMS`.
