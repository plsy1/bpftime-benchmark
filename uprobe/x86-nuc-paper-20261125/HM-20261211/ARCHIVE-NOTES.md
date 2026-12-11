## Archive notes (results branch, 12-11)
- Copied from the NUC work dir c1-hidden-tax/hookmb. The loader binary `ub` (1.5 MB) is not committed;
  its sha256 is in HM.sha256 (d51d32d1...). It builds from ub.c + ub.bpf.c with the Makefile here inside
  bpftime official 4708f409's example/tracing (CLANG=clang-19). `tb` (target, built with -fcf-protection=full) is included.
- HM.sha256 is the original timestamped record (first run-hm.sh hash = run-hm-v1.sh, see DEVIATIONS.md);
  SHA256SUMS lists every file in this directory as archived.
- Supersedes the older non-preregistered trap study (other-runtimes/x86-nuc-c1-20261204/trap, 1,392/479 ns)
  for the paper's printed microbenchmark numbers from 12-11 on.
