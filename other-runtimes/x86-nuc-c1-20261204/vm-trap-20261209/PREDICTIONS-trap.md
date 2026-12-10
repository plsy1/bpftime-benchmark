# Predictions: VM trap calibration (2026-12-09, before any run; reviewer B round 14 W3)
Question: does KVM inflate the per-hit cost of a kernel uprobe trap and of the uretprobe return path, beyond the single
step already known to be ~3x? If so, the VM baseline (kernel eBPF, endbr64 emulated) is penalised and the VM ratios
favour Tern by more than the 0.5-0.8% wakeup bias.
Design: chain-trap.sh (measure lock, host CPUs 2/4/6 at 3.5 GHz, 8-11 at 2.5 GHz, timers paused, all restored).
Bare metal (host-trap.sh, same session, before the VM): tb on CPU 2, bpftrace on CPU 4; variants none, endbr (probe on
endbr64 entry, single-stepped), push4 (probe on an emulated push), uret (uretprobe on target); 5 rounds, 2M calls.
VM (guest/trap.sh; host root read-only over 9p, no NIC): tb on vCPU 0 (host CPU 2), bpftrace on vCPU 2 (host CPU 4);
variants none, endbr_Y (switch on: emulated), endbr_N (single step), push4_Y, uret_Y; 5 rounds, 2M calls.
T1 bare metal reproduces 12-06: endbr ~1,392 ns, push4 ~479 ns, uret ~1,607 ns (each within 3%).
T2 VM endbr_N in [3,500, 5,000] ns (single step ~3x).
T3 VM endbr_Y and push4_Y within 10% of each other and within [0.95, 1.20] x bare push4.
T4 VM uret_Y / bare uret in [0.95, 1.30].
Use fixed in advance: per event the batched kernel pays about 3 probed calls x (entry trap + return); the extra
per-event cost in the VM = 3 x [(VM push4_Y - bare push4) + (VM uret_Y - VM push4_Y - (bare uret - bare push4))]... reported
simply as the measured VM/bare ratios and the implied extra us per event against Kb1's 7.69 us per event; the paper then
either adds this as a second bias in Tern's favour or states it is below 0.5%.
