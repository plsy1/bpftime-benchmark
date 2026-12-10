# E5-harm R: runc and a Go launcher (x86 NUC, 2026-12-09)

Mirror of `/home/y/src/bpftime-x86-runs/paper-20261124/e5/harmR` (frozen locally 2026-12-10). Results and reading:
`results/R-20261209.SUMMARY.md`; analysis `results/R-20261209.analysis.txt` (from `analyze_R.py`); rows
`results/R-20261209.jsonl` (36 items, started 2026-12-09 22:07:46 to 22:09:39 JST); console `results/R-20261209.console`.

- Predictions: `PREDICTIONS-R.md` + `PREDICTIONS-R.sha256` (eef946ba..., the version with the post-smoke1 addendum,
  re-hashed before the full run; the pre-addendum hash f24430ee... is quoted in the SUMMARY).
- Code: `run_harm.py` (derived from ../harm; adds workloads R and G, level-1 ancestor cgroup filter), `compare_harm.py`,
  `analyze_harm.py`, `analyze_R.py`. Sources: `src/harm_k.bpf.c`, `src/harm_u.bpf.c`, `src/hrtool.c`, `src/harm.h`,
  `src/build.sh`, `src/toolchain.txt` (clang 19, gcc 14, javac 21, go 1.24.4, runc 1.1.15), `src/sha256.txt`.
  Workload programs: `w/runc.sh` + `w/config.tmpl.json` (30 runc container starts per item, loopback-only netns),
  `w/true.c` (the container's /true), `w/gospawn.go` (cgo Go launcher); `w/spawn.py`, `w/Spawn.java`/`.class` are
  carried over from ../harm and unused by R/G.
- Smoke run: `results/smoke1.jsonl`, `runs/smoke1`.
- Per-item raw data: `runs/<session>/<W>-<leg>-r<run>/`; raw `truth.dump` / `probe.dump` stored xz -9 compressed
  (`*.dump.xz`), original sha256 and size in `COMPRESSED-DUMPS.txt` (each verified).

Builds (binaries in /home/y/src/bpftime-x86-runs/paper-20261124/builds, not committed; commits tagged locally as
`atc27-submission/<build>`): Kc kernel uprobes; Ol = `olatest` (upstream 70f7bc1f); Dallpc and its
CAREFUL / CAREFUL+SECCOMP_NOTIFY / DIAG_EXACT legs = `dallpc` (ffd8e69b, branch ladder/dall-a8888d42).

No CPU pinning or timer pause belongs to this session (identity correctness only); no pin-state or timers record
exists for it on the NUC.

Not copied (in `NOT-COPIED.txt` with sha256 and size): `results/net-before.txt` (host network interfaces/addresses,
the before/after network check is stated in the SUMMARY), ELF binaries `src/hrtool`, `w/gospawn`, `w/rootfs/true`
(hashes also in `src/sha256.txt`), BPF objects `src/*.bpf.o`.
