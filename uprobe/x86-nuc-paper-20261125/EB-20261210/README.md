# EB-20261210: bare-metal endbr64 single step vs emulation (x86 NUC, 2026-12-10)

What: on the NUC's stock Debian kernel (6.12.113+deb13-amd64, IBT enabled, no reboot), how much of userspace eBPF's
per-event saving over the batched kernel uprobe path (H = x(Kb0) - x(L3port)) is the kernel single-stepping the probed
`endbr64` at SSL_read/SSL_write. The switch is the out-of-tree module `endbr_emu` (source in `endbr_emu/`): a kretprobe
on `arch_uprobe_analyze_insn` that, with `enable=1`, rewrites a probed `f3 0f 1e fa` to the kernel's own 0x90-NOP
emulation at attach time. The module stayed resident for every leg; the harness set `enable` per K leg (ENDBR_EMU=0/1).

Session: chain `chain-EB.sh` (v2) started 2026-12-10 03:02 JST, done 04:25:35, RC=0. Main session EB-20261210-0302:
nginx + wrk, policy M, 16 B, 10 s, n = 20 rotated paired runs (round 0: 1 warm-up + 10, round 1: 10), 10 legs, 200
rows, 0 invalid. Preregistered: `EB-PREDICTIONS.md` and `analyze_eb.py` hashed 03:00:34 in `EB.sha256` before any
run (the amendment line at 03:02:51 records only chain v1 -> v2; predictions and analysis unchanged).

Result (`EB-RESULTS-20261210.md`, `logs/20261210-0302/analysis.txt`): Delta = x(Kb0) - x(Kb1) = 1.127 [1.104, 1.151]
us/event; H = 1.906 [1.873, 1.938]; share Delta/H = 0.592, Fieller 95% [0.580, 0.603] (paper: "59% (95% CI 58-60%)",
replaces the earlier estimate 71%; wording rule allows "most"). tau = 0.823 (microbenchmark overstates).

## Builds

| leg | build (builds/<name>/source-state.txt) | commit | local tag |
|---|---|---|---|
| B | untraced nginx | - | - |
| Kb0/Kb1 (K+SSLSNIFF_PB_WAKEUP=32+ENDBR_EMU=0/1), K0/K1 (K+ENDBR_EMU=0/1) | kernel sslsniff (libbpf loader) on the stock kernel + endbr_emu | - | - |
| L3port | l3port | 8ac1ec70 (ladder/l3port-4708f409) | atc27-submission/l3port |
| Dall | dall | ffd8e69b (ladder/dall-a8888d42) | atc27-submission/dall |
| Dallpc, DallpcCS (Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1) | dallpc | ffd8e69b (ladder/dall-a8888d42) | atc27-submission/dallpc |
| Olpc | olatestpc | 70f7bc1f (ladder/olatest-70f7bc1f) | atc27-submission/olatestpc |

The fault-report build dsigpc (68aee53e on ladder/dsigpc-ffd8e69b = ffd8e69b + dsig.diff) is not used in this session.
Harness: `run_paper.py` with the EB patch (`run_paper.diff`; the patched file is `run_paper.py.proposed`, sha256
d16f2056..., identical to the harness file hashed in `logs/20261210-0302/hashes.txt`; the last committed
`../harness/run_paper.py` predates this patch, the working-tree copy being frozen alongside has the same sha256). nginx image bpftime-ssl-nginx:x86-20261026 (libssl sha256 a40e7b67...,
checked by the chain).

## Layout

- `EB-PREDICTIONS.md`, `EB.sha256` (predictions + analysis + plans + chain hash, with amendment), `analyze_eb.py`,
  `EB-RESULTS-20261210.md` (session summary), `plan-endbr64-baremetal-20261210-zh.md` (plan, Chinese),
  `review-plan-20261210.json` (independent review of the plan/chain before the run, Chinese).
- Plans: `EB.txt` (main), `EBsmoke.txt`, `EBaudit0.txt` / `EBaudit1.txt` (untimed audit legs with a host bpftrace on
  the single-step / emulation paths); `lpt-smoke.sh` (bare-metal correctness smoke).
- Chain: `chain-EB.sh` (v2, ran), `chain-EB.sh.v1` (aborted at 03:01 at insmod: sysctl not on PATH under nohup,
  dmesg ring buffer full), `chain-EB.out`, `chain-EB.pid`.
- `logs/20261210-0302/`: chain events, gate outputs (`lpt-smoke.txt`, `audit-pre.txt`, `smoke-gate.txt`,
  `audit-post.txt`), `analysis.txt`, `hashes.txt`, sysctl orig/during/after (temporary panic_on_oops etc.),
  `timers-restore.txt`, `klog-new.filtered.txt` (module load/unload lines; no WARNING/BUG/Oops/control protection),
  per-session console outputs. `logs/20261210-0301/`: the aborted v1 attempt (no measurement).
- Harness session dirs (rows.jsonl, console.log, plan.txt, log/ with pin-state, pin-pinned, pin-restored, timers,
  check-before/after, freq-log, kernel.txt): `EB-20261210-0302/` (main), `EBsmoke-20261210-0302/`,
  `EBaudit0-`, `EBaudit1-`, `EBaudit0post-`, `EBaudit1post-20261210-0302/` (audit dirs also hold audit-bpftrace.txt).
- `timers-paused-20261210-0302eb/` (and `-0301eb/` for the aborted attempt): timers active before, paused-at,
  restored-at, RESTORE.sh.
- `endbr_emu/`: module source `kmod/endbr_emu.c` (v2, used; `.v1` first version), `kmod/Kbuild`, correctness program
  `test/lpt.c` (+ `.v1`), the refused kpatch attempt (`patch/endbr-emulate-lp.patch`, `build.log`: kpatch-build refuses
  CONFIG_X86_KERNEL_IBT), `README.md` of the work dir (module design, load parameters, VM validation summary),
  `review-20261210.json` (two independent module reviews, Chinese). The built `.ko` is not copied; its sha256
  361de43a... is in `EB.sha256`.
- `vm-validation/`: the five QEMU/KVM validation rounds t1-t5 of endbr_emu on the same stock kernel binary, before the
  bare-metal run: `vm-run-stock.sh`, guest scripts `lp-test.sh`, `lp-test2..5.sh`, `init.c` (initramfs init source),
  `out/t1..t5/` (run.log, console, boot, vCPU pinning, qemu exit), plan `plan-endbr64-vm-20261210-zh.md`. KVM on the
  6.12 host does not expose CET, so IBT was exercised only on bare metal. (`vm-run-stock.sh` passes
  init=$V/guest/init.sh, but init.c ignores it and execs /home/y/src/vmkernel/guest/init.sh (sha256 e1ed693f...),
  archived byte-identical at ../../../other-runtimes/x86-nuc-c1-20261204/fair-kernel-vm/guest/init.sh.)

## Not copied

See `NOT-COPIED.txt` (sha256, bytes, source path, reason): cap/ capture dirs of the six harness sessions (stay on the
NUC), net-before/after/diff files and the full pre-chain dmesg (network interface records; `chain-events.txt` records
"network unchanged"), the unfiltered klog, built binaries (`endbr_emu.ko`, `.o`, `lpt`, initramfs image and its
modules, libssl.so), kbuild byproducts, and the Debian 6.12.113-1 kernel source package and extracted tree.
`SHA256SUMS` covers every copied file.
