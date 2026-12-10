# VM trap calibration (2026-12-09)

Archived copy of /home/y/src/vmkernel (trap calibration). The section below is copied verbatim from /home/y/src/vmkernel/README.md.

## Trap calibration (2026-12-09; reviewer B round 14 W3)
Predictions PREDICTIONS-trap.md (sha in PREDICTIONS-trap.sha256, before the run). chain-trap.sh: measure lock, host
pinning, timers paused; bare-metal half host-trap.sh (tb on CPU 2, bpftrace on CPU 4) then the guest (guest/trap.sh,
host root read-only over 9p, no NIC; tb on vCPU 0 = host CPU 2, bpftrace on vCPU 2 = host CPU 4); 5 rounds x 2M calls.
Out: out/trap-host/host.csv, out/trap/run.log, out/trap/analysis.txt. Host restored (network identical, timers active).
| ns per call | bare metal | VM |
|---|---|---|
| no probe | 1.2 | 1.4 |
| probe on endbr64, single-stepped | 1,401 | 3,367 (switch off; 2.40x) |
| probe on endbr64, emulated (switch on) | -- | 416 |
| probe on an emulated push | 479 | 436 (0.91x) |
| uretprobe return path (uret - entry) | 232 | 231 |
Reading: KVM makes the emulated trap 9% cheaper (44 ns; 64 ns against the switch-on endbr64 probe) and leaves the
return path unchanged; it does not inflate them. At 1.5 probed entries per event this favours the VM's kernel by
66-95 ns per event, 0.8-1.2% of Kb1's 7.69 us, against the 0.5-0.8% the costlier VM wakeups take from it: the two
kernel-side biases nearly cancel (net 0.0-0.7% in the kernel's favour).
Against predictions: T1 held (bare 1,401 / 479 / 1,633 vs 12-06 1,392 / 479 / 1,607). T2 missed (VM single step 3,367,
predicted 3,500-5,000; the 4.5 us of the first smoke was measured on vCPU 3 = an E core). T3 half: endbr_Y and push4_Y
within 10% held; ratio to bare push4 0.87-0.91, predicted 0.95-1.20, missed (cheaper, not dearer). T4 was mis-specified
(bare uret includes a single-stepped entry); compared like for like (return path) the two are equal.
Implied corrections (applied in the paper): VM ratio x (1.008..1.012) / (1.005..1.008) = x 1.000..1.007.

## Archive notes
- Same VM as ../fair-kernel-vm (2026-12-07): guest kernel 6.12.118-c1endbr (Debian linux-source-6.12 + ../fair-kernel-vm/endbr-emulate.patch, config ../fair-kernel-vm/guest-kernel.config; bzImage unchanged since 12-07, sha in NOT-COPIED.txt), QEMU/KVM with no network device, 7 vCPUs pinned to host CPUs 2,6,4,8,9,10,11 (vm-run.sh, unchanged). Host: x86 NUC (i5-1240P, Linux 6.12.113), measure lock held, CPUs 2/4/6 at 3.5 GHz and 8-11 at 2.5 GHz (pin-state-*.txt = the state before pinning, restored on exit), maintenance timers paused and restored (timers-paused-*/: active-before.txt, RESTORE.sh, restored-at.txt). For this session the guest root was the host root (ROOT=/, read-only over 9p).
- No bpftime build is involved: kernel uprobes via bpftrace on the benchmark tb (source ../trap/tb.c, identical sha256 c556c215...; the binary /home/y/src/c1-hidden-tax/trap/tb is listed in NOT-COPIED.txt). Bare-metal reference of 12-06: ../trap/.
- Predictions: PREDICTIONS-trap.md, hash in PREDICTIONS-trap.sha256 (re-checked OK 2026-12-10).
- Session: chain-trap.sh (chain-trap.out = its last line), host-trap.sh (bare-metal half, out/trap-host/{host.csv, err.txt}), guest/trap.sh and guest/init.sh (ran from the host's /home/y/src/vmkernel/guest).
- Results: out/trap/{run.log, analysis.txt, boot.txt, console.txt, pin.txt, qemu.txt}. No analysis script for this session exists in /home/y/src/vmkernel; analysis.txt summarizes run.log and out/trap-host/host.csv.
- timers-restore.txt and pin-restore.txt (empty = no error) are the host records of this session (the last one in /home/y/src/vmkernel).
- Not copied (NOT-COPIED.txt): net-before-trap.txt, the guest kernel and source tree, the tb binary.
