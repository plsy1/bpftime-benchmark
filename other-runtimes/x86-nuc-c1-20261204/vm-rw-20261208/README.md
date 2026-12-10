# VM side of the rewrite-interposition (zpoline) session (2026-12-08)

The 12-08 rewrite session belongs to /home/y/src/c1-hidden-tax/rewrite (README.md, PREDICTIONS-rw.md + .sha256, chain-rw.sh,
rw-guest.sh, rw-smoke.sh, analyze-rw.py, analysis-rw.txt, sources); those files are archived with the c1-hidden-tax data,
not here. It ran in the 6.12 VM because zpoline needs vm.mmap_min_addr=0 (set in the guest only), and its raw outputs were
written under /home/y/src/vmkernel/out/; this directory archives those outputs.

- Same VM as ../fair-kernel-vm (2026-12-07): guest kernel 6.12.118-c1endbr (Debian linux-source-6.12 + ../fair-kernel-vm/endbr-emulate.patch, config ../fair-kernel-vm/guest-kernel.config; bzImage unchanged since 12-07, sha in NOT-COPIED.txt), QEMU/KVM with no network device, 7 vCPUs pinned to host CPUs 2,6,4,8,9,10,11 (vm-run.sh, unchanged). Host: x86 NUC (i5-1240P, Linux 6.12.113), measure lock held, CPUs 2/4/6 at 3.5 GHz and 8-11 at 2.5 GHz (pin-state-*.txt = the state before pinning, restored on exit), maintenance timers paused and restored (timers-paused-*/: active-before.txt, RESTORE.sh, restored-at.txt). For this session the guest root was the host root (ROOT=/, read-only over 9p); guest/init.sh is the init used.
- No bpftime build is involved (libidc mode 4 = unmodified zpoline yasukata/zpoline @ 56aec87 + idc-zphook.c).
- out/rwsmoke, out/rwsmoke2: smokes (10:40-10:42; rw-smoke.sh). out/rwmain: the session (10:43-10:54), 10 rotated rounds:
  exact.txt (exactness), cost.csv (micro costs), nginx.csv (untraced nginx), progress.txt, sysctl.txt (guest sysctl),
  boot.txt, console.txt, pin.txt, qemu.txt; run.log is empty.
- pin-state-20261208-104226.txt: host CPU state before pinning; timers-paused-20261208rw/: timers paused and restored.
- Analysis and the numbers used in the paper: /home/y/src/c1-hidden-tax/rewrite/analysis-rw.txt.
- Not copied (NOT-COPIED.txt): the guest kernel and source tree, the rewrite session's binaries. chain-rw.sh did not write a
  net-before file.
