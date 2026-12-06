# E5 predictions, addendum v6: kernel change notification through seccomp (Dsec; written before any Dsec run)

Written 2026-12-04, after building Dsec/Dsecpc (ladder/dsec-6b6b247e @ e03e088f = Dnext 6b6b247e + BPFTIME_SECCOMP_NOTIFY)
and before any run with them. Does not replace v1–v5. e5target, e5tool and the scenarios are unchanged (v4's binary).

## The mode

BPFTIME_SECCOMP_NOTIFY=1 (with BPFTIME_CAREFUL=1): the agent spawns bpftime-notify-helper and installs a seccomp filter
(NEW_LISTENER, TSYNC) that sends clone, clone3, fork, vfork, execve(at), exit, exit_group, set*id, setgroups,
prctl(PR_SET_NAME), unshare, setns to the helper (SECCOMP_RET_USER_NOTIF). The helper bumps bpftime_kernel_notify.epoch in
the caller (process_vm_writev), sets `uncached` after a CLONE_VM clone without CLONE_SETTLS or an execve, counts vfork-like
children, and continues the call. Identity, careful comm and (per-thread, in this mode) credential caches are valid while
their epoch plus that epoch is unchanged.

## Legs (one Dsecpc binary)

1. K
2. Dsecpc+BPFTIME_CAREFUL=1 (the mode off: must equal I8/I8v's CAREFUL column)
3. Dsecpc+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1

## Predictions (fields that mismatch truth; "-" = none)

| Scen | K | 2: CAREFUL | 3: CAREFUL+SECCOMP |
|---|---|---|---|
| W1, W2, W3, W3c, W5, W6, W6t, W6tc, W7g, W8a, W8b, W12 | - | - | - |
| W7r (raw setresuid, single thread) | - | p1 uid, gid | - (setresuid notified) |
| W7t (raw setresuid in one of 2 threads) | - | p1 uid, gid | - (per-thread credential cache, each thread refills its own) |
| W8c, W8d (/proc comm write) | - | p1 comm | p1 comm (a write to a /proc file is not a notified call) |
| W5r (raw clone child) | - | p1 tgid, tid | - (clone notified: epoch bumped before the child exists; the child's pid is not the process's, so it reads its own ids uncached) |

Counts: N/N at a predicted point, 0/N (≤ 3/N) elsewhere. Additional expectations:
- Every leg-3 target logs "Kernel change notification: on (1)"; the targets' /proc status shows Seccomp 2.
- If the agent logs "off" (negative code) the leg is void (not a prediction failure).
- Uncertain: W7t can hang in Gum's allocator after fork from a multithreaded target (pre-existing, I8v); counted as in I8v.
