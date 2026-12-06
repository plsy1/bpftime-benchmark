# U1-20261205 — unified x86 session: main table and Figure 1 (exploratory reproduction, one session)

Plan plans/U1.txt (sha 7de543ff...), expectations plans/U1-EXPECT.md (sha 5a2e45ab..., fixed before any run).
16 B, policy M, 10 s, n = 20 (round 0: warm-up + 10, round 1: 10), 29 legs, 580 valid rows, 0 invalid.
Builds: one Tern binary pair Dall/Dallpc (ladder/dall-a8888d42 @ ffd8e69b = Dsec2 a8888d42 + DIAG_EXACT commits),
modes switched at run time; Ol/Olpc 70f7bc1f; O 4708f409; L3port. Exactness of Dallpc checked first: e5/results/
I9u-20261205.SUMMARY.md (as PREDICTIONS-v7, except a W7t hang under DIAG_EXACT, the known Gum fork hang).
Timers paused 00:05:46, restored after the run (logs/U1-timers-restore.txt: all 11 active). Analysis: analysis.txt
(harness/analyze_u1.py).

## Ratios to the batched kernel (GMR [95% CI])
| leg | U1 | earlier |
|---|---|---|
| K (stock) | 0.877 [0.874, 0.881] | 0.89 (C2) |
| O | 0.922 | 0.922 (C2) |
| L3port (old + P3) | 1.332 | 1.337 (C2) |
| Ol / Olpc | 1.177 / 1.099 | 1.180 / 1.10 (C2) |
| Dall / Dallpc | 1.361 / 1.238 | Dn 1.359 / Dnpc 1.241 (C2) |
| Dallpc + CAREFUL | 1.234 | 1.232 (C2 Dnextpc) |
| Dallpc + CAREFUL + SECCOMP | 1.215 [1.207, 1.222] | 1.215 (DS1) |
| Dall + CAREFUL + SECCOMP | 1.334 | 1.337 (DS1) |
| Dallpc + DIAG_EXACT | 0.990 [0.986, 0.993] (90%: 0.987-0.992) | 0.987 (C2), 0.984 (DS1) |
All within 3% of U1-EXPECT (largest: K 0.877 vs 0.89, -1.4%).

## Contrasts
- Tern+seccomp (checked) / current bpftime (checked): 1.106 [1.099, 1.113], -0.66 us/event.
- unchecked: 1.133 [1.126, 1.141].
- notification over careful: 0.984, +0.101 us/event [0.059, 0.142]; over plain caches +0.118.
- exact by system calls vs by notification: 0.815, +1.425 us/event.
- Tern / current bpftime: checked 1.127 [1.121, 1.133], unchecked 1.156.

## Figure 1 ladder (us per event over untraced nginx; segments hook / helpers / maps / probe read / output)
- stock kernel 2.475 / 0.076 / 0.282 / 0.042 / 1.212 = 4.086; batched: output 0.146, total 3.020
- current bpftime 0.663 / 0.662 / 0.328 / 0.009 / 0.211 = 1.873
- Tern 0.575 / 0.160 / 0.180 / -0.001 / 0.088 = 1.001
- Tern + seccomp 0.667 / 0.159 / 0.183 / -0.007 / 0.111 = 1.112 (the filter shows at the hook: +0.09)
