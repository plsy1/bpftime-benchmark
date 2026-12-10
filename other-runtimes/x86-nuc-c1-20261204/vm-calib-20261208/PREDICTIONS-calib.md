# Predictions: VM calibration session (2026-12-08, before the run; reviewers A W2, B W2, C W3)
Question: does the VM bias the 1.02x (checked Tern vs the batched kernel with endbr64 emulated)? Reviewer A's concern:
under KVM the kernel's wakeups (irq_work self-IPI, futex IPIs) may cost more, which would favour Tern.
Session: same VM, image, pinning and harness as out/main (12-07); legs B, Kb0, Kb1, K0, K1, Dall, Dallpc, Olpc;
20 rotated rounds x 10 s. K = stock kernel (wake per event), Kb = batched (wake per 32), 0/1 = endbr64 emulation off/on.
Bare-metal references (U1-20261205, same harness): K/Kb 0.877; output stage K 1.212 vs Kb 0.146 us/event, so a wake per
event costs about 1.07 us/event more; Dallpc/Dall 0.910; Olpc/Dallpc 0.888.

P1 replication of out/main: Dallpc/Kb1 in [1.00, 1.045]; Dall/Kb1 in [1.09, 1.14]; Olpc/Kb1 in [0.89, 0.94].
P2 wakeups under KVM: dx(K1 - Kb1) per event in [1.0, 2.0] us (bare metal 1.07); K1/Kb1 in [0.70, 0.88].
P3 dx(K0 - Kb0) within +-0.35 us of dx(K1 - Kb1) (the wake cost does not depend on the single step).
P4 ratios among userspace legs transfer from bare metal: Dallpc/Dall in [0.90, 0.93]; Olpc/Dallpc in [0.88, 0.91].
Reading fixed in advance: the batched kernel wakes once per 32 events, so a VM wake excess of e us adds e/32 us per
event to Kb1 (Tern's consumer also wakes per batch). If dx(K1-Kb1) <= 2.0 us, the excess biases the 1.02x by <= 0.03
us/event (about 0.3%); the 1.02x is then not a wakeup artifact of the VM. If P4 holds, userspace-only contrasts measured
in the VM transfer to bare metal within ~1%.
