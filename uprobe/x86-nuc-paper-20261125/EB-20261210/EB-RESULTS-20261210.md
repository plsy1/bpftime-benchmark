# EB bare-metal results (2026-12-10, NUC, session EB-20261210-0302)

Plan/predictions hashed 03:00:34 (EB.sha256; chain v2 amendment). Analysis: `analyze_eb.py ... --entries 1.5003` -> logs/20261210-0302/analysis.txt.
Gates: lpt smoke PASS (single-step 1109 ns/call, emulated 363 ns/call); audit pre/post PASS (entries/event 1.5003; mode 0 all hits on pre_xol, mode 1 all on branch_emulate_op);
smoke gate PASS (10/10 legs valid, emu_manip clean); EB 200 rows, 0 invalid; module final analyzed 188 converted 94 missed 0; no oops/warn in kernel log.
Restored: rmmod ok; panic_on_oops/softlockup_panic/hardlockup_panic 0, kernel.panic 10; timers active; network unchanged; taint 12288.

| item | measured | pre-stated band (expected) | verdict |
|---|---|---|---|
| P1 Delta = x(Kb0)-x(Kb1) | 1.127 [1.104, 1.151] us/event | [1.10, 1.80] (1.34) | in band, low end |
| P2 share Delta/H | 0.592, Fieller [0.580, 0.603] | [0.55, 0.95] (0.71) | in band, below expectation |
| wording rule | Fieller lower 0.580 >= 0.50 | | "most" allowed |
| P2b tau | 0.823 | <0.90 overstates / 0.90-1.15 / >1.15 | microbenchmark overstates |
| P3 H | 1.906 [1.873, 1.938] | [1.80, 2.05] (1.89) | pass |
| P3b x(Kb0) | 3.014 | [2.95, 3.10] | pass |
| P4 Dallpc/Kb1 | 1.0499 | [0.936, 1.059] (1.011) | pass |
| P4 Dall/Kb1 | 1.1540 | [1.028, 1.164] (1.111) | pass |
| P4 DallpcCS/Kb1 | 1.0341 | [0.920, 1.042] (0.995) | pass |
| P4 Olpc/Kb1 | 0.9349 | [0.830, 0.940] (0.897) | pass (near top) |
| P4b Dall/Dallpc/DallpcCS/Olpc vs BM3 | 1.023/1.578/1.673/2.337 vs 1.031/1.584/1.687/2.370 | within 0.06 | pass (max 0.033) |
| P4b Dallpc/Dall | 0.9099 | [0.905, 0.916] | pass |
| P5 Dallpc/Kb0 | 1.2327 | [1.215, 1.250] | pass |
| P5 Dall/Kb0 | 1.3548 | [1.335, 1.380] | pass |
| P6 delivery | 0 invalid rows | all valid | pass |
| exploratory Delta_K - Delta_Kb | +0.012 [-0.033, +0.058] | [-0.10, +0.10] | pass |

Sensitivity: drop first rep -> share 0.593 [0.580, 0.606]; carry-over by predecessor shows no pattern beyond +-0.04.
Consequence for the paper: replace "an estimated 71%" with the measured "59% (95% CI 58-60%)"; "most" is allowed.
Per probed entry in the application: 1.127/1.5003 = 0.751 us vs 0.913 us in the microbenchmark (tau 0.82).
With emulation, kernel uprobes (Kb1 1.886 us/event) are 5.0% behind Tern Dallpc (was 23.3% vs Kb0) and ahead of Olpc (Olpc/Kb1 0.935).
