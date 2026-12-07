# Fair kernel baseline: Linux 6.12 with endbr64 emulated, in a VM (2026-12-07; reviewer A round 7, item 1)
Guest kernel: Debian linux-source-6.12 (6.12.118) + endbr-emulate.patch: uprobes emulate endbr64 (f3 0f 1e fa) as a NOP
when /sys/module/uprobes/parameters/emulate_endbr is set (read when a uprobe is first analyzed; sslsniff re-attaches per
leg). Config: the host's config, localyesconfig, virtio/9p built in, BTF on. In the guest, a probe on endbr64 costs
4.5 us with the switch off, 0.49 us on (bare metal: 1.39 / 0.48 us): single-stepping is ~3x dearer under KVM.
VM: QEMU/KVM, 7 vCPUs pinned to host CPUs 2,6 (nginx), 4 (loader), 8-11 (wrk -t4 -c100), 8 GB, -nic none (no network
device; host network checked unchanged before/after every boot); root = the harness container image
bpftime-ssl-nginx:x86-20261026 (nginx 1.24, its OpenSSL) + builds dall/dallpc/olatestpc + sslsniff-s4, shared read-only
over 9p; guest/guest_run.py mirrors run_paper.py's legs (affinity set in the child, never via a taskset wrapper).
Host: measure lock, CPUs pinned as the harness (2/4/6 at 3.5 GHz, 8-11 at 2.5 GHz), timers paused; all restored.
Predictions PREDICTIONS-fair.md (written after one unpinned 3 s smoke, so not blind). 20 rotated rounds x 10 s.
Results out/main/main.csv, analysis out/main/analysis.txt:
| leg | / Kb1 (batched kernel, endbr64 emulated) |
|---|---|
| Dall (Tern, unchecked) | 1.114 [1.104, 1.125] |
| Dallpc (Tern, checked) | 1.022 [1.015, 1.030] |
| DallpcCS (checked + careful + notification) | 1.009 [1.002, 1.016] |
| DallpcX (exact by system calls) | 0.831 [0.827, 0.836] |
| Olpc (current bpftime, checked) | 0.916 [0.911, 0.921] |
| Kb0 (same kernel, switch off) | 0.577 (VM single step ~3x bare metal: not the deployed baseline) |
All within the predicted ranges; matches the bare-metal estimate (checked ~1.02). Audit: every leg 1 read + 1 write per
request; kernel legs report their losses; current bpftime <= 0.08% short, unreported.
Pitfalls on the way: the guest first used the host's root (requests read from 9p: 7k rps; fixed by serving from tmpfs,
then by booting the harness image); a taskset wrapper under LD_PRELOAD loaded the agent twice and doubled every bpftime
event (not an OpenSSL issue, as first suspected); /mnt absent on the read-only root; init exiting before power-off.
