# Predictions: EB, bare-metal endbr64 single step vs emulation (DRAFT 2026-12-10, revised after review; to be hashed with analyze_eb.py only after user review, before any run)
Question: on the NUC's stock kernel (6.12.113+deb13-amd64), how much of userspace eBPF's per-event saving over the batched
kernel is the kernel single-stepping the probed endbr64, measured in the application rather than estimated, and where do
the userspace runtimes stand against a kernel that emulates it?
Switch: endbr_emu.ko (kretprobe on arch_uprobe_analyze_insn; enable=1 rewrites a probed f3 0f 1e fa to the kernel's own
0x90-NOP emulation; probe hits run stock kernel code). Resident for the whole session; the harness sets enable before
each K leg's loader attaches (ENDBR_EMU=0/1), checks the converted/analyzed deltas after attach and after the measured
window (derive(): emu_manip), and sets it back to N. Validated in a VM on the same kernel binary (README.md).
Design: EB.txt, one harness session, n = 20 rotated paired runs (policy M, 16 B, 10 s). Legs: B; Kb0/Kb1 = batched kernel
with single step / emulation (confirmatory); K0/K1 = stock-wakeup kernel, same switch (exploratory); L3port (in-session H);
Dall; Dallpc; DallpcCS (careful + seccomp notification); Olpc. Same binaries as BM3 and C2. Probed entries: SSL_read and
SSL_write in the image's libssl.so.3 (sha256 a40e7b67..., build-id e33015d5...), both endbr64; 2 distinct entries.
Analysis: analyze_eb.py (per-event x = (1/rps - 1/rps_B) * 1e6 / 2; pairs by (round, rep); complete-pair exclusion).
References (bare metal): BM3 per-event x: untraced base b = 4.586 us/event, Kb 3.018, Dall 1.031, Dallpc 1.584,
DallpcCS 1.687, Olpc 2.370 (Dallpc/Dall 0.910); C2 H = Kb - L3port = 1.920 [1.881, 1.959], L3port x 1.109-1.125;
microbenchmark 1,392 vs 479 ns per probed endbr64 entry (913 ns); BPF stats: probe_SSL_rw_enter runs 3.00 per request
(1.5 entries per event); in-application factor for the kernel trap on x86 0.98x (I5); the VM's emulation saving was 1.28x
its microbenchmark prediction.
One expected Delta drives every band: 1.5 entries/event x 0.913 us x factor; factor 0.98 -> 1.34 (expected); 1.28 -> 1.75.

Gates (checked by chain-EB.sh; a failure stops the chain before the main session):
G1 bare-metal lpt smoke: hits = calls, 0 bad, converted +1 per attach with enable=Y, +0 with N, per-call regime.
G2 audit pair (EBaudit0/1, untimed, host bpftrace on nginx): Kb0 single-step path / probe_SSL_rw_enter runs in
   [0.99, 1.01] and emulation path 0; Kb1 the reverse; rw_enter runs per request in [2.95, 3.05]. Repeated after the session.
G3 EB smoke: all 10 rows valid, emu checks pass.
Manipulation check in the session (derive: emu_manip): Kb1/K1 rows converted +2, analyzed +2; Kb0/K0 rows converted 0,
analyzed +2; no change inside the measured window; missed 0; enable back to N. More than 2 excluded rows on Kb0 or Kb1
voids the session (reported, not analysed as confirmatory).

Confirmatory estimate (no hypothesis test; one family, no multiplicity correction):
C1 share = Delta / H with Delta = x(Kb0) - x(Kb1), H = x(Kb0) - x(L3port), Fieller 95% CI (paired bootstrap as a check).
   Paper wording rule, fixed now: "most of the saving" only if the Fieller lower bound >= 0.50; otherwise the paper states
   the measured share and CI. Whatever the outcome, the measured share and CI replace "an estimated 71%".
Predictions (point estimates; descriptive CIs reported for all):
P1 Delta in [1.10, 1.80] us/event, expected 1.34.
P2 share in [0.55, 0.95], expected 0.71 (with H 1.89).
P2b transfer factor tau = Delta / (entries per event from G2 x 0.913 us); pre-stated reading: tau < 0.90 the
    microbenchmark overstates; 0.90-1.15 it transfers (expected, I5 0.98); > 1.15 in-application amplification (VM 1.28).
P3 H in [1.80, 2.05] us/event, expected 1.89. P3b x(Kb0) in [2.95, 3.10] (module resident with enable=0 leaves Kb as in BM3).
P4 derived from P1 (not independent), widened 0.5% for drift: Dallpc/Kb1 [0.936, 1.059] (expected 1.011); Dall/Kb1
   [1.028, 1.164] (1.111); DallpcCS/Kb1 [0.920, 1.042] (0.995); Olpc/Kb1 [0.830, 0.940] (0.897).
P4b userspace legs are untouched by the module: x(Dall), x(Dallpc), x(DallpcCS), x(Olpc) each within 0.06 us/event of the
    BM3 means; Dallpc/Dall in [0.905, 0.916].
P5 replication against the single-stepping kernel: Dallpc/Kb0 in [1.215, 1.250]; Dall/Kb0 in [1.335, 1.380].
P6 delivery audit: every kernel, Tern and L3port run delivered or reported every event (valid).
Exploratory: Delta_K - Delta_Kb in [-0.10, +0.10] us/event (the single-step cost does not depend on the wakeup policy).
Sensitivity (reported): drop the first rep of each round; drop noisy pairs; x(Kb0), x(Kb1) by predecessor leg.
This is one session on one boot; the paper also quotes BM3's between-session SD (0.11-0.28% on ratios).
