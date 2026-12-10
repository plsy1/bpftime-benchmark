# LY: layout-perturbed rebuild (x86 NUC, 2026-12-09; reviewer B rounds 13-14)
Predictions plans/LY-PREDICTIONS.md (plans/LY.sha256, before build and run; verified). Build: scripts/build-arm.sh
dallpcL64 (dsec-6b6b247e @ ffd8e69b, clean; PAPER_LAYOUT_FLAGS=-falign-functions=64; agent .so differs from dallpc).
Session LY-20261209 (chain-LY.sh; timers paused/restored, pins restored, network identical): B, Kb, Dallpc,
DallpcL64, Dall; n = 20; 100 rows, invalid none.
| contrast | GMR [95% CI] |
|---|---|
| Dallpc / Kb | 1.2337 [1.2278, 1.2395] |
| DallpcL64 / Kb | 1.2411 [1.2339, 1.2484] |
| Dall / Kb | 1.3569 [1.3496, 1.3641] |
| DallpcL64 / Dallpc | 1.0060 [1.0005, 1.0116] (90% [1.0014, 1.0106]) |
Audit: del/exp >= 0.9996; Tern legs unreported 0; kernel 2 (as always).
Against predictions: L1, L2 (CI inside [0.98, 1.02], point +0.6%), L3, L4 held.
Reading: a rebuild that changes only code layout moves checked Tern by 0.6% (CI 0.05-1.2%), 2-4x the between-session SD.
