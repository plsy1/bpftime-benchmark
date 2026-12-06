# Exact identity cache via seccomp user notification (x86 NUC, 2026-12-04)

Idea (from mock reviewer A, round 4): a cache can stay exact without exported state if the kernel tells the runtime when the state changes. A seccomp filter sends only the rare calls that change identity (clone, clone3, fork, vfork, execve(at), exit, exit_group, set*id, setgroups, prctl(PR_SET_NAME), unshare, setns) to a supervisor process (SECCOMP_RET_USER_NOTIF); the supervisor marks the caller's caches stale (process_vm_writev of an epoch, plus "shared-TLS" / "vfork pending" flags for CLONE_VM children without their own TLS) and lets the call continue (SECCOMP_USER_NOTIF_FLAG_CONTINUE). Every other system call passes the filter.

libidc.so, IDC_MODE: 0 = per-thread cache, fork handler + libc set*id wrappers (as Tern / LTTng-UST); 1 = same cache, seccomp invalidation; 2 = system call per query.

## Exactness (exact.c; user and root; mode 1 repeated 3x as root)
| case | mode 0 | mode 1 (seccomp) | mode 2 |
|---|---|---|---|
| main, pthread, glibc fork, libc setresuid (controls) | ok | ok | ok |
| vfork child (and parent after) | WRONG tid,pid | ok | ok |
| _Fork child | WRONG tid,pid | ok | ok |
| raw fork-like clone child | WRONG tid,pid | ok | ok |
| raw CLONE_VM thread, and its process after | WRONG tid | ok (falls back to system calls) | ok |
| cold raw thread: parent after | WRONG tid | ok | ok |
| prctl rename / pthread_setname_np | WRONG comm | ok | ok |
| write to /proc/self/task/*/comm | WRONG comm | WRONG comm (not visible to the filter) | ok |
| raw setresuid | WRONG uid | ok | ok |
| raw setresuid in one thread, other thread reads | ok / WRONG (main) | ok | ok |

## Costs (cost-runner.sh + run-pinned.sh: CPUs 2/4/6 pinned 3.5 GHz, measure lock, 10 rotated rounds; analysis-r10.txt)
| op | mode 0 | mode 1 | mode 2 | mode 1 - mode 0 (paired) |
|---|---|---|---|---|
| query: one tid + one uid lookup | 6.62 ns | 7.17 ns | 170.3 ns | +0.55 ± 0.01 ns |
| untrapped system call (getppid) | 87.2 ns | 105.6 ns | 87.2 ns | +18.4 ± 0.7 ns |
| prctl(PR_SET_NAME) (trapped) | 0.17 us | 3.23 us | 0.17 us | +3.06 us |
| setresuid (trapped) | 0.09 us | 3.12 us | 0.09 us | +3.03 us |
| fork + exit + wait | 66.5 us | 73.2 us | 64.5 us | +6.7 ± 1.6 us |

## nginx, untraced, 16 B, one worker on CPUs 2+6, wrk -t4 -c100 -d10 on E cores (nginx-run.sh in bpftime-ssl-nginx:x86-20261026, 10 rotated rounds)
none 96,701 rps; libidc mode 0 (no filter) 97,220; seccomp filter 95,528.
seccomp / none = 0.9879 [0.9795, 0.9964]; seccomp / mode 0 = 0.9826 [0.9755, 0.9897]. nginx master confirmed Seccomp: 2, filters: 1 in all 10 seccomp runs.

## Reading
An exact execution-context cache costs 0.55 ns more per query than an inexact one and about 1-2% of an untraced, system-call-heavy nginx (the filter's 18 ns on every other system call), against a system call per query (85 ns each; in Tern's nginx runs, exact answers by system calls cost 1.58 us per event, x86-facts). Remaining gaps: writes to /proc comm files; CLONE_VM children without their own TLS force system calls; one seccomp listener per filter chain (conflicts with other user-notification supervisors); needs no_new_privs or CAP_SYS_ADMIN; each identity-changing call pays about 3 us.
