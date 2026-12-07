# Predictions, fair kernel baseline in a VM (2026-12-07, before the pinned session)
Written AFTER one unpinned 3 s smoke run of every leg (smoke5), so these are not blind; they restate the estimate made
on bare metal (limitation 2; reviewer A's arithmetic: checked ~1.02, notification ~0.99, unchecked ~1.12, exact ~0.81).
Guest: Debian linux-source 6.12.118 + endbr-emulate.patch (runtime switch /sys/module/uprobes/parameters/emulate_endbr),
root = the harness container image (nginx 1.24, its OpenSSL) + builds dall/dallpc/olatestpc; no network device;
vCPUs pinned to host CPUs 2,6 (nginx), 4 (loader), 8-11 (wrk). 20 rotated rounds x 10 s.
Ratios to Kb1 (batched kernel, endbr64 emulated = the fair baseline):
- Dallpc (checked Tern) 0.99-1.06; DallpcCS (+ notification) 0.96-1.04; Dall (unchecked) 1.08-1.18;
  DallpcX (exact) 0.76-0.86; Olpc (checked current bpftime) 0.90-0.99.
- Kb1/Kb0 well above bare metal's implied 1.3 (single-stepping is ~3x dearer under KVM: 4.5 vs 1.4 us per hit), so
  Kb0 in the VM is NOT the deployed-kernel baseline; the bare-metal U1 session stays the reference for that.
- Every run 1 read + 1 write per request, no unreported loss.
