# BM3: three bare-metal sessions, 2026-12-09 (reviewer B, round 11, items 1 and 3)

Plan: plans/BM3.txt; predictions plans/BM3-PREDICTIONS.md (hashed before any run, plans/BM3.sha256 verified OK after).
Chain: scripts/chain-BM3.sh; smoke BM3smoke-20261209 exit 0 16:59; s1 exit 0 17:42; s2 exit 0 18:26; s3 exit 0 19:10.
Each session n = 20 rotated paired runs, 8 legs, policy M, 16 B, 10 s; rows 160 per session, invalid none.
Per-session analysis: raw/BM3-20261209-s{1,2,3}/analysis.txt; combined: analysis.txt here (harness/analyze_bm3.py).

## Between sessions (mean of session log-GMRs, t interval df 2)
| ratio | s1 | s2 | s3 | mean [95% CI] | max/min |
|---|---|---|---|---|---|
| Dall/Kb | 1.3517 | 1.3564 | 1.3535 | 1.3539 [1.3480, 1.3597] | 1.0035 |
| Dallpc/Kb | 1.2302 | 1.2338 | 1.2335 | 1.2325 [1.2276, 1.2375] | 1.0029 |
| Dallpc+CS/Kb | 1.2108 | 1.2135 | 1.2125 | 1.2122 [1.2088, 1.2156] | 1.0022 |
| DsigS/Kb | 1.3511 | 1.3570 | 1.3522 | 1.3534 [1.3457, 1.3612] | 1.0043 |
| DsigCSS/Kb | 1.3353 | 1.3427 | 1.3384 | 1.3388 [1.3296, 1.3481] | 1.0055 |
| Olpc/Kb | 1.0924 | 1.0954 | 1.0918 | 1.0932 [1.0885, 1.0980] | 1.0033 |
| DsigS/Dall | 0.9996 | 1.0005 | 0.9990 | 0.9997 [0.9978, 1.0015] | 1.0015 |
| DsigS/Dallpc | 1.0983 | 1.0998 | 1.0962 | 1.0981 [1.0936, 1.1026] | 1.0033 |
| Dallpc+CS/Dallpc | 0.9842 | 0.9835 | 0.9830 | 0.9836 [0.9820, 0.9851] | 1.0013 |
| Dallpc+CS/Olpc | 1.1084 | 1.1078 | 1.1105 | 1.1089 [1.1054, 1.1124] | 1.0024 |

## Predictions
P1 held: DsigS/Dall 90% CIs [0.9954,1.0038], [0.9951,1.0058], [0.9931,1.0049], all inside [0.985,1.015].
P2 held: 1.0983, 1.0998, 1.0962 in [1.07,1.12].
P3 held: every session point inside every stated range.
P4 held: max/min 1.0035, 1.0029, 1.0022 (<= 1.015).
P5 held: pooled 0.9836 in [0.970,0.990].
P6 held as written: invalid none; Tern legs unreported 0; del/exp >= 0.9993 everywhere. Note: the batched kernel leg
reports exactly 2 unreported events in every run, as in U1 and K3 (constant accounting artifact, not new); Olpc
(current bpftime) has unreported events, as before, not covered by P6.

## Host after the chain
Measure lock free; all 11 paused timers active again (logs/BM3-timers-restore.txt); network identical to
logs/BM3-net-before.txt; tailscaled, sshd, smartdns, tailscale-watchdog.timer active; governors powersave, default
min/max frequencies; no leftover nginx/wrk/bpftime processes.
