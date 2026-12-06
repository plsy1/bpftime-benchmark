# U1 expectations (written 2026-12-05 before any U1 run; not a preregistration, an exploratory check of reproduction)
Ratios to the batched kernel (K+WB32), x86, 16 B; earlier sessions in brackets.
- Ol 1.18 (C2), Olpc 1.10 (C2); Dall ~ Dn 1.36, Dallpc ~ Dnpc 1.24 (C2) within 2%;
- Dallpc+CAREFUL ~ 1.23-1.24 (C2 Dnextpc+CAREFUL); Dallpc+CAREFUL+SECCOMP 1.215 (DS1); Dall+CAREFUL+SECCOMP 1.34 (DS1);
- Dallpc+DIAG_EXACT ~ 0.98-0.99 (C2 Dxn, DS1); K 0.89; O 0.92; L3port 1.34.
- Headline contrast: Dallpc+CAREFUL+SECCOMP / Olpc > 1 (expected ~1.10), both exact-relevant columns from one session.
- Stage ladder: S1 savings vs K@S1 ~ 1.8-1.9 us/event for Ol and Dall; seccomp adds < 0.15 us/event at every stage.
Any deviation > 3% from these is reported as such, not explained away.
