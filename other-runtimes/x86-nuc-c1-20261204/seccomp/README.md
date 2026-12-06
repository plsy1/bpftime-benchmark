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

## 12-06: hazards, cost against the system-call rate, and SECCOMP_RET_TRAP + IP allowlist (reviewer A, W3)
Predictions: bpftime-x86-runs/paper-20261124/e5/PREDICTIONS-v9.md (sha 1d27672f..., 21:32:41, before any run).
New: libidc mode 3 (idc.c; v2 kept as idc.c.v2): the same calls hit SECCOMP_RET_TRAP unless issued from a trampoline
page at a fixed address (instruction-pointer allowlist); the SIGSYS handler marks the caches stale and resumes the thread
at a per-call-site trampoline (syscall; movabs ret,%r11; jmp *%r11), which also serves clone children. rt_sigprocmask
is trapped too and SIGSYS removed from the set (glibc blocks all signals around clone3 in pthread_create and
posix_spawn; a trap while SIGSYS is blocked is fatal). Mode 1 now uses Tern's fixed helper by default (dsec2).

### Hazards (hazards.c, hz-late.c; hazards-r1.txt)
| test | mode 1: user notification + supervisor | mode 3: TRAP + allowlist, in-process |
|---|---|---|
| supervisor killed | fork, prctl: ENOSYS; exit_group fails too: the process dies of SIGSEGV at exit (rc 139) | no supervisor |
| installer exits, a sibling exits, survivor forks 3 s later | ok (helper stayed) | ok |
| exec of a program without the agent | runs (filter and no_new_privs inherited: Seccomp 2, NoNewPrivs 1) | killed by SIGSYS at its first trapped call |
| exec with the agent preloaded | runs | runs (fixed trampoline address, inherited filter) |
| setuid sudo after the filter | refuses: "no new privileges" | killed by SIGSYS (no agent in sudo) |
| second NEW_LISTENER filter (a container runtime) | EBUSY | allowed |
| application resets SIGSYS to SIG_DFL, then forks | ok | killed by SIGSYS |
| glibc setresuid with 3 threads | ok | ok |
| Speculation_Store_Bypass under the filter (6.12, ssb=prctl) | thread vulnerable (not forced) | same |
| dlopen after 3 threads exist (TSYNC) | every thread Seccomp 2; fork from a thread right | same |
| real program: git status with submodules | runs | child killed: git resets all handlers, then rt_sigprocmask traps |
Exactness (exact, user and root; exact-mode3-r1.txt): mode 3 = mode 1, wrong only for /proc comm writes.

### Costs (run-pinned2.sh: measure lock, CPUs 2/4/6 at 3.5 GHz, 10 rotated rounds; cost2-r10.csv, analysis2-r10.txt)
| | mode 0 (no filter) | mode 1 | mode 3 |
|---|---|---|---|
| query | 6.7 ns | +0.4 | +0.4 |
| untrapped system call (getppid) | 86.5 ns | +19.7 ± 1.2 | +19.1 ± 0.9 |
| trapped prctl(PR_SET_NAME) / setresuid | 0.17 / 0.09 us | +8.5 us | +1.4 us |
| fork + exit + wait | 66.5 us | +23.5 us | +18.6 us |
Mode 1's trapped cost is 8.5 us with Tern's helper, which reads /proc/<tid>/status for the thread group on every
notification; the 12-04 figure (+3.0 us) was the earlier in-library supervisor without that read.
Overhead against the system-call rate (loop of W work + getppid): 22% at 11.5 M calls/s, 17-19% at 8.7 M/s, about 5%
at 3.9 M/s, within noise (<= 1-4%, CIs up to ±12%) at 1.3 M/s and below; about 19-21 ns per call throughout.
Programs (ratio to no preload; mode 0 = preload without filter 0.99-1.03):
| program | system calls (rate) | mode 1 | mode 3 |
|---|---|---|---|
| dd bs=1 count=1M | 2.0 M (7.5 M/s) | 1.150 ± 0.004 | 1.153 ± 0.011 |
| find /usr -name '*.h' | 0.44 M (1.3 M/s) | 1.028 ± 0.004 | 1.025 ± 0.003 |
| tar cf /dev/null /usr/include | 42 k (1.0 M/s) | 1.088 ± 0.025 | 1.044 ± 0.014 |
| git status (bpftime tree, submodules) | 19 k | 1.321 ± 0.037 (each child git starts a supervisor that cannot take the slot) | fails 10/10 |
Against v9: all hazard cells as predicted or in the uncertain direction (orphan ok, setxid ok); not predicted: git's
child killed under mode 3, and mode 1's trapped cost (8.5 us, not 3 us). Costs otherwise as predicted.
