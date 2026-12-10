# Candidate 1: the same "hidden tax" in other in-process runtimes (x86 NUC, 2026-12-04)

Question: does the five-kinds / three-options account of userspace eBPF predict where *other* in-process runtimes are inexact and what they pay?

Machine: i5-1240P, Linux 6.12.113 (Debian 13), glibc 2.41. LTTng-UST 2.13.9 / lttng-tools 2.13.15 / babeltrace2 2.1.1, uftrace 0.17 (Debian packages). CPU frequency NOT pinned (powersave, turbo up to 4.4 GHz); costs are ns on CPU 2 under taskset, comparable within this run only.

## Exactness (lttng/main.c, uftrace/ut.c): kernel answer from raw syscalls vs the runtime's answer

| scenario | LTTng-UST vtid/vpid | LTTng-UST procname | LTTng-UST vuid | uftrace tid | Tern (paper §4.5) |
|---|---|---|---|---|---|
| main thread, pthread, glibc fork | ok | ok | ok | ok | ok |
| vfork child | WRONG (parent's tid, pid) | ok | ok | ok (wraps vfork) | wrong (item 1) |
| _Fork child | WRONG (parent's) | ok | ok | WRONG (parent's tid; "inverted time: broken data?") | wrong |
| raw clone, fork-like | WRONG (parent's) | ok | ok | WRONG (parent's) | wrong |
| raw CLONE_VM thread (shares TLS) | WRONG tid | ok | ok | WRONG (parent's) | wrong |
| cold raw thread in fresh child | event LOST, not reported | | | event LOST | wrong tid |
| rename: prctl / pthread_setname_np / /proc comm | ok | WRONG (all three) | | n/a | wrong (item 4; careful mode fixes the first two) |
| libc setresuid after warm cache | | | ok (invalidated) | n/a | ok |
| raw setresuid syscall after warm cache | | | WRONG (stale 0) | n/a | wrong (item 2) |

LTTng-UST run with LD_PRELOAD=liblttng-ust-fork.so (the documented setup for forking apps). Without the preload, the trace of the same program is unreadable after 13 records (babeltrace2: "no event record class exists with ID 1000"), i.e. children wrote into the parent's buffers.

## Cost (lttng/cost.sh, 5 rotated reps, 2 M events each, median ns per event, CPU 2)

none 79.2; +vpid 86.7; +procname 86.9; +vuid 87.9; +vtid 88.4; all five 108.2. One getuid system call alone: 65.4; gettid: 67.8.
=> each cached context field costs 7-9 ns, an eighth of a system call: LTTng-UST takes option (b) for kind 1, and pays for it in exactness exactly where the account predicts.
(perf:thread:cycles context: not measured; perf_event_paranoid=3 on this host.)

## Kind 3 (uftrace/ut3.c): uftrace checks string arguments against a cached map of readable regions
uftrace 0.17 (record.c check_mem_region) caches readable ranges of /proc/self/maps and never invalidates on munmap/mprotect (option (b), a cache).
Test: f(p) with p in a fresh page, munmap, f(p) again (the program never dereferences p). Untraced: runs to completion. Under `uftrace record -A f@arg1/s`: SIGSEGV inside the tracer, traced process killed. Predicted by the account: a cached answer to kind 3 is unsafe exactly when the mapping changes outside the cache's view.

## Kind 4 (LTTng-UST): drops reported exactly
Discard-mode channel, 2 sub-buffers of 4 KiB, 2.1 M events emitted: 633,909 recorded + 1,466,091 reported discarded = 2,100,000 exactly. Runtime-owned state (its buffers): emulation is exact, as in Tern.

## Mechanisms (source study, scratchpad c1src: lttng-ust 2.13.10, uftrace v0.17, gVisor go@b0a6991)
- LTTng-UST: vtid TLS cache, vpid/vuid process-global caches, procname TLS cache never refreshed ("set the name before the first event"); resets only in liblttng-ust-fork.so wrappers (fork, clone without CLONE_VM, setns, unshare, set*id); vfork, _Fork, raw clone syscalls not wrapped; no pthread_atfork. Kind 2: per-CPU buffers via sched_getcpu (rseq in glibc >= 2.35) + LOCK cmpxchg (exact, paid in atomics). Kind 4: writer wakes consumer with a 1-byte pipe write per sub-buffer; drop counters in packet headers. Kind 5: vDSO clock. Kind 3: none (bad pointer crashes the app).
- uftrace: tid in TLS, records carry no tid (buffer per tid); pthread_atfork + PLT hook on vfork; _Fork/raw clone miss both. Kind 4: FIFO message per full buffer, buffers grow instead of dropping, losses reported. Kind 5: vDSO clock. Kind 3: maps cache (above).
- gVisor (from source; measured below): getpid/getuid trap to the Sentry (option (a), exact); clock_gettime from gVisor's own vDSO + parameter page (option (c)); getcpu traps and returns a virtual CPU; rseq returns ENOSYS under systrap.
- Others, from source only: async-profiler and Perfetto call gettid per sample (option (a)). DynamoRIO: measured below.

## gVisor (gvisor/gbench.c, static; runsc release-20261130.0, systrap platform, `sudo runsc --network=none do`)
Download: storage.googleapis.com/gvisor/releases/release/20261130/x86_64/gvisor.tar.bz2, sha512 8f8f9763dc3d...2c2a55 (matched). Native vs gVisor, ns per call, three runs each (gvisor/reps.txt), CPU 2(-3), clock not pinned:

| query | option in gVisor | native | gVisor | ratio |
|---|---|---|---|---|
| getpid / gettid / getuid | (a) trap to the Sentry, exact | 66-74 | 2,524-2,558 | about 36x |
| clock_gettime(MONOTONIC) | (c) gVisor's own vDSO + parameter page | 11.6-11.8 | 15.1-15.2 | 1.3x |
| sched_getcpu | glibc rseq registration fails (rseq: ENOSYS), so getcpu traps | 0.9-1.1 | 622-652 | about 600x |

Reading: where the emulated kernel exports the state (clock page), the query stays cheap; where it does not (identity), every query pays a trap; and losing one export (rseq) turns a 1 ns CPU-number read into a 0.6 us trap. Same account, a third structure (whole kernel emulated in userspace).

## DynamoRIO (dynamorio/; release 11.3.0-1 from GitHub, sha256 ae02049df5c4...ceed9, no published checksum)
A client (c1dr.c) prints DR's cached thread and process IDs (dr_get_thread_id, dr_get_process_id) at the probe function of the same scenario program as uftrace (non-PIE build).
- Exactness, 4 runs: every scenario that ran reported the kernel's tid and pid, including vfork, _Fork, raw fork-like clone, raw CLONE_VM thread and the cold raw thread. DR caches identity too, but sees every change because it intercepts every system call: option (b) made exact.
- Side observation: in each DR run one raw-thread scenario (7 or 8) never reached the probe at all (no output from the application either); natively all 10 run. Not investigated.
- Price (drbench.c, CPU 2, 3 runs, ns, native -> DR): getpid 67.5 -> 265.4, getuid 64.1 -> 264.5 (about 4x, the interception), a leaf call 0.46 -> 4.35 (code cache), clock_gettime 11.7 -> 13.4 (vDSO unaffected), sched_getcpu 0.94 -> 4.48.
Reading: a cache stays exact only if the runtime observes every event that changes the state; DR does, and pays about 200 ns on every system call of the application and a slower code path everywhere.

## Pinned rerun (rerun/, 2026-12-04): the numbers to use
Protocol: CPUs 2 and 4 pinned at 3.5 GHz with the paper harness (pin-cpus.sh: min = max, C6+ off; restored afterwards), measure lock held, 10 rounds, all 27 configurations in a seeded random order per round; CPU 2 measured at 3.499 GHz (3.485-3.515) by perf cycles/cpu-clock each round. Mean ± 95% t-CI over rounds; cycles = ns x 3.5. Full table: rerun/analysis-r10.txt; raw: rerun/r10.csv. Earlier unpinned numbers above are superseded.

| what | option | ns (± CI) | cycles |
|---|---|---|---|
| getpid / gettid / getuid, native | (a) system call | 84.7 / 85.3 / 81.2 (± ≤0.8) | 284-298 |
| process_vm_readv, 8 B, native | (a) checked read | 334.3 ± 2.0 | 1,169 |
| clock_gettime, native | (c) vDSO | 14.70 ± 0.05 | 51 |
| sched_getcpu, native | (c) rseq | 1.17 ± 0.01 | 4 |
| LTTng-UST event, no context | | 98.4 ± 0.2 | 344 |
| + vtid / procname / vuid (paired extra) | (b) cache | 10.8 ± 0.4 / 10.5 ± 0.6 / 9.6 ± 0.3 | 33-38 |
| + vpid (paired extra) | (b) cache | 13.8 ± 8.6 (one slow round) | |
| + all five (paired extra) | (b) | 36.8 ± 0.7 | 129 |
| uftrace, traced call (paired extra over -pg alone) | | 87.5 ± 0.4 | 306 |
| + read string argument (paired extra) | (b) cached maps check (unsafe after munmap) | 41.7 ± 0.7 | 146 |
| gVisor getpid / gettid / getuid | (a) trap to Sentry | 2,606 / 2,678 / 2,608 | about 9,100-9,400 |
| gVisor / native (paired GMR) | | 30.8x [30.4, 31.1] / 31.4x [30.3, 32.5] / 32.1x [31.6, 32.7] | |
| gVisor clock_gettime / native | (c) its own vDSO page | 1.29x [1.28, 1.29] | 66 |
| gVisor sched_getcpu / native | no rseq: trap | 868x [851, 886] (1,012 ns) | 3,542 |
| gVisor plain call / native | | 1.00x | |
| DynamoRIO getpid / getuid / native | (b) exact by intercepting every syscall | 3.94x [3.93, 3.96] / 4.09x [4.05, 4.14] (334 / 332 ns) | about 1,165 |
| DynamoRIO plain call / clock / getcpu, vs native | code cache | 9.54x / 1.15x / 4.72x | |

Readings, per option:
- (b) cache: one LTTng context field costs about a ninth of a system call (10 ns vs 81-85 ns), uftrace's cached readability check about an eighth of a checked read (41.7 vs 334 ns). Both are wrong or unsafe exactly in the cases of the exactness tables above.
- (b) exact by observing everything (DynamoRIO): every system call pays about 250 ns more and ordinary code runs about 9x slower.
- (a) where the "kernel" is itself in userspace (gVisor): a trap costs about 31x a native system call.
- (c) exported state stays cheap in every system (vDSO clock 1.15-1.29x native); removing one export (rseq in gVisor) makes the CPU number 868x dearer.

Raw data: lttng/traces/*.txt, lttng/cost-r5.csv, uftrace/truth.txt.

## What this directory holds
Sources, scripts, text results and the pinned rerun's raw CSV. Not included: compiled binaries, the binary CTF trace directories of LTTng (only their babeltrace2 text dumps, lttng/traces/*.txt), uftrace.data directories, the downloaded gVisor and DynamoRIO releases (URLs and hashes above), and the source checkouts used for the mechanism study (lttng-ust stable-2.13 = 2.13.10, uftrace v0.17, gVisor go@b0a6991). pin-state-*.txt record the CPU settings before pinning; both were restored.

## Added 12-04/05
- `seccomp/`: libidc, an identity cache kept exact by seccomp user notification (IDC_MODE 0 cache + fork/set*id wrappers,
  1 seccomp notification, 2 a system call per query), its exactness test, pinned unit costs and untraced-nginx runs
  (README.md, analysis-r10.txt). The supervisor is helper-dbg.c (Tern's bpftime-notify-helper with debug output).
- `lttng-e2e/`: LTTng-UST 2.13.10 tracing SSL_read/SSL_write in nginx, its four context fields read from libidc in each
  mode; pinned 10-round rotated run (README.md, r10.csv, analysis-r10.txt). `lttng-ust-2.13.10-c1.patch` is the diff
  against `lttng-ust-base.txt` (the libidc delegation and a fix of LTTng-UST's environment cache, which kept pointers
  that nginx's process-title code overwrites, so a forked worker never registered with a per-user session daemon).
  Not included: traces, the nginx access logs and the self-signed test key.

## Added 12-06 (reviewer A W3, W4)
- `freq/`: how often real software takes paths a cache cannot see. survey.bt (system-wide kernel tracing, read-only),
  run-battery.sh (each workload in its own cgroup), workload sources in w/ (binaries not included), results r1/
  (SUMMARY.md, analysis.txt, events.txt). Predictions: uprobe/x86-nuc-paper-20261125/E5/PREDICTIONS-v8.md part A.
- `seccomp/` 12-06: libidc mode 3 (SECCOMP_RET_TRAP + instruction-pointer allowlist, in-process SIGSYS handler),
  hazard tests (hazards.c, hz-late.c, hazards-r1.txt), exactness (exact-mode3-r1.txt), pinned costs and the rate sweep
  (cost2-r10.csv, analysis2-r10.txt); README.md last section. Predictions: E5/PREDICTIONS-v9.md.
- `e2e-others/` (12-07): end-to-end tax in nginx for DynamoRIO, uftrace and gVisor (README.md). Binaries and tools not included.
- `fair-kernel-vm/` (12-07): Linux 6.12 with endbr64 emulated (patch + run-time switch) in a VM, the harness image as root; checked Tern 1.022x the batched kernel without the single step (README.md). Kernel source, image and root filesystem not included.

## Added 12-10 (submission freeze, data from 12-08..12-09)
- `kind3/`: kind-3 safe reads by fault report: safety tests S1-S3, predictions PREDICTIONS-k3.md (sha 0d0e43d4); the nginx sessions are uprobe/x86-nuc-paper-20261125/K3*. FREEZE-NOTE.md: dsig.diff is now commit 68aee53e.
- `rewrite/`: zpoline rewrite interception (libidc mode 4) with predictions PREDICTIONS-rw.md; the VM runs are in `vm-rw-20261208/`.
- `vm-calib-20261208/`, `vm-sig-20261209/`, `vm-trap-20261209/`, `vm-rw-20261208/`: VM sessions in the layout of `fair-kernel-vm/` (calibration, fault-report reads, probe-site trap cost, rewrite). Kernel source, images and network records not included.
- 12-10: raw traces behind the cross-runtime exactness claims: `lttng-e2e/exact/traces/`, `lttng/traces/{root-fork,root-fork2,user-fork,user-nofork,drops}/` (CTF; the 15.5 MB drops stream stays on the NUC, see RAW-TRACES-NOT-COPIED.txt) and `uftrace/uftrace.data/` (incl. info with exit_status 11). Checksums: RAW-TRACES-SHA256SUMS.
