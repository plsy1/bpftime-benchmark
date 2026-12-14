# X0: golden capture on B2 (2026-12-14; plan gpu/extract-plan-20261214, step X0)

Untimed. Build: builds/b2-ab730e285 (bpftime ab730e285 = B2; doc commit 53d845356 changes no code).
Written before the runs.

- G1 PTX: the 71 probe objects of R1's G2 (dumps.sh: 16 cum items ludi/tg, 55 acc items), dumped
  twice (labels b2 and b2r, each with an empty module cache: XDG_CACHE_HOME=x0/xdg-<label>).
  Holds if the two dumps are byte-identical file for file, every item valid (no override, no
  patch failure, pass libraries of the build). These dumps are the reference for X1 and X2.
- G2 records: block_sched port (nb/pt_bs.bpf.c) on llama-bench, one run each of tg:port-ropek,
  pp:port-ropek, tg:port-mmvq (run_x0rec.sh, the b2 runner with the rope raw dump PT_REC_RAW).
  Holds if: rope tg 90,816 records and rope pp 720,896 per process (as the baseline), every one
  decoded with start > 0, 0 < elapsed < 10 ms, SM < 8; mmvq every attempted record delivered
  (drops 0), as in B2's passes.
- G3 suites: B2's suite outcome (b2/g-*.log: record stream 27/27, other GPU 81/81, no device 1/1,
  nv_attach 127/128 with only [ptx-failure]) is the reference; not rerun here (X1 reruns them on
  its build and compares).
