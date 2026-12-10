# E5-harm: wrong identity records in real launchers (x86 NUC, 2026-12-08)

Mirror of `/home/y/src/bpftime-x86-runs/paper-20261124/e5/harm` (frozen locally 2026-12-10). Results and reading:
`results/E5harm-20261208.SUMMARY.md`; table `results/E5harm-20261208.summary.txt`; rows `results/E5harm-20261208.jsonl`
(84 items, started 2026-12-08 22:35:35 to 22:41:29 JST), runner log `results/E5harm-20261208.log`.

- Predictions: `PREDICTIONS-harm.md` + `PREDICTIONS-harm.sha256` (78f623c3..., fixed before any run incl. smoke).
- Code: `run_harm.py` (runner), `compare_harm.py` (pairing of uprobe records with kernel tracepoints by arguments),
  `analyze_harm.py`; `results/E5harm-20261208.code-sha256` (runner/comparer as run; matches the copies here).
  Probes/loader sources: `src/harm_k.bpf.c`, `src/harm_u.bpf.c`, `src/hrtool.c`, `src/harm.h`, `src/build.sh`,
  `src/toolchain.txt`, `src/sha256.txt`. Workload programs: `w/spawn.py` (Python subprocess/fork), `w/Spawn.java`
  (+ `Spawn.class`, Java ProcessBuilder from two named threads); M (make -j4 of libbpf) and B (bash loop) are inline in
  `run_harm.py`.
- Smoke runs: `results/smoke1.jsonl`, `results/smoke2.jsonl`, `runs/smoke1`, `runs/smoke2`.
- Per-item raw data: `runs/<session>/<W>-<leg>-r<run>/` (rows.jsonl, loader logs, workload.log); the raw
  `truth.dump` / `probe.dump` files are stored xz -9 compressed (`*.dump.xz`); original sha256 and size of each in
  `COMPRESSED-DUMPS.txt` (each verified: `xz -dc | sha256sum` equals the original).

Builds (binaries in /home/y/src/bpftime-x86-runs/paper-20261124/builds, not committed; commits tagged locally as
`atc27-submission/<build>`):
- Kc: kernel uprobes (no bpftime build).
- Ol = `olatest`: upstream bpftime 70f7bc1f (branch ladder/olatest-70f7bc1f).
- Dallpc (+BPFTIME_CAREFUL=1, +BPFTIME_SECCOMP_NOTIFY=1, +BPFTIME_DIAG_EXACT=1) = `dallpc`: ffd8e69b
  (branch ladder/dall-a8888d42).
- Dviewpc (+BPFTIME_CAREFUL=1 +BPFTIME_VIEW=1) = `dviewpc`: 3499d664 (branch ladder/dview-6b6b247e); tern_viewd from the
  same commit.

No CPU pinning or timer pause belongs to this session (identity correctness only, no timing claim); no pin-state or
timers record exists for it on the NUC.

Not copied (listed with sha256 and size in `NOT-COPIED.txt`): ELF binary `src/hrtool`, BPF objects `src/*.bpf.o`
(hashes also in `src/sha256.txt`), Python `__pycache__`.
