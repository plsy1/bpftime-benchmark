# Predictions: E5-harm R (2026-12-09, before any build or run; reviewer C rounds 12-14 W2 "residual harm under careful
# mode for runc and a Go spawner")
Question: in launchers that do not spawn through libc's fork, do caches, careful mode, notification and a system call
per query give wrong IDs to libc probes, and what do preload-based runtimes see at all?
Design: e5/harmR (run_harm.py derived from e5/harm; kernel truth filter = level-1 ancestor cgroup). Workloads, as root:
R runc 1.1.15: 30 container starts per item (/true, static, read-only rootfs; pid/ipc/uts/mount/network namespaces,
loopback only), each in a cgroup nested under the item cgroup; the first is create + read runc init's environ + start.
G Go 1.24 cgo launcher: two goroutines, 100 os/exec starts of /bin/echo each, one cgo call (open/write/close /dev/null,
getpid) in the launcher before each start.
Legs: Kc kernel uprobe; Ol current bpftime; Dallpc Tern cache; +CAREFUL; +CAREFUL+SECCOMP_NOTIFY; +DIAG_EXACT.
3 runs, order shuffled. Probes: libc write, execve, open64; truth: sys_enter_write/execve/openat.

R1 runc clears runc init's environment: init_env_has_ld_preload=0 on every bpftime leg (only _LIBCONTAINER_* names).
R2 hence on every bpftime leg, 0 probe pairs for truth comms of runc init / container processes ("runc:[...]", "true"),
   while Kc pairs > 0 there (nsexec's libc open/write); wrong-ID records 0 on every leg (nothing recorded to be wrong).
R3 the runc parent (Go) makes its system calls without libc: under Kc and bpftime legs alike, pairs for comm "runc"
   are a small fraction of its truth records (< 10%).
G1 Go children exec without running libc code: 0 wrong-ID records on every leg for exec/open/write.
G2 the cgo calls in the launcher pair on every leg (about 200 per run for write to /dev/null), all with right IDs
   (cgo threads are pthreads).
G3 echo's own write records pair on every leg with right IDs (fresh image after exec).
P6 every item ok (no hang, no leftover cgroup, shm or runc container); host network unchanged (ip -br link/addr/route
   identical before and after).
Reading fixed in advance: if R1/R2 hold, the paper says preload-based runtimes do not reach runc init at all (kernel
eBPF does), not that careful mode misses it; if G1 holds, Go launchers produce no wrong records for libc probes.

## Addendum after smoke1 (Kc, Dallpc x R, G; 1 run), before the full run (2026-12-09)
Smoke showed that runc.sh's own helpers (dash spawning sed, tr, grep, mkdir, dirname, basename, env by vfork) carry the
known launcher harm (93 wrong exec records under Dallpc, comm "sh"). Analysis therefore groups truth comms: runc group =
runc, runc:[0:PARENT], runc:[1:CHILD], runc:[2:INIT], memfd:runc_clon, exe; driver group = everything else in R.
R2/R3 are judged on the runc group only; the driver group is reported separately and is not part of the runc claim.
