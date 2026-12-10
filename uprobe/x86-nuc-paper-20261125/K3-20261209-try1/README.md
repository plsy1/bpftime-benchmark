# K3-20261209-try1: kind-3 safe probe reads by the kernel's fault report, nginx cost (x86 NUC)

Session date 2026-12-09, 00:13:14 to 00:48:56 JST, exit 0. Run by `scripts/chain-K3.sh`, which also ran the smoke
session `../K3smoke-20261209`. Its output is in `scripts/chain-K3.out`.

## Design
- nginx, 16 B payload, policy M, 10 s per leg. n = 20 in two rounds: round 0 is one warm-up repetition plus 10, round 1 is 10.
- 147 rows: 7 warm-up rows plus 140 analysed. 20 pairs, none invalid.
- Plan: `plan.txt` (identical to `plans/K3.txt` on the NUC).
- Legs:
  - B: untraced nginx.
  - K+SSLSNIFF_PB_WAKEUP=32: the batched kernel.
  - Dall, Dallpc.
  - Dsigpc with the switch off (process_vm_readv).
  - Dsigpc+BPFTIME_PROBE_READ_SIGNAL=1.
  - Dsigpc+CAREFUL+SECCOMP_NOTIFY+PROBE_READ_SIGNAL.
- Predictions: `PREDICTIONS-k3.md` with `PREDICTIONS-k3.sha256` (0d0e43d4...). They were written 2026-12-08 23:31, before building or running, and verified OK. The same files are in `other-runtimes/x86-nuc-c1-20261204/kind3`.
- Analysis: `analysis.txt`, made by `scripts/analyze_k3.py rows.jsonl`. That script imports `analyze_c2.py` and `analyze_u1.py` from `../harness` (both unchanged since commit 388470e8d).
- Results and reading: `other-runtimes/x86-nuc-c1-20261204/kind3/README.md`. C1 to C4 held.
  - Signal checks / no checks: 0.9956 [0.990, 1.002].
  - Signal checks / process_vm_readv, same binary: 1.097.
  - Dsigpc switch off / Dallpc: 0.9997, equivalent by TOST at ±1.5%.

## Builds
Build records are in `rows.jsonl` (`build_sha256`). They match `builds/<name>/sha256.txt` on the NUC.
- **dall / dallpc**: Tern ladder/dall-a8888d42 @ ffd8e69b (tags atc27-submission/dall, atc27-submission/dallpc). Modes are set at run time by environment switches.
- **dsigpc**: ffd8e69b plus the patch `build-dsigpc/dsig.diff` (sha 158998f3...).
  - At build time the patch was uncommitted. It is now committed unchanged as **68aee53e** on branch ladder/dsigpc-ffd8e69b, tagged atc27-submission/dsigpc.
  - `git diff ffd8e69b 68aee53e` matches dsig.diff once index lines are ignored.
  - `build-dsigpc/` holds the text records: source-state.txt (it shows the dirty `runtime/src/bpf_helper.cpp`), sha256.txt, toolchain.txt, cmake-options.txt and dsig.diff.
- **K**: kernel sslsniff (s4 counting loader). Container image sha256:a12d5400... (`log/image-id.txt`).
- `harness-at-K3/` holds the harness files in use during this session. The later EB change edited both on the NUC, so the current `../harness` copies may differ.
  - `config-x86.json` is the build map. It is the NUC's `harness/config-x86.json.pre-cc`, a backup saved on 12-09 22:19, before the CC change.
    - It differs from `../harness/config-x86.json` as committed in 388470e8d only by the line `"Dsigpc": "/builds/dsigpc"`.
    - It was inferred from backup timestamps: pre-dsig 00:05:26, then pre-cc. No other backup exists between them.
  - `run_paper.py` is the NUC's `harness/run_paper.py.pre-eb`. It equals the version committed in 388470e8d; it was last modified 12-06 23:02 and replaced 12-10 03:00.
- `session.sh`, `analyze_c2.py` and `analyze_u1.py` equal `../harness` as committed in 388470e8d.

## Machine state
- Pinning: `log/pin-state.txt`, `log/pin-pinned.txt`, `log/pin-restored.txt`.
- Timers:
  - Paused 2026-12-09 00:05:37 and restored 00:48:57: `timers-paused-20261209k3/` (active-before.txt, RESTORE.sh, paused-at.txt, restored-at.txt).
  - `timers-restore.txt`: all 11 timers active again.
  - Only tailscale-watchdog stayed active (`log/timers.txt`).

## Not copied
Listed with sha256 and size in `NOT-COPIED.txt`:
- `cap/`: 147 per-run sniff-stderr.txt files, about 32 KB. They stay on the NUC.
- The dsigpc ELF binaries.

Harness note (12-10 freeze): "as committed" above means the harness committed before 12-10. In this commit
../harness/run_paper.py became the EB version; the version this session ran is ../harness/run_paper.py.pre-eb
(sha256 7962a972ec5ad94aca7f01f746e76fa5467d8cbfe2a7ec58353f1da77984b3af).
