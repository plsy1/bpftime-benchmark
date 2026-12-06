# Predictions v9 (2026-12-06, written after building libidc mode 3 and the hazard programs, before running either):
# reviewer A W3 — hazards and cost of seccomp change notification, against SECCOMP_RET_TRAP + IP allowlist.
Code: c1-hidden-tax/seccomp (idc.c mode 1 = user notification with Tern's helper, mode 3 = TRAP + allowlist and an
in-process SIGSYS handler; hazards.c; hz-late.c).

## Hazards (hazards <test>; mode 1 / mode 3)
| test | mode 1 (user notification) | mode 3 (TRAP + allowlist) |
|---|---|---|
| supdeath: supervisor killed | fork and prctl fail with ENOSYS; a child's _exit: exit_group fails, glibc falls through to exit, also trapped, then hlt: the child dies by SIGSEGV | n/a (no supervisor) |
| orphan: installer exits, a sibling exits, survivor forks after 3 s | uncertain: the helper may leave (bare POLLHUP + installer gone + 1 s idle), then ENOSYS | ok |
| exec_plain (no preload) | sh runs, child-ok, Seccomp 2, NoNewPrivs 1 | sh is killed by SIGSYS at its first trapped call |
| exec_pre (preload kept) | as exec_plain | sh runs (fixed trampoline address; inherited filter allows it) |
| nnp: setuid sudo after the filter | sudo does not gain root (no_new_privs): fails | same |
| listener: second NEW_LISTENER filter | EBUSY | allowed (mode 3 takes no listener) |
| sigsys: app resets SIGSYS to SIG_DFL, then forks | ok | killed by SIGSYS |
| setxid: glibc setresuid with 3 threads | ok | uncertain: the setxid handler may run with SIGSYS blocked (forced default: killed) |
| ssbd | Speculation_Store_Bypass not forced by the filter on 6.12 ("thread vulnerable" or the global state) | same |
| hz-late: dlopen after 3 threads exist | every thread Seccomp 2 (TSYNC); late fork child right | same |

## Exactness (exact, IDC_MODE=3, user and root): same cells as mode 1 (README table): only /proc comm writes wrong.

## Costs (pinned, 10 rotated rounds; ns per op)
- untrapped system call: mode 3 within a few ns of mode 1 (+18 ns over no filter; filter differs by two compares).
- trapped call: mode 3 1-2 us (SIGSYS delivery + sigreturn + one more system call), below mode 1's 3 us.
- query: equal (same cache).
- rate sweep: overhead fraction = 18 ns x system calls per second (within a factor of 1.5); dd bs=1 (system-call
  bound) pays 10-20%; nginx about 1-2% (earlier measurement).
