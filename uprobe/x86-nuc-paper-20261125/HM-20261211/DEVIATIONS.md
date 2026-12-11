# Deviations from PREDICTIONS-HM.md (12-11)
1. Run 1 (05:33-05:40, rHM-run1-invalid.csv) is invalid for the bpftime legs: run-hm-v1.sh set LD_PRELOAD before
   `taskset`, so the syscall-server did not intercept ub's bpf() calls; ub got -EPERM and exited, and U0/U0p measured
   an unprobed tb (per-hit ~0 ns). Kernel legs of run 1 are valid and are kept only as a replicate
   (K0 1389.1, K0p 1395.1, K4p 466.9 ns per hit). Fix (run-hm.sh v2): LD_PRELOAD set by `env` after `taskset`, and a
   leg whose loader did not print "Successfully started!" is recorded NA. Predictions and analysis unchanged.
   Run 2 = all 10 rounds again with v2.
