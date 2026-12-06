# Predictions v8 (2026-12-06, before any run): reviewer A W4 — (A) how often real software takes the paths a cache
# cannot see, (B) execution-context answers inside PID and user namespaces.

## A. Frequency survey (c1-hidden-tax/freq/survey.bt, system-wide kernel tracing, read-only)
Classes: fork_libc, fork_nohandler, vm_child(_tls), vfork_sys, thread_libc, thread_raw, rename_prctl, rename_proc,
setid_libc, setid_raw (definitions in survey.bt). Dominant class predicted per workload (others reported as found):
| workload | predicted |
|---|---|
| python3 subprocess.run x N, os.fork x N/10 | vfork_sys (N); fork_libc (N/10) |
| bash pipelines and $(...) | fork_libc |
| make -j4 (libbpf src) | vm_child or vfork_sys from make (posix_spawn) and the gcc driver; fork_libc from sh |
| git (clone local, status, log, commit) | fork_libc (uncertain: run-command may use vfork/posix_spawn) |
| node child_process.execFileSync x N | uncertain (libuv) |
| java ProcessBuilder x N + 4 named threads | vm_child (posix_spawn of jspawnhelper); thread_libc; rename_prctl |
| rust Command x N + 4 named threads | vm_child (posix_spawn); thread_libc; rename_prctl |
| go exec.Command x N (static) | vm_child from outside libc (raw clone CLONE_VM|CLONE_VFORK); thread_raw |
| go exec.Command x N (cgo, dynamic) | vm_child; thread creation via pthread_create (thread_libc) |
| docker run --network=none <image> true | thread_raw (Go daemons); fork_nohandler / vm_child and setid_raw from runc |
| nginx start, 3 reloads | fork_libc; setid_libc (workers as nobody) |
| background, 10 min idle | few events; Go daemons (tailscaled) thread_raw |
Reading: vm_child/vfork_sys children run on the parent's TLS until exec (Table 3 "vfork child"); fork_nohandler children
keep a cache unless the runtime is absent (static binaries cannot preload an agent); thread_raw is Table 3's raw thread.

## B. Namespaces (E5 targets under unshare; reference = the kernel tool's record at the same seq and point)
Legs: K; Ol; Ol+BPFTIME_HOST_PROCFS=/proc; Dall; Dall+BPFTIME_HOST_PROCFS=/proc;
Dall+BPFTIME_CAREFUL=1+BPFTIME_SECCOMP_NOTIFY=1; Dall+BPFTIME_DIAG_EXACT=1.
Settings:
- P1 own PID namespace and own /proc (container-like: unshare --pid --fork --mount-proc).
- P2 own PID namespace, host /proc (unshare --pid --fork).
- U1 own user namespace (unshare --user --map-user=1000 --map-group=1000 as root: inside uid 1000 = outside 0).
Scenarios: W1, W2, W3, W5, W6, W8a, W8b (no credential changes: W7* need other uids); W1 is the control.
Predictions (fields wrong on bpftime legs vs the kernel; all K-vs-K checks trivially equal):
| setting | Ol, Dall, Dall+CS, Dall+EXACT | Ol/Dall + HOST_PROCFS |
|---|---|---|
| P1 | tgid, tid at every point of every scenario, the control included | same as without (host /proc not visible: NSpid has one level) |
| P2 | tgid, tid everywhere | control right; the Table 3 cases as in the initial namespace (W2/W3/W5/W6 still wrong) |
| U1 | uid, gid everywhere (namespace-local 1000 vs 0); tgid/tid as in Table 3 | same |
- Dall+EXACT ignores HOST_PROCFS (getpid/gettid): wrong everywhere in P1 and P2 (not listed as a leg with HOST_PROCFS).
- comm as in the initial namespace (comm is not namespaced).
- Uncertain: the agent may fail to start inside U1 (shm owner mapping); then the leg is void, not a prediction failure.
