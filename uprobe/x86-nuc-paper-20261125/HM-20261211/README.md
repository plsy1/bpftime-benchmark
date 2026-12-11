# HM (12-11): uprobe per-hit cost, kernel at entry vs +4 vs bpftime userspace hook (one session, 3.5 GHz)
Predictions PREDICTIONS-HM.md (hashed 05:33:07 before any run, HM.sha256); deviation DEVIATIONS.md (run 1's bpftime
legs invalid, fixed and rerun; hashes of v2 script appended). Data rHM.csv, analysis analysis-HM.txt; H1-H6 all held.
Per hit (median of 10 rounds, minus the unprobed call):
- kernel uprobe on endbr64 (target+0): 1,390 ns; on endbr64 of target_push: 1,392 ns
- kernel uprobe on the emulated push (target_push+4): 465 ns
- bpftime userspace hook (official 4708f409): 152 ns (either function)
Ratios: kernel@endbr64 / bpftime = 9.14x [9.06, 9.21]; kernel@+4 / bpftime = 3.06x [3.04, 3.07].
The single step is 925 of the 1,238 ns per-hit gap (75%).
Same loader binary (ub, empty SEC("uprobe")) in both modes; tb built with -fcf-protection=full.
