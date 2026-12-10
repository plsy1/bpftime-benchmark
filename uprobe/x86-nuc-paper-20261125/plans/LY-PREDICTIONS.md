# Predictions: LY layout-perturbed rebuild (2026-12-09, before the build and any run; reviewer B round 13/14 W6/item 5)
Question: how much does a rebuild that changes only code layout move Tern's throughput against the batched kernel?
The paper's pooled intervals come from one boot and one binary; the preregistered session's earlier build agreed within
1.5%. A plain rebuild from the same source and options is expected to change no code layout, so the rebuild is
perturbed on purpose: arm dallpcL64 = dallpc's source (dsec-6b6b247e @ ffd8e69b, clean), checks on, built with
PAPER_LAYOUT_FLAGS=-falign-functions=64 (scripts/build-arm.sh), everything else identical.
Design: plans/LY.txt, one session, B, Kb (K+SSLSNIFF_PB_WAKEUP=32), Dallpc, DallpcL64, Dall; policy M, 16 B, 10 s;
round 0: 11 reps (1 warm-up), round 1: 10 reps (n = 20). chain-LY.sh: timers paused, CPUs pinned, restored.
L1 Dallpc/Kb in [1.21, 1.26] (the pooled 1.234 within the session spread seen so far).
L2 DallpcL64 / Dallpc: 95% CI inside [0.98, 1.02]; point within +-1.5%.
L3 Dall/Kb in [1.33, 1.39].
L4 audit clean (every run valid; Tern legs unreported 0).
Reading fixed in advance: report DallpcL64/Dallpc with its CI as the layout effect of one rebuild, next to the 0.1-0.3%
between-session SD.
