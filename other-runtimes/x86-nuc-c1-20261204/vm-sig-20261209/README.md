# VM signal-read (fault-report) session (2026-12-09)

Archived copy of /home/y/src/vmkernel (signal-read session). The section below is copied verbatim from /home/y/src/vmkernel/README.md.

## Signal-read session (2026-12-09; PREDICTIONS-sig.md sha eb030e27, written 15:49 before the run)
Build dsigpc (Tern + opt-in fault-report reads, patch builds/dsigpc/dsig.diff) copied into rootfs builds; guest_run.py got
legs DsigpcS (BPFTIME_PROBE_READ_SIGNAL=1) and DsigpcCSS (careful + seccomp notify + signal); guest/sig.sh; chain-sig.sh;
analyze-sig.py; out/sig/{sig.csv,analysis.txt}; smoke out/smokesig. 20 rotated rounds x 10 s, pinned, timers paused and
restored, network unchanged (net-before-sig.txt).
Against Kb1 (batched, endbr64 emulated): Dall 1.105 [1.097, 1.113]; Dallpc 1.022 [1.015, 1.029]; DallpcCS 1.005
[1.000, 1.011]; DsigpcS 1.101 [1.093, 1.109]; DsigpcCSS 1.086 [1.079, 1.093].
DsigpcS/Dall 0.996, 90% [0.990, 1.002] (equivalent at 1.5%), +0.026 us/event; DsigpcS/Dallpc 1.078 (-0.54 us/event);
DsigpcCSS/DallpcCS 1.080. Audit: >= 0.9995 events per request on every leg. P1-P5 all held.
VM bias (calibration): 0.5-0.8% in Tern's favour, so DsigpcS ~1.09-1.10x and DsigpcCSS ~1.08x on bare-metal terms.


## Archive notes
- Same VM as ../fair-kernel-vm (2026-12-07): guest kernel 6.12.118-c1endbr (Debian linux-source-6.12 + ../fair-kernel-vm/endbr-emulate.patch, config ../fair-kernel-vm/guest-kernel.config; bzImage unchanged since 12-07, sha in NOT-COPIED.txt), QEMU/KVM with no network device, 7 vCPUs pinned to host CPUs 2,6,4,8,9,10,11 (vm-run.sh, unchanged). Host: x86 NUC (i5-1240P, Linux 6.12.113), measure lock held, CPUs 2/4/6 at 3.5 GHz and 8-11 at 2.5 GHz (pin-state-*.txt = the state before pinning, restored on exit), maintenance timers paused and restored (timers-paused-*/: active-before.txt, RESTORE.sh, restored-at.txt).
- Builds (in the VM root, binaries identical to builds/<name>/sha256.txt, checked 2026-12-10): dall and dallpc = ffd8e69b0142 (tags atc27-submission/dall, atc27-submission/dallpc); dsigpc = ffd8e69b + builds/dsigpc/dsig.diff, built from a dirty tree (source-state.txt: " M runtime/src/bpf_helper.cpp"); the same change is now committed as 68aee53e on branch ladder/dsigpc-ffd8e69b (tag atc27-submission/dsigpc).
- Predictions: PREDICTIONS-sig.md, hash in PREDICTIONS-sig.sha256 (re-checked OK 2026-12-10).
- Session: chain-sig.sh (chain-sig.out = its last line), guest/sig.sh, guest/smoke-sig.sh (the smoke, out/smokesig), guest/guest_run.py (legs DsigpcS and DsigpcCSS added; the version before is guest_run.py.pre-sig, diff = two leg lines), guest/init.sh, guest/nginx.conf, guest/www/index.html. Guest scripts ran from the VM root (/home/y/src/vmkernel/rootfs/home/y/src/vmkernel/guest).
- Results: out/sig/{sig.csv, run.log, analysis.txt (analyze-sig.py), boot.txt, console.txt, pin.txt}; smoke out/smokesig/.
- Not copied (NOT-COPIED.txt): net-before-sig.txt, the guest kernel and source tree, the VM root image, build binaries. The host's timers-restore.txt was overwritten by the 12-09 trap session; timers-paused-20261209sig/restored-at.txt records the restore.
