# Predictions: VM signal-read session (2026-12-09, before the run; reviewers A/B on kind 3 and the fair baseline)
Question: against the batched kernel with endbr64 emulated (Kb1), what does Tern serve when probe reads are checked
through the kernel's fault report (chained SIGSEGV/SIGBUS window, BPFTIME_PROBE_READ_SIGNAL=1, build dsigpc) instead of
process_vm_readv, alone and in the most exact configuration (careful + seccomp notification + signal checks)?
Session: same VM, image, pinning and harness as out/main (12-07) and out/calib (12-08); legs Kb1, Dall, Dallpc,
DallpcCS, DsigpcS, DsigpcCSS; 20 rotated rounds x 10 s. Smoke (out/smokesig, unpinned, 1 x 3 s) ran all legs, audit clean.
References. VM: Dall/Kb1 1.114, 1.111; Dallpc/Kb1 1.022, 1.026; DallpcCS/Kb1 1.009. Bare metal (K3-20261209-try1):
DsigpcS/Dall 0.9956 [0.990, 1.002]; DsigpcS/Dallpc 1.097; DsigpcCSS/Kb 1.336, Dall/Kb 1.358 (CSS/Dall 0.984).

P1 signal checks cost nothing measurable in the VM either: DsigpcS/Dall 90% CI inside [0.985, 1.015].
P2 DsigpcS/Kb1 point estimate in [1.08, 1.12].
P3 DsigpcCSS/Kb1 point estimate in [1.06, 1.11]; DsigpcCSS/DallpcCS in [1.06, 1.12].
P4 replication: Dallpc/Kb1 in [1.00, 1.045], Dall/Kb1 in [1.09, 1.14]; DsigpcS/Dallpc in [1.06, 1.12].
P5 audit: every leg delivers one read and one write event per request (within 0.1%), unreported loss 0.
Reading fixed in advance: VM wakeups favour Tern by 0.5-0.8% (calibration, 12-08); the paper reports the VM ratios as
measured and states that bias. If P2 holds, the abstract can give a measured fair-kernel ratio for signal checks.
