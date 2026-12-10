# Predictions E5-harm (2026-12-08, written after building e5/harm, before ANY run including smoke)

Question (reviewers A W2, B W5, C W4): in real launchers, how many records does each answer get wrong, against the
kernel? E5-real (11-27) counted only libc write and found IDs right everywhere (comm wrong via the basename shortcut).
Here: probes on libc execve (execsnoop-like), open64 (opensnoop-like) and write, truth = sys_enter_execve /
sys_enter_openat / sys_enter_write in the workload's cgroup; pairing on arguments only (no identity field).

Workloads (as root, like E5-real): M make -j4 of libbpf src (posix_spawn in make and gcc); P Python subprocess.run x200
(vfork) + 20 shell=True + 20 os.fork; J OpenJDK 21 ProcessBuilder x100 from two named threads (posix_spawn of
jspawnhelper); B bash loop with libc fork (control). Legs: Kc kernel uprobe (pairing control); Ol current bpftime;
Dallpc Tern cache; +CAREFUL; Dviewpc careful+view; +CAREFUL+SECCOMP_NOTIFY (notification); +DIAG_EXACT (system call per
query). 3 runs, leg order shuffled per run and workload.

Mechanism used for the predictions (paper §5): a vfork/posix_spawn child runs on its parent's TLS until exec, so a
cache warm in the parent thread gives the child the parent's tgid/tid. Tern never fills its cache in such a child
(PID check), so a cold parent stays right; current bpftime fills it, so after a cold spawn the NEXT child and the parent
read the first child's IDs. Careful mode interposes libc vfork/_Fork/clone/posix_spawn(p)/system/popen.

## P1 exec probe: share of paired exec records with a wrong tgid or tid (summed over 3 runs)
| leg | M | P | J | B |
|---|---|---|---|---|
| Ol | 50-100% | 70-100% | 40-100% | 0 |
| Dallpc (Tern cache) | 10-60% | 70-100% | 0-70% | 0 |
| careful, careful+view, notification, exact, Kc | 0 | 0 | 0 | 0 |
Wrong records are execve calls of children created by vfork/posix_spawn (incl. failed PATH-search attempts).

## P2 open probe: wrong tgid/tid <= 5% of pairs for Ol, <= 1% for Dallpc, 0 for the five other legs (opens rarely
happen between a vfork-like clone and exec).
## P3 write probe: tgid/tid wrong <= 5% for Ol, <= 1% for Dallpc, 0 for the others. comm wrong only where E5-real saw it:
M on Ol and Dallpc (roughly E5-real's 26%), 0 on careful legs; P, J, B about 0.
## P4 uid/gid: right in every record of every leg (no credential changes in these workloads).
## P5 pairing: 0 ambiguous; unpaired probe records <= 0.1% per leg; 0 map insert failures.
## P6 operation: all 7 legs complete all 4 workloads with rc 0 (the notification leg sets no_new_privs; none of these
workloads needs setuid). Unknown, not predicted: whether running the hook inside a vfork child disturbs the parent (a
crash or hang would be recorded as a harm of its own).

Reading fixed in advance: if P1 holds, routine launchers make an execsnoop-style tool record the parent's PID for most
program starts under caches, while every libc-level or kernel-helped option is right; harm on write/open is small.
