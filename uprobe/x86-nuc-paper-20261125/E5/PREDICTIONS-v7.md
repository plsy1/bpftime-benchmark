# E5 predictions, addendum v7: one Tern binary with every switch (Dall; written before any Dall run)

Written 2026-12-05, after starting the Dall/Dallpc builds (ladder/dall-a8888d42 = Dsec2 a8888d42 + the two
BPFTIME_DIAG_EXACT commits fa6e5ee9, f39f7362 cherry-picked; conflicts resolved so that DIAG_EXACT takes
precedence over notification in bpf_get_current_uid_gid) and before any run with them. Does not replace v1-v6.

Purpose: Dallpc replaces Dnpc, Dxn and Dsecpc in the unified x86 session (U1), so its modes must give the answers
those builds gave.

## Legs (one Dallpc binary)
1. K
2. Dallpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1 (as Dsecpc leg 3 of v6)
3. Dallpc+BPFTIME_DIAG_EXACT=1 (as Dxn+BPFTIME_DIAG_EXACT=1)

## Predictions (fields that mismatch truth; "-" = none)
| Scen | K | 2: CAREFUL+SECCOMP | 3: DIAG_EXACT |
|---|---|---|---|
| W1, W2, W3, W3c, W5, W6, W6t, W6tc, W7g, W8a, W8b, W12, W7r, W7t, W5r | - | - | - |
| W8c, W8d (/proc comm write) | - | p1 comm | - (prctl per call) |

Counts: N/N at a predicted point, 0/N (<= 3/N) elsewhere. Leg 2 targets log "Kernel change notification: on (1)";
leg 3 none. No bpftime-notify-helper left after the run.
