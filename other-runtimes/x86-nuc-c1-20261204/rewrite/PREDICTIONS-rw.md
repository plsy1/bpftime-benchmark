# Predictions: rewrite-mode interposition as a userspace exact option (2026-12-08, before any run of mode 4)
Reviewer A round 8, W1 / get-to-4 item 1. Only mode 0 and 3 were run on the host (sanity of exact4 and late, matching the
12-06 README); mode 4 has not run anywhere.

Mechanism (mode 4): zpoline (github yasukata/zpoline @ 56aec87, unmodified, SUPPLEMENTAL__REWRITTEN_ADDR_CHECK on) rewrites
every syscall/sysenter instruction in the code mapped when it starts to `call *%rax` into a trampoline at page 0; our hook
(idc-zphook.c) marks libidc's caches stale before the same identity calls as modes 1/3, in-process, then issues the call.
No kernel help, but page 0 must be mappable: vm.mmap_min_addr=0 (a system-wide root sysctl). Run in the 6.12 VM (no NIC,
host root read-only over 9p, guest-only sysctl), so the host is not changed.

## Exactness (exact4 = exact.c with an optional vfork skip; late = identity changes from code the rewriter never saw)
- Table 3 cases, mode 4: as modes 1/3 (all ok except /proc comm write) for _Fork, raw fork-like clone, raw CLONE_VM
  thread (shared_tls fallback), cold raw thread, prctl and pthread rename, raw setresuid, per-thread creds.
- vfork (scen 4/104): zpoline routes glibc's vfork through call frames on the shared stack; the child unwinds them and
  reuses the stack, so the parent crashes on return from the call (p = 0.6) or the case works (p = 0.4).
- late (scen 31-36: dlopen'd library and JIT page issuing prctl rename, raw fork-like clone, raw setresuid): mode 4 WRONG
  in every one (p = 0.9); modes 1/2/3 ok; mode 0 WRONG (already seen on the host).

## Costs (VM, vCPU 0 = host CPU 2 at 3.5 GHz, 10 rotated rounds; modes 0/1/3/4 and zpoline without hook "zp")
- query: mode 4 within +-0.5 ns of mode 0.
- untrapped system call (getppid via libc syscall()): mode 4 - mode 0 = +8 to +30 ns (mode 1 about +19 on bare metal);
  zp alone within 3 ns of mode 4.
- trapped prctl(PR_SET_NAME) / setresuid: mode 4 adds 0.01-0.1 us (mode 1: 8.5 us, mode 3: 1.4 us on bare metal).
- fork + exit + wait: mode 4 adds 0-15 us (rewritten text pages are private copies).
- start-up of /bin/true: mode 4 adds 20-300 ms (disassembling every executable mapping).
- nginx (16 B, one worker on vCPUs 0-1, wrk -t4 -c100 on vCPUs 3-6, 10 s): mode 4 / none = 0.97-1.00; mode 1 / none
  about 0.988 as on bare metal (0.97-1.00).
- nginx worker Private_Dirty: mode 4 adds 0.5-5 MB over mode 0 (rewritten libc/libssl/nginx text).

## Reading planned
If mode 4 is exact on Table 3 and cheaper than notification, the thesis must say: userspace rewriting is exact for code
present at start, at the price of a system-wide sysctl and page 0; it misses code loaded or generated later (late cases),
which only the kernel sees (seccomp, Syscall User Dispatch). If vfork breaks, that is a further hazard of rewriting.
