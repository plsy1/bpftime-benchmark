# ATC 2027 measurement campaign, x86 NUC (2026-11-25 → 26)

Plan: paper-drafts/atc-2027/notes/eval-plan.md (the "eval plan"). Preregistration: `harness/PREREG-2.md` (frozen
2026-11-25 before C1), amendments `PREREG-2a.md` (margin base, 11-25) and `PREREG-2b.md` (Dn730 → Dn730f for M6 and
the Orin J13s supplement; frozen 2026-11-26 01:50:36, before the E4f gate), each with its `.sha256`.

Builds (binaries and sha256 in /home/y/src/bpftime-x86-runs/paper-20261124/builds, not committed; `scripts/build-arm.sh`,
LLVM 19 / clang-19 / gcc-13, LTO): K = kernel sslsniff; O = official 4708f409; Ol = upstream head 70f7bc1f (with the
#730 per-CPU exec lock); Ol730x / OlL3 / OlL3x730 = upstream ladders; L3port = official + ported patches; Dn / Dnpc /
Dxn = Tern c71a9987 unchecked / checked / exact; Dn730f = Tern + #730 lock with the inlined lookup fixed (ladder
1a2d42ec); Dnngp / dnngpctl = P13 ablation and its same-path control (ladder fa8d07d0 / c71a9987).
Harness: `harness/run_paper.py` (rows), `harness/session.sh` (guards), `plans/`, analysis `harness/analyze_paper.py`,
`harness/summarize_*.py`. sslsniff loaders: `sslsniff-src/` (s4 counting loader, s4lat2 latency loader, s4pb
SSLSNIFF_PB_PAGES, s4mp one -p per worker; BPF objects of s4pb/s4mp instruction-identical to s4).

Each session directory has rows.jsonl (one row per leg run), SUMMARY.md (results, readings and flags, each checked by
independent subagents with their own scripts; corrections are recorded in the summary), the analysis tables and the
session's check/exit files. Capture directories (cap/) stay on the NUC.

| session | what | summary |
|---|---|---|
| C1-20261125-try1 | exploratory 2×2 ladder (PREREG-2 §9) | C1 notes in paper-drafts x86-facts §19 |
| DX1 / DX2-20261125-try1 | Tern exact / per-stage checks | x86-facts §19 |
| J6x2-20261125-try1 | pin cost under a working set (x86) | x86-facts §19.3 |
| E3-20261125-try1 | latency / notification policy factorial | SUMMARY.md |
| E4/E4-20261125-try1 | per-CPU lost updates, #730 lock price | E4/E4-20261125-try1/SUMMARY.md |
| E4/E4f-20261126-try1 | Dn730f gate (PREREG-2b): 0/20 lost → passed | SUMMARY.md |
| E5/results | field-level identity audit, 2,970 cells all as predicted | E5-20261125-try1.SUMMARY.md |
| I3-20261125-try1 | payload sweep 1–256 KiB | SUMMARY.md |
| I9-20261125-try1 | co-location policy C | SUMMARY.md |
| RPR-20261126 / RPRA-20261126-try1 | probe-read gap = AOT cache's indirect helper calls | RPR-20261126/SUMMARY.md |
| P13-20261126-try1 | grace-period counter ablation | SUMMARY.md |
| I4-20261126-try1 | perf buffer size sweep at 256 KiB | SUMMARY.md |
| I2churn-20261126-try1 | map churn on 1/2/4/8 threads | SUMMARY.md |
| I2N-20261126-try1 | nginx with 2 workers (policy W2) | SUMMARY.md |
| N7-20261126-try1 | Fig. 1 stage ladder with real builds | SUMMARY.md |
| H7a-20261126-try1 | E7a: HAProxy 1 thread, 16 B and 4 KiB | SUMMARY.md |
| H7b-20261126-try1 | E7b: HAProxy 4 threads; Q1 Dn730f/OlL3 1.053 → not met | SUMMARY.md |
| E6-20261126-try1 | E6 P2′: 6 real tools × 9 backends; criterion met for K/Dn/Dnpc with the J2 tool list; upstream cannot load libbpf-tools funclatency, memleak stacks empty | SUMMARY.md (raw outputs > 5 MB not copied) |
| N2-20261126-try1 | real tools on multithreaded workloads T = 1/4/8; criterion met pooled, not per T; upstream bpftrace hist crashes/hangs under threads | SUMMARY.md |
| E5/results/I8-20261126-try1 | E5 rerun with Dnext careful mode (switch off = Dn; on: only declared W7r, W8c/d p1 left) | I8-20261126-try1.SUMMARY.md |
| DN1-20261126-try1 | Dnext careful mode on nginx: off ≡ Dn/Dnpc, on − off −0.004 / +0.016 µs/event | SUMMARY.md |
| P5a-20261126 (+ E5/results/I8v-*, M4-20261126-try1) | P5a kernel-view spike: hooks attach, I8v all as predicted, read 1.49 ns, nginx +0.011 µs/event; GO recommended | P5a-20261126/SUMMARY.md |
| I5-20261126-try1 | x86 18-tool audit (E12 protocol): Tern exact 12/18, official 10, upstream 10, kernel 14; JVM USDT tools fail under every bpftime build (Frida) | SUMMARY.md (outputs > 5 MB not copied) |
| I6-20261126 | memory from smaps_rollup of existing rows (agent +~10 MB shared per nginx worker; ≲ 0.3 MB/thread) | SUMMARY.md |
| E7bT-20261126-try1 | E7b real tools on 4-thread HAProxy: funclatency Dn/K 1.132 (exact); memleak Dn/K 0.258 (x86 stack walk) | SUMMARY.md |
| DS1-20261204-try1 (+ DS1smoke) | seccomp change notification in Tern (Dsec/Dsecpc): checked + careful + notification 1.215x Kb, +0.13 us/event over careful; exact by system calls +1.60 us | SUMMARY.md |
| U1-20261205-try1 (+ U1smoke) | unified session for the main table and Fig. 1: one Tern binary Dall/Dallpc (all modes as switches), n=20, 29 legs incl. stage ladders; Tern+seccomp / current bpftime (checked) 1.106 | SUMMARY.md, analysis.txt |

Deviations and notes:
- 2026-11-26 00:27:05–12: an ssh from the Jetson session overlapped I3 round 2 rep 9 leg K (I3 DEVIATIONS.md; no
  effect on the readings). Since then every status message to the Jetson states the NUC's state.
- Harness changes during the campaign, each with a `.pre-*` backup on the NUC: policy C (I9), stage S4pb (I4), stage
  S4mp and multi-worker nginx (I2, `nginx-2w.conf`, policy W2); the single-worker path is unchanged.
- E7 (H7a/H7b): HAProxy image bpftime-ssl-haproxy:x86-20261126 (R/docker-haproxy); harness server interface (run_paper.py vs .pre-e7); policy H4 uses CPUs of PREREG-2 §6's non-measured set, so its noisy_core check uses {5, 15} (post hoc). session.sh now logs every pinned CPU (.pre-pinlog).
- churnloop's thread cap was raised 6 → 16 for I2 (`churn/src/CHANGES-I2.txt`; target_func code identical to E11's).
- 2026-11-26 05:14–07:15: the CPU pin restore after I2churn failed (run-i2.sh listed SMT siblings; duplicate entries in
  pin-state.txt), leaving CPUs 0, 1, 3, 5, 7 at a fixed 3.5 GHz with C-states ≥ 2 off during I2N and N7 (measured CPUs
  were set by session.sh as usual). Likely trigger of the core-0 activity (2–16 % busy) seen only in those two sessions
  (rows flagged noisy_core, kept per PREREG-2 §6). Restored by hand; `harness/pin-cpus.sh` restore now takes the first
  entry of a duplicated key.
- Timers that affect measurement were paused for the campaign (only tailscale-watchdog active); restore with
  /home/y/src/bpftime-x86-runs/paper-20261124/timers-paused-20261125/RESTORE.sh.
- 2026-11-26: Tern patches for the paper live on local branches ladder/dnext-c71a9987 (6b6b247e, careful mode) and
  ladder/dview-6b6b247e (3499d664, P5a view); copies in patches/. Builds builds/dnext, dnextpc, dview, dviewpc.
- E6/N2 harness: e6/ (x86 port of J2: harness/audit.py + measure.py, mt workloads, sha lists; audit.py gained an E6_WL
  override after E6, kept as audit.py.pre-n2 on the NUC). The E5 runner gained the view legs and scenarios W7t/W5r
  (run_e5.py.pre-view, e5target.c.pre-view on the NUC).
- Found, not fixed (Tern): (1) memleak scales worst under threads (N2; x86 accurate backtracer per malloc, inferred);
  (2) fork from a multithreaded target then a new thread hitting a probe hangs on Gum's dlmalloc lock inherited locked
  (E5/results/I8v-20261126.SUMMARY.md, stacks w7t-fork-hang-stacks.txt); (3) bpftrace 0.23.2 BEGIN/END/printf do not
  work under bpftime (E6 port).
- E7b tool mode: run_paper.py --tool (backup .pre-e7b and .pre-e7bfix on the NUC), policy H4T (access log on fd 3,
  haproxy-t4-fd3.cfg), session.sh mounts /lt (libbpf-tools) and /rp (static wrapper) and checks their sha; bpftime tools
  use a 512 MB shm (container /dev/shm 1 GiB). I5: e6/builds-i5 adds the transformer and CLI for Ol, Dn, Dnpc
  (audit.py E6_BUILDS override; .pre-i5 on the NUC).


- 2026-12-04/05: kernel change notification (seccomp user notification) for Tern's identity caches: local branches
  ladder/dsec-6b6b247e (e03e088f, a8888d42 supervisor fixes; patches/dsec) and ladder/dall-a8888d42 (+ the two
  DIAG_EXACT commits, ffd8e69b; patches/dall). Builds builds/dsec, dsecpc (first helper), dsec2, dsecpc2, dall, dallpc.
  Exactness: E5/PREDICTIONS-v6 + results/I8s-20261204 (Dsecpc), PREDICTIONS-v7 + results/I9u-20261205 (Dallpc; W7t hang
  under DIAG_EXACT recorded as a deviation). Timers paused for DS1 and U1 and restored (timers-paused-20261204/-1205 on
  the NUC). U1's expectations plans/U1-EXPECT.md were hashed before the run (plans/U1.sha256); exploratory, not preregistered.
- 2026-12-06: namespace test (E5 targets in their own PID / user namespace; PREDICTIONS-v8 part B): E5/ns-run.sh,
  E5/compare_ns.py (reference = the kernel record), E5/results/NS-20261206.SUMMARY.md; run_e5.py gained the optional
  E5_TARGET_WRAP hook (unset: unchanged). Per-run dump directories stay on the NUC (e5/runs/NS-20261206-*).
- 2026-12-06: R1 kernel sslsniff on a BPF ring buffer (sslsniff-src/sslsniff-rb*.c, stage S4rb2; S4rb superseded:
  never drained under BPF_RB_NO_WAKEUP), R1-20261206-try1/SUMMARY.md. Uprobe cost by probe site: other-runtimes/
  x86-nuc-c1-20261204/trap (endbr64 single-stepped out of line: 1,392 ns vs 479 ns on an emulated push, 3.5 GHz).
- 2026-12-08..12-10 (committed in the 12-10 submission freeze; see ATC27-MANIFEST.md for which paper number comes from
  which file and build):
  - E5/harm (E5-harm 12-08, PREDICTIONS-harm sha 78f623c3) and E5/harmR (R 12-09, PREDICTIONS-R sha eef946ba): identity
    harm under caches in make, Python, Java, runc and a Go launcher. Raw dumps stored as *.dump.xz (COMPRESSED-DUMPS.txt).
  - K3smoke-20261209, K3-20261209-try1: kind-3 safe reads by fault report (build dsigpc, now commit 68aee53e; predictions
    in other-runtimes/x86-nuc-c1-20261204/kind3, sha 0d0e43d4). Build logs in K3-20261209-try1/logs.
  - BM3smoke-20261209, BM3-20261209-s1..s3, BM3-20261209-summary: bare-metal sessions pooled with U1 and K3, incl. the
    derived careful+notification+fault-report / Dall bound 0.9876 [0.9834, 0.9919].
  - CC-20261209 (per-CPU record mixing, CC-PREDICTIONS hashed) and CC-20261209-wrongimage (discarded run).
  - LY-20261209: layout-perturbed rebuild (DallpcL64), layout effect 0.6-0.95%.
  - EB-20261210: bare-metal endbr64 emulation with the endbr_emu module (preregistered, n=20): 59% [58, 60] of the
    saving; module source and the five VM validation rounds included.
  - harness/ synced (SYNC-20261210.txt): run_paper.py is now the EB version; run_paper.py.pre-eb is the version every
    earlier session ran. config-x86.json.pre-cc / .pre-ly / .pre-dsig are the configs the 12-08/09 sessions ran with.
    timers/: pause/restore records of the 12-08..12-10 sessions. patches/dsig: the fault-report diff.
  - Every build is tagged locally atc27-submission/<build>; nothing here is pushed yet.
