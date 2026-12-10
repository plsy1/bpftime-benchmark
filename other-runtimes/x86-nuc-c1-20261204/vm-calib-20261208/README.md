# VM calibration session (2026-12-08/09)

Archived copy of /home/y/src/vmkernel (calibration session). The section below is copied verbatim from /home/y/src/vmkernel/README.md.

## Calibration session (2026-12-08/09; reviewers A W2, B W2, C W3)
Predictions PREDICTIONS-calib.md (sha 1a9e93f6..., 23:27, before the run). Same VM, image, pinning; legs B, Kb0, Kb1,
K0, K1, Dall, Dallpc, Olpc; 20 rotated rounds x 10 s. chain-calib.sh; results out/calib/calib.csv, analysis.txt
(analyze-calib.py). Host pinning, timers and network restored and checked.
- P1 replication held: Dallpc/Kb1 1.0255 [1.0201, 1.0310] (12-07: 1.022), Dall/Kb1 1.111, Olpc/Kb1 0.918.
- P4 held, userspace-only contrasts transfer: Dallpc/Dall 0.923 (bare 0.910), Olpc/Dallpc 0.895 (bare 0.888); checks
  +0.58 us/event (bare 0.54).
- P2 MISSED on the wake cost: K1 - Kb1 = +2.930 us/event [CI +-0.039] (predicted 1.0-2.0; bare metal 1.07); K1/Kb1
  0.724 (in range). P3 MISSED: K0 - Kb0 = +2.197, 0.73 us below K1 - Kb1 (predicted within 0.35).
- Reading: a kernel wake costs about 2.3-3.0 us under KVM against 1.1 on bare metal. The batched kernel wakes once per
  32 events, Tern's napping consumer makes no wake under a steady stream, so the VM favours Tern by the excess / 32:
  0.037-0.060 us/event, 0.5-0.8% of Kb1's 7.69 us per event. Corrected, checked Tern / fair kernel is about 1.014-1.017
  (12-07 session) or 1.017-1.020 (this one): the 1.02x stands within about one point, not 0.3% as the reading in the
  predictions allowed for.


## Archive notes
- Same VM as ../fair-kernel-vm (2026-12-07): guest kernel 6.12.118-c1endbr (Debian linux-source-6.12 + ../fair-kernel-vm/endbr-emulate.patch, config ../fair-kernel-vm/guest-kernel.config; bzImage unchanged since 12-07, sha in NOT-COPIED.txt), QEMU/KVM with no network device, 7 vCPUs pinned to host CPUs 2,6,4,8,9,10,11 (vm-run.sh, unchanged). Host: x86 NUC (i5-1240P, Linux 6.12.113), measure lock held, CPUs 2/4/6 at 3.5 GHz and 8-11 at 2.5 GHz (pin-state-*.txt = the state before pinning, restored on exit), maintenance timers paused and restored (timers-paused-*/: active-before.txt, RESTORE.sh, restored-at.txt).
- Builds (in the VM root, binaries identical to builds/<name>/sha256.txt, checked 2026-12-10): dall and dallpc = ffd8e69b0142 (tag atc27-submission/dall, atc27-submission/dallpc), olatestpc = 70f7bc1f3363 (tag atc27-submission/olatestpc); builds/<name>/ holds source-state.txt, cmake-options.txt, toolchain.txt, sha256.txt.
- Predictions: PREDICTIONS-calib.md, hash in PREDICTIONS-calib.sha256 (re-checked OK 2026-12-10).
- Session: chain-calib.sh (host side; chain-calib.out = its last line), guest/calib.sh, guest/guest_run.py, guest/init.sh, guest/nginx.conf, guest/www/index.html. The guest scripts ran from the VM root (/home/y/src/vmkernel/rootfs/home/y/src/vmkernel/guest). guest/guest_run.py is the version in use at the time (copied from /home/y/src/vmkernel/guest_run.py.pre-sig, the backup taken just before the 12-09 signal-read legs were added; identical to ../fair-kernel-vm/guest/guest_run.py).
- Results: out/calib/{calib.csv, run.log, analysis.txt (analyze-calib.py), boot.txt, console.txt, pin.txt (vCPU to host CPU), qemu.txt}.
- Not copied (NOT-COPIED.txt): net-before-calib.txt (host network record), the guest kernel and source tree, the VM root image, build binaries. The host's timers-restore.txt and pin-restore.txt were overwritten by later sessions; timers-paused-20261208calib/restored-at.txt records the restore.
