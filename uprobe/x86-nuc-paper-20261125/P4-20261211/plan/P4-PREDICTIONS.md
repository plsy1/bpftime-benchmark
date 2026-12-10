# P4 predictions (2026-12-11): kernel sslsniff probed past endbr64 on an unchanged kernel

Question: on the stock Linux 6.12 kernel (no module, no patch), does attaching kernel sslsniff's uprobes and
uretprobes 4 bytes past SSL_read/SSL_write (on `push %rbp`, which x86 uprobes emulate) remove the endbr64 single
step that the EB session (12-10) removed with the endbr_emu module? libssl: the image's libssl.so.3 (sha256 a40e7b67...);
both functions begin `endbr64; push %rbp` (objdump, 12-11). Loader: sslsniff-s4off = sslsniff-s4 + SSLSNIFF_FUNC_OFFSET.

Legs (16 B, policy M, 10 s): B; Kb0 = K+SSLSNIFF_PB_WAKEUP=32 (stock S4 loader, probes on endbr64);
Kb4 = K@S4off+WB32+SSLSNIFF_FUNC_OFFSET=4; Kb0off = K@S4off+WB32+SSLSNIFF_FUNC_OFFSET=0 (new loader, same probes as Kb0);
L3port (for H); Dallpc (checked bpftime-m). n = 20 per leg (round 0: 1 warm-up + 10, round 1: 10), randomized order.
Estimates as EB: paired per-rep x = 1/rps - 1/rps_B per event (2 events per request), 95% t; shares with Fieller.

| id | quantity | band (expected) |
|---|---|---|
| Q1 | Delta4 = x(Kb0) - x(Kb4), us per event | [0.95, 1.30] (1.10; EB's Delta with NOP emulation was 1.127) |
| Q2 | Delta4 / H, H = x(Kb0) - x(L3port) in this session | [0.50, 0.66] (0.58) |
| Q3 | Kb0off vs Kb0 (same probes, rebuilt loader) | equivalent, TOST 90% within +-1.5% throughput |
| Q4 | Dallpc / Kb4 (checked bpftime-m vs the kernel probed past endbr64) | [1.00, 1.10] (1.05; EB Dallpc/Kb1 1.0499) |
| Q5 | delivery audit | every leg valid |

Q1-Q2 confirm or refute that a tool-side fix on an unchanged kernel recovers what kernel NOP emulation recovered.
Exploratory: x(Kb4) vs EB's x(Kb1) (different session, not tested).
