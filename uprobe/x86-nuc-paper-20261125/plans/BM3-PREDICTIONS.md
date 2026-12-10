# Predictions: BM3, three bare-metal sessions (2026-12-09, before any run; reviewer B round 11 items 1 and 3)
Question: how much do the headline bare-metal ratios move between sessions, and does fault-report checking stay free
when paired in one session with unchecked and process_vm_readv-checked Tern?
Design: plans/BM3.txt run as three separate harness sessions (BM3-20261209-s1, -s2, -s3), back to back on one day, each
n = 20 rotated paired runs (policy M, 16 B, 10 s). Legs: B, Kb (batched kernel), Dall (Tern unchecked), Dallpc (pvr
checks), Dallpc+CS (careful + seccomp notification, pvr checks), DsigS (fault-report checks), DsigCSS (careful +
notification + fault-report checks), Olpc (checked current bpftime). Same binaries as U1/K3.
References: U1 (12-05): Dall 1.3609, Dallpc 1.2378, Dallpc+CS 1.2146, Olpc 1.0987; CS/Dallpc 0.9813. K3 (12-09):
Dall 1.358, Dallpc 1.233, DsigS 1.352, DsigCSS 1.336; DsigS/Dall 0.9956.

P1 in every session, DsigS/Dall 90% CI inside [0.985, 1.015] (fault-report checks equivalent to none).
P2 in every session, DsigS/Dallpc point in [1.07, 1.12].
P3 point estimates per session vs Kb: Dall [1.33, 1.39]; Dallpc [1.21, 1.26]; Dallpc+CS [1.19, 1.24]; DsigS [1.32, 1.38];
   DsigCSS [1.31, 1.36]; Dallpc+CS / Olpc [1.08, 1.13].
P4 between-session spread: for Dall/Kb, Dallpc/Kb and Dallpc+CS/Kb, max/min of the three session GMRs <= 1.015.
P5 notification over plain caches, Dallpc+CS/Dallpc, pooled over sessions: point in [0.970, 0.990].
P6 audit: every Tern and kernel run delivered or reported every event (valid), unreported 0 for Tern legs.
Reporting fixed in advance: for each headline ratio, the mean of the three session log-GMRs with a t interval (df 2)
from the between-session SD, alongside the within-session CIs; whatever the outcome.
