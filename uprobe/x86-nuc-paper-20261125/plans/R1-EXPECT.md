# R1 expectations (2026-12-06, before any R1 run; exploratory)
Ratios to the batched perf kernel (K+WB32), x86, 16 B:
- K (stock perf, wake every event) 0.88 (U1).
- K@S4rb, adaptive wakeup: between stock and batched (the consumer, on its own CPU, catches up often, so many
  records wake it): 0.90-0.99.
- K@S4rb nowakeup + 1 ms poll: within 3% of batched perf (no wakeups; ring buffer saves the per-CPU perf header).
- Dall 1.36, Dallpc 1.24, Dallpc+CAREFUL+SECCOMP 1.21, Olpc 1.10 (U1) within 2%.
- Every kernel ring-buffer run passes the audit (delivered + counted losses = expected).
Any deviation over 3% is reported as such.
# 23:0x 12-06: legs moved to S4rb2 (fixed drain) before any R1 main run; R1smoke-20261206 (S4rb) superseded.
