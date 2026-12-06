# Frequency survey r1 (2026-12-06, x86 NUC): how often real software takes paths a cache cannot see

Predictions: bpftime-x86-runs/paper-20261124/e5/PREDICTIONS-v8.md part A (fixed 21:11:00, before the run).
Method: survey.bt (system-wide kernel tracing, read-only; classes in its header), run-battery.sh (each workload in its
own cgroup; N = 200 spawns per language), 10 min of idle background; analyze.py -> analysis.txt. Excluded: the
wrapper's own sudo and this measuring session's processes.

| workload | how children/threads are made | renames / credentials |
|---|---|---|
| python3 subprocess (3.13) | 200/200 vfork system call (shares the parent's memory and TLS until exec); os.fork: libc fork | - |
| bash | 1001 libc fork | - |
| make -j4 (libbpf) | 96 posix_spawn-style clones (CLONE_VM, no TLS of their own) + 2 vfork; 4 libc fork | - |
| git | 93 libc fork | 2 writes to */comm |
| node | 200 libc fork | - |
| java (OpenJDK 21) | 200 posix_spawn-style; threads via pthread_create | 423 prctl renames (every JVM thread) |
| rust 1.85 | 200 posix_spawn-style; threads via pthread_create | 4 renames (named threads) |
| go 1.24, static | 201 posix_spawn-style from outside libc; raw threads | - |
| go 1.24, cgo | 201 posix_spawn-style; threads via pthread_create | - |
| nginx start + 3 reloads | 9 libc fork (sh: 10 vfork) | 24 libc set*id |
| docker run x3 | runc: 6 forks without libc's handlers, raw threads, 39 posix_spawn-style | runc: 9 raw set*id, 9 renames |
| idle background (10 min) | tailscale (static Go): raw threads; systemd: 12 forks without libc's handlers; sh: vfork | sshd-session: 8 set*id not inside a libc wrapper (not verified) |
Predictions met except node (uncertain in v8: libc fork) and git (fork, as predicted; 2 comm writes not predicted).
Reading: in five of the eight language runtimes tried (Python, make, Java, Rust, Go) the default way to start a program
creates a child that runs on its parent's memory and thread-local storage until exec, the Table 3 "vfork child" case;
JVM threads rename themselves; container runtimes (runc) change credentials with raw system calls. Whether a tracer is
wrong also needs a probe to fire in that window (e.g. on the child's dup2/close/execve before exec).
