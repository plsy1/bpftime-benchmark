# Rewrite-mode interposition as a userspace exact option (x86 NUC, 6.12 VM, 2026-12-08)
Reviewer A round 8, W1 / get-to-4 item 1: does a zpoline-style rewrite of system-call instructions keep an identity
cache exact without kernel help, and at what price?

Mode 4 of libidc (seccomp/idc.c; built here as libidc4.so, which all modes of this session use): unmodified zpoline
(yasukata/zpoline @ 56aec87, SUPPLEMENTAL__REWRITTEN_ADDR_CHECK on) rewrites every syscall/sysenter in the code mapped at
start to `call *%rax` into page 0; idc-zphook.c marks the caches stale before the same identity calls as modes 1/3,
in-process. zp = zpoline without the hook. Page 0 needs vm.mmap_min_addr=0 (system-wide, root), so the session ran in
the 6.12 VM (host root read-only over 9p, no NIC, sysctl in the guest only): host unchanged (ip -br link identical).
Predictions: PREDICTIONS-rw.md (sha256 in PREDICTIONS-rw.sha256, written before any mode-4 run; checked OK).
Session: chain-rw.sh (measure lock, CPUs 2/4/6 at 3.5 GHz, 8-11 at 2.5 GHz, timers paused and restored), rw-guest.sh,
10 rotated rounds; raw out at /home/y/src/vmkernel/out/rwmain; analysis-rw.txt (analyze-rw.py).

## Exactness (exact4 = Table 3 cases; late = identity changes from a dlopen'd library and a JIT page; root and user, 3x)
- Table 3 cases: mode 4 = modes 1/3: right in every case but the /proc comm write.
- vfork: the child is right, then the parent dies of SIGSEGV (rc 139, 6/6 runs): glibc's vfork pops its return address
  and the rewritten instruction pushes a call frame on the shared stack, which the child reuses.
- late (prctl rename, raw fork-like clone, raw setresuid from code loaded or generated after start): mode 4 wrong in all
  6 (root) / 4 (user) cases, like mode 0; modes 1, 2, 3 right (the kernel sees every call).

## Costs (VM, vCPU 0 = host CPU 2; paired difference to mode 0, mean +- 95% t, n = 10)
| | mode 0 | mode 1 notification | mode 3 TRAP | mode 4 rewrite | zp (no hook) |
|---|---|---|---|---|---|
| query | 7.07 ns | +0.39 | +0.40 | +0.37 | +0.01 |
| other system call (getppid) | 97.2 ns | +21.3 +- 0.8 | +20.6 +- 0.9 | +27.5 +- 0.4 | +26.4 +- 0.5 |
| identity change (prctl / setresuid) | 0.18 / 0.10 us | +7.67 us | +1.29 us | +0.13 us | +0.02 |
| fork + exit + wait | 63.0 us | +21.1 | +19.0 | +53.3 | +45.9 |
| start of /bin/true | 3.5 ms (none) | +1.4 ms | +0.06 | +368 ms | |
nginx untraced (16 B, worker on vCPUs 0-1, wrk -t4 -c100 on 3-6, 10 s): mode 1 / none 0.974 [0.955, 0.992];
mode 4 / none 0.946 [0.930, 0.963]; mode 4 / mode 1 0.972 [0.960, 0.984]; mode 0 / none 0.994 [0.979, 1.010].
Worker Rss +5.3 MB under mode 4 (14.5 vs 9.2 MB), Private_Dirty unchanged (rewritten text shared with the master).
Mode 3 did not serve nginx in the smoke run and was left out of the nginx comparison (not investigated).

## Against the predictions
Exactness: all as predicted (vfork: the "parent crashes" branch). Query, getppid (+27.5 in 8-30), zp vs mode 4 (1.1 ns):
as predicted. Missed: identity change +0.13 us (predicted 0.01-0.1; the hook's own gettid), fork +53 us (0-15), start
+368 ms (20-300), nginx 0.946 (0.97-1.00), Private_Dirty unchanged (+0.5-5 MB predicted; Rss +5.3 MB instead).

## Reading
Rewriting gives no exhaustive observation: it is exact only for code present at start and breaks vfork parents, and it
is not cheaper than notification on the per-call path (27 vs 21 ns per other system call, 5.4% vs 2.6% of nginx), nor on
fork or start; only identity changes are cheaper (0.13 vs 7.7 us). It needs a system-wide sysctl. The calls it misses
are seen only by the kernel (seccomp, or Syscall User Dispatch as lazypoline uses). Thesis holds as "exhaustive and
cheap observation of identity changes needs the kernel".
